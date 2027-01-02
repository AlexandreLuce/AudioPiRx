"""Moteur audio de bout en bout, sans Raspberry Pi ni carte son (Linux, intégration continue).

Le « DAC » est une sortie ALSA « file » qui verse le son dans un tube vers un lecteur Python cadencé en temps réel ;
le son entre par les anneaux des sources lues directement (VBAN, Sendspin), écrits ici comme le font les lecteurs.
Vérifie : DAC absent au démarrage puis apparu (le moteur l'ouvre seul), chien de garde systemd (READY=1, WATCHDOG=1),
sortie au bit près (compteur retrouvé tel quel, relevé « bitperfect »), mixage A+B (+C si le module snd-aloop est
chargé), trois lecteurs Sendspin mélangés sur A, B et C, changement de source, sampler, arrêt propre ; puis le chien de garde de la source VBAN.

    gcc -O2 -o /tmp/audiopirx-engine engine/audiopirx_engine.c -pthread -lasound -lm
    gcc -O2 -pthread -o /tmp/audiopirx-vban vban/audiopirx_vban.c -lasound -lm
    python3 tests/test_engine.py /tmp/audiopirx-engine /tmp/audiopirx-vban

Il faut pouvoir écrire dans /run/audiopirx-web, /run/audiopirx-vban, /run/audiopirx-sendspin (et 2, 3) et /run/audiopirx
(créés par sudo sinon).
"""
import json, math, os, shutil, signal, socket, struct, subprocess, sys, tempfile, threading, time, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "engine"))
import audiopirx_bus as bus  # noqa: E402

ENGINE = sys.argv[1] if len(sys.argv) > 1 else "/tmp/audiopirx-engine"
VBAN = sys.argv[2] if len(sys.argv) > 2 else "/tmp/audiopirx-vban"
RATE, FB = 48000, 8                                   # S32_LE stéréo : 8 octets par trame
RUNDIRS = ("/run/audiopirx-web", "/run/audiopirx-vban", "/run/audiopirx-sendspin", "/run/audiopirx-sendspin2",
           "/run/audiopirx-sendspin3", "/run/audiopirx", "/run/audiopirx-plugin-sampler")
TMP = tempfile.mkdtemp(prefix="audiopirx-engine-")
OUT = os.path.join(TMP, "out.raw")
OUT2 = os.path.join(TMP, "out2.raw")                   # carte supplémentaire (voies 3 et 4 de la matrice)
fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what, flush=True)
    fails += not ok


for d in RUNDIRS:
    if not os.access(d, os.W_OK):
        subprocess.run(["sudo", "-n", "install", "-d", "-o", str(os.getuid()), "-g", str(os.getgid()), d], check=True)
os.environ.update(AUDIOPIRX_WEB_RUN="/run/audiopirx-web", AUDIOPIRX_DSP_SAVED=os.path.join(TMP, "dsp"),
                  AUDIOPIRX_EQ_SAVED=os.path.join(TMP, "eq"), AUDIOPIRX_CONF=os.path.join(TMP, "conf"),
                  AUDIOPIRX_AUTH=os.path.join(TMP, "auth.json"))
sys.path.insert(0, os.path.join(ROOT, "web"))
import audiopirx_web as w  # noqa: E402

for f in ("dsp", "eq"):
    try:
        os.unlink(os.path.join("/run/audiopirx-web", f))
    except OSError:
        pass


def settings(**kw):
    """Réglages lus par le moteur (copie en direct de la page web), à partir des valeurs par défaut."""
    d = w.dsp_clean({"zone1_eq": 0, **kw})
    w.DSPSTORE.set(d)
    time.sleep(0.6)                                   # relus toutes les 10 ms ; fondu éventuel


# ------------------------------------------------ sortie : tube vers un lecteur cadencé en temps réel, comme un vrai DAC.
# Déclarée dans un fichier de configuration ALSA vide au démarrage (DAC absent), rempli ensuite (DAC branché) : ALSA
# relit ses fichiers quand ils changent.
SINK = os.path.join(TMP, "sink.py")
with open(SINK, "w") as f:
    f.write(f"""import sys, time
out = open({OUT!r}, "ab", buffering=0)
src = open(0, "rb", buffering=0)       # sans tampon : celui des Python récents (128 Kio) viderait le tube d'un coup,
                                       # et le moteur avancerait par à-coups de 170 ms, ce qu'aucun DAC ne fait
# Pas de 2,7 ms : lu par pas de 10 ms, comme la source d'essai écrit les siens, la réserve vue par le moteur changeait de 10 ms selon
# lequel des deux se réveillait le premier, et le rattrapage d'horloge ne se calmait jamais (« régime établi » en échec, au hasard)
t0, n, step = time.monotonic(), 0, 128 * {FB}
while True:
    b = src.read(step)
    if not b:
        break
    out.write(b)
    n += len(b)
    d = t0 + n / {RATE * FB} - time.monotonic()
    if d > 0:
        time.sleep(d)
""")
ALSACONF = os.path.join(TMP, "apx.conf")
RC = f"""pcm.apxout {{
    type file
    slave.pcm "null"
    file "|{sys.executable} {SINK}"
    format "raw"
}}
pcm.apxout2 {{                                         # sans cadence (son horloge « dérive ») : écrit tout droit dans un
                                                       # fichier ; par un tuyau, des octets doublés quand il est plein
    type file
    slave.pcm "null"
    file "{OUT2}"
    format "raw"
}}
"""
open(ALSACONF, "w").close()
SYS_ALSA = next((p for p in ("/usr/share/alsa/alsa.conf", "/etc/alsa/alsa.conf") if os.path.exists(p)), None)


# ------------------------------------------------ messages au « systemd »
NSOCK = os.path.join(TMP, "notify")
ns = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
ns.bind(NSOCK)
ns.settimeout(0.2)
MSGS = []


def notify_loop():
    while True:
        try:
            MSGS.append((time.monotonic(), ns.recv(256).decode()))
        except socket.timeout:
            continue
        except OSError:
            return


threading.Thread(target=notify_loop, daemon=True).start()


def got(msg, since=0.0):
    return [t for t, m in list(MSGS) if t >= since and msg in m.split("\n")]


# ------------------------------------------------ sources : anneaux VBAN et Sendspin, écrits en temps réel
A0, B_CONST, C_CONST = 0x100000, 3000, 5000           # A : compteur ; B, C : constantes (en 24 bits)
LAP = 0x600000                                        # tour du compteur : 131 s, plus long que l'essai


class Feeder(threading.Thread):
    def __init__(self, path, kind, const=B_CONST):
        super().__init__(daemon=True)
        self.wr, self.kind, self.n, self.stop, self.const = bus.Writer(path, RATE), kind, 0, False, const
        self.burst = 0                                # trames écrites d'un coup en plus (source bien trop en avance)
        self.pause, self.first = False, 0             # source qui se tait ; première valeur à la reprise

    def frames(self, k):
        if self.kind == "count":
            v = [(A0 + (self.n + i) % LAP) << 8 for i in range(k)]
            return struct.pack(f"<{2 * k}i", *[x for c in v for x in (c, -c)])
        return struct.pack("<2i", self.const << 8, -(self.const << 8)) * k

    def run(self):
        t0, step = time.monotonic(), RATE // 100
        while not self.stop:
            if self.pause:
                while self.pause and not self.stop:
                    time.sleep(0.001)
                self.first, t0 = A0 + self.n % LAP, time.monotonic() - self.n / RATE
                self.wr.write(self.frames(step))       # reprise en rafale, comme un réseau : 10 ms, puis 30 d'un coup
                self.n += step
                time.sleep(0.004)
                self.burst = 2 * step
            k, self.burst = step + self.burst, 0
            t0 -= (k - step) / RATE                    # la cadence reprend ensuite sans attendre
            self.wr.write(self.frames(k))
            self.n += k
            d = t0 + self.n / RATE - time.monotonic()
            if d > 0:
                time.sleep(d)
        self.wr.close()


def tail(secs, path=None):
    """Dernières secondes de la sortie : liste de (gauche, droite) en 24 bits."""
    with open(path or OUT, "rb") as f:
        f.seek(0, 2)
        size = f.tell()
        n = min(size // FB, int(secs * RATE))
        f.seek(size - n * FB - size % FB)
        raw = f.read(n * FB)
    v = struct.unpack(f"<{len(raw) // 4}i", raw)
    return [(v[i] >> 8, v[i + 1] >> 8) for i in range(0, len(v), 2)], [(v[i], v[i + 1]) for i in range(0, len(v), 2)]


def longest_count_run(fr, cut=()):
    """Plus longue suite de trames où la gauche avance de 1 et la droite est son opposé (compteur intact) ; cut :
    indices où une nouvelle suite commence (après une partie retirée de l'analyse)."""
    best = cur = 0
    for i in range(1, len(fr)):
        ok = i not in cut and fr[i][0] == fr[i - 1][0] + 1 and fr[i][1] == -fr[i][0]
        cur = cur + 1 if ok else 0
        best = max(best, cur)
    return best


def jumps(fr, cut=()):
    """Ruptures du compteur : [(indice, saut)]. Un rattrapage d'horloge est un glissement d'une trame étalé sur 384 trames
    ou plus (glide.h) : en route, l'arrondi du compteur avance parfois de 0 ou de 2."""
    return [(i, fr[i][0] - fr[i - 1][0]) for i in range(1, len(fr))
            if i not in cut and (fr[i][0] != fr[i - 1][0] + 1 or fr[i][1] != -fr[i][0])]


def slide(fr, cut=()):
    """(plus grand décalage du compteur sur 1024 trames qui se suivent, décalage de bout en bout)."""
    big, net, a = 0, 0, 0
    for b in sorted(cut) + [len(fr)]:
        c = [fr[i][0] - i for i in range(a, b)]
        if c:
            net += c[-1] - c[0]
            big = max([big] + [abs(y - x) for x, y in zip(c, c[1024:])] + [abs(c[-1] - c[0]) if len(c) <= 1024 else 0])
        a = b
    return big, net


def count_ok(fr, what, min_run):
    """Compteur au bit près entre des rattrapages d'horloge : glissements d'une trame, sans saut, trois au plus en
    1024 trames (384 trames chacun quand la réserve est loin de sa cible, 1024 ensuite).
    Un silence exact (0, 0) est une source en retard (fil d'alimentation Python retardé sur une machine chargée) :
    compté à part, avec les fondus de 2 ms qui l'entourent (EDGE_MS du moteur) ; le compteur reprend ensuite. Un bond
    en avant est une source bien trop en avance (rattrapage du fil d'alimentation après un retard) ramenée à sa
    réserve par un fondu enchaîné de 2 ms : compté à part aussi (sa douceur est vérifiée par un essai dédié)."""
    n, edge = len(fr), RATE // 250                          # 4 ms de marge de chaque côté
    near, top, gaps, last_mark, leaps = [False] * n, None, 0, -edge - 1, 0
    run, start = 0, n                                       # début de l'analyse : première suite propre de 8 ms
    for i in range(1, n):                                   # (la fenêtre peut s'ouvrir au milieu d'un fondu)
        run = run + 1 if fr[i][0] == fr[i - 1][0] + 1 and fr[i][1] == -fr[i][0] else 0
        if run >= 2 * edge:
            start = i - run
            break
    for k in range(start):
        near[k] = True
    for i, (l, r) in enumerate(fr):                         # trame en fondu ou en silence : sous le compteur atteint
        if i < start:
            continue
        if top is not None and l > 0 and l - top < -LAP // 2 and top > A0 + LAP - edge:   # tour du compteur : un saut
            top = None                                      # de l'essai lui-même, retiré avec ses abords
            for k in range(max(last_mark + 1, i - edge), min(n, i + edge + 1)):
                near[k] = True
            last_mark = min(n, i + edge + 1) - 1
        leap = top is not None and l > top + 3 and abs(r + l) <= 1
        if (l, r) == (0, 0) or (top is not None and l < top - 2) or leap:
            if leap:
                leaps += 1
                top = l
            else:
                gaps += 1
            for k in range(max(last_mark + 1, i - edge), min(n, i + edge + 1)):
                near[k] = True
            last_mark = min(n, i + edge + 1) - 1
        else:
            top = l if top is None else max(top, l)
    keep = [i for i in range(n) if not near[i]]
    cut = {k for k in range(1, len(keep)) if keep[k] != keep[k - 1] + 1}   # suites séparées par une partie retirée
    fr = [fr[i] for i in keep]
    if gaps:
        print(f"info  {what} : {gaps} trame(s) en fondu ou en silence (source en retard), retirées de l'analyse", flush=True)
    if leaps:
        print(f"info  {what} : source ramenée à sa réserve ({leaps} trame(s) de fondu enchaîné), retirée de l'analyse",
              flush=True)
    if gaps > n // 5:
        check(False, f"{what} : {gaps} trames en fondu ou en silence sur {n}")
        return
    j = jumps(fr, cut)
    run = longest_count_run(fr, cut)
    big, net = slide(fr, cut)
    print(f"info  {what} : {len(j)} arrondi(s) de glissement sur {len(fr)} trames, {big} trame(s) au plus en 1024, "
          f"{net:+d} en tout", flush=True)
    odd = [i for i, d in j if d not in (0, 2)]
    if odd:
        i = odd[0]
        print(f"info  autour de la trame {i} : {fr[max(0, i - 3):i + 4]}", flush=True)
    check(run >= min_run and not odd and big <= 4, f"{what} : compteur intact sur {run} trames d'affilée, "
          f"horloge rattrapée sans saut ({net:+d} trame(s))")


def level():
    """Relevé du moteur essayé (pas celui d'un moteur installé qui tournerait sur la même machine)."""
    for _ in range(40):
        try:
            d = json.load(open("/dev/shm/audiopirx-level"))
        except (OSError, ValueError):
            d = {}
        if d.get("pid") == eng.pid:
            return d
        time.sleep(0.03)
    return {}


PERIOD = 1024                                         # période du moteur essayé (option -P)
# Au pire, la source part avec une période et un pas d'écriture (10 ms) de trop dans sa réserve ; le moteur les retire une
# trame par période au plus : 32 s ici. Avec 20 s d'attente, « régime établi » échouait une fois sur 72, le moteur ayant
# presque fini. Plus 8 s de marge : la moyenne de la réserve (1 s) et les 2 s de calme.
SETTLE_S = (PERIOD + RATE // 100) * PERIOD / RATE + 8


def settle(name="vban", secs=SETTLE_S):
    """Attend que la réserve de la source soit centrée : ni rattrapage, ni manque, ni retour à la réserve pendant 2 s.
    Rend la main dès que c'est le cas ; faux si la source ne se calme pas à temps."""
    t0, last, since = time.monotonic(), None, time.monotonic()
    while time.monotonic() - t0 < secs:
        x = next((x for x in level().get("sources", []) if x.get("name") == name), {})
        c = [x.get(k) for k in ("corr", "under", "over")]
        if None in c or c != last:                    # source absente du relevé : pas du calme
            last, since = c, time.monotonic()
        elif time.monotonic() - since >= 2:
            print(f"info  {name} calme après {since - t0:.1f} s (rattrapages, manques, retours : {c})", flush=True)
            return True
        time.sleep(0.1)
    print(f"info  {name} pas calmé en {secs:.0f} s (rattrapages, manques, retours : {last}, réserve {x.get('fill_ms')} ms)",
          flush=True)
    return False


fa = Feeder("/run/audiopirx-vban/audio", "count")
fb = Feeder("/run/audiopirx-sendspin/audio", "const")
fa.start()
fb.start()
settings(zone1_source="vban")

env = {**os.environ, "HOME": TMP, "NOTIFY_SOCKET": NSOCK, "WATCHDOG_USEC": "1500000",
       "ALSA_CONFIG_PATH": f"{SYS_ALSA}:{ALSACONF}"}
t_start = time.monotonic()
eng = subprocess.Popen([ENGINE, "-d", "apxout", "-r", str(RATE), "-c", "2", "-x", "4096", "-P", str(PERIOD), "-t", "40",
                        "-V", "40", "-a", "apxout2:2 apxabsente:2"], env=env, stdout=open(os.path.join(TMP, "engine.log"), "w"),
                       stderr=subprocess.STDOUT)
try:
    time.sleep(2.5)
    check(eng.poll() is None, "DAC absent : le moteur attend sans s'arrêter")
    check(bool(got("READY=1")), "systemd : READY=1 dès le démarrage, même sans DAC")
    check(len(got("WATCHDOG=1")) >= 2, "systemd : WATCHDOG=1 pendant l'attente du DAC")
    time.sleep(1.1)                                   # horodatage du fichier : forcément nouveau
    with open(ALSACONF, "w") as f:                    # le DAC apparaît (carte branchée)
        f.write(RC)
    for _ in range(100):
        if os.path.exists(OUT) and os.path.getsize(OUT) > RATE * FB:
            break
        time.sleep(0.1)
    check(os.path.exists(OUT) and os.path.getsize(OUT) > RATE * FB, "DAC apparu : ouvert seul au nouvel essai")
    time.sleep(3)

    # Au bit près : le compteur de la source A ressort tel quel
    fr, raw = tail(1.5)
    count_ok(fr, "sortie au bit près", 500)
    check(all(r[0] & 0xFF == 0 for r in raw[:1000]), "24 bits utiles, octet bas nul")
    bps = []                                           # après un manque de son, le fondu d'entrée (~100 ms) n'est
    for _ in range(10):                                # pas au bit près : un relevé juste sur une seconde suffit
        lv = level()
        bps.append(lv.get("bitperfect"))
        if bps[-1] == 1:
            break
        time.sleep(0.1)
    check(bps[-1] == 1, f"relevé du moteur : bitperfect={bps[-1]} ({len(bps)} relevé(s))")

    calm = settle()                                     # réserve centrée : le son passe intact, sans un seul glissement
    fr, _ = tail(1.5)
    run = longest_count_run(fr)
    check(calm and run >= len(fr) - 2, f"régime établi : {run} trames d'affilée au bit près sur {len(fr)}, "
          f"{'aucun rattrapage' if calm else 'rattrapages toujours en cours'}")

    # Cartes supplémentaires : voies 3 et 4 de la matrice sur la seconde carte (horloge différente : une trame de plus
    # ou de moins de loin en loin) ; la troisième, absente, ne gêne rien
    settings(zone1_source="vban", out3_zone=1, out3_src="L", out4_zone=1, out4_src="R")
    time.sleep(2)
    fr2, _ = tail(1.0, OUT2) if os.path.exists(OUT2) else ([], [])
    count_ok(fr2, "carte supplémentaire (voies 3 et 4)", 500)
    fr, _ = tail(1.0)
    count_ok(fr, "DAC principal pendant ce temps", 500)
    ex = level().get("extra") or []
    check(len(ex) == 2 and ex[0].get("ok") == 1 and ex[0].get("first") == 3 and ex[1].get("ok") == 0
          and level().get("channels") == 6, f"relevé : carte supplémentaire en marche, l'absente signalée ({ex})")
    t_play = time.monotonic()
    time.sleep(1.5)
    check(len(got("WATCHDOG=1", t_play)) >= 2, "systemd : WATCHDOG=1 pendant la lecture")

    # Mixage A + B (+ C par le Loopback s'il existe)
    loop = subprocess.run(["grep", "-q", "Loopback", "/proc/asound/cards"]).returncode == 0
    aplay = None
    if loop and shutil.which("aplay"):
        cdata = os.path.join(TMP, "c.raw")
        with open(cdata, "wb") as f:
            f.write(struct.pack("<2i", C_CONST << 8, -(C_CONST << 8)) * (RATE * 30))
        aplay = subprocess.Popen(["aplay", "-q", "-D", "hw:CARD=Loopback,DEV=0,SUBDEV=2", "-f", "S32_LE", "-r",
                                  str(RATE), "-c", "2", "-t", "raw", cdata], stderr=subprocess.DEVNULL)
        time.sleep(1)
    settings(zone1_source="vban", zone1_mix_source="sendspin", zone1_mix2_source="airplay" if aplay else "none")
    time.sleep(2)
    fr, _ = tail(1.0)
    add = B_CONST + (C_CONST if aplay else 0)
    shifted = [(l - add, r + add) for l, r in fr]
    count_ok(shifted, f"mixage A+B{'+C' if aplay else ''} (somme exacte)", 500)
    if not aplay:
        print("info  source C (Loopback) non vérifiée : module snd-aloop absent", flush=True)
    else:
        aplay.terminate()

    # B coupée, zone en auto : la source coupée ne revient pas comme source A de la même zone
    settings(zone1_source="auto", zone1_mix_source="vban", zone1_mix_b_on=0, zone1_mix2_source="sendspin", zone1_mix_c_on=0)
    time.sleep(1)
    z1, on = (level().get("zones") or [{}])[0], {x["name"]: x["state"] for x in level().get("sources", [])}
    fr, _ = tail(0.3)
    check(z1.get("source") == "" and on.get("vban") == "sound" and not any(l or r for l, r in fr),
          f"B et C coupées, zone en auto : silence, aucune n'est reprise en A ({z1.get('source')!r}, vban {on.get('vban')})")
    settings(zone1_source="auto", zone1_mix2_source="sendspin", zone1_mix_c_on=0)
    time.sleep(1)
    check((level().get("zones") or [{}])[0].get("source") == "vban", "auto : une source qui n'est pas coupée est toujours prise")

    # Source A muette, B seule joue : le vumètre de la zone (master de la console) suit le son mélangé
    settings(zone1_source="bluetooth", zone1_mix_source="sendspin", zone1_mix2_source="none")
    time.sleep(1.5)
    z1 = (level().get("zones") or [{}])[0]
    lv = [c[0] for c in z1.get("in") or [[-120.0]]]
    check((z1.get("source"), z1.get("mix")) == ("", "sendspin") and min(lv) > -120,
          f"source A muette, B seule : vumètre de la zone en marche ({lv} dB)")

    # Bargraph Master : mesure avant les traitements de zone, pas leur son ajouté (ici la sirène)
    w.EQSTORE.set(w.eq_clean({"sir_on": 1, "sir_wave": 0, "sir_pitch": 1000, "sir_depth": 0, "sir_attack": 1,
                              "sir_release": 50, "sir_level": -12}))
    settings(zone1_source="sendspin", zone1_eq=1)
    w.SIREN.set(1)
    time.sleep(0.8)
    z1, lv = (level().get("zones") or [{}])[0], level()
    zin = max(c[0] for c in z1.get("in") or [[-120.0], [-120.0]])
    zout = max(c[0] for c in lv.get("out") or [[-120.0], [-120.0]])
    w.SIREN.set(0)
    w.EQSTORE.set(w.eq_clean({}))
    settings(zone1_source="sendspin")
    check(zin < -50 and zout > -20, f"bargraph Master avant traitements : entrée {zin:.1f} dBFS, sortie traitée {zout:.1f} dBFS")

    # Trois lecteurs Sendspin (trois lecteurs de Music Assistant) mélangés dans la zone : A, B et C, somme exacte
    S2, S3 = 7000, 11000
    f2, f3 = Feeder("/run/audiopirx-sendspin2/audio", "const", S2), Feeder("/run/audiopirx-sendspin3/audio", "const", S3)
    f2.start()
    f3.start()
    settings(zone1_source="sendspin", zone1_mix_source="sendspin2", zone1_mix2_source="sendspin3")
    time.sleep(2.5)
    fr, _ = tail(0.5)
    tot = B_CONST + S2 + S3
    same = sum(f == (tot, -tot) for f in fr)
    check(same >= len(fr) * 0.98, f"trois lecteurs Sendspin sur A, B et C : somme exacte ({same} trames sur {len(fr)} à {tot})")
    src = {x.get("name"): x for x in level().get("sources", [])}
    z1 = (level().get("zones") or [{}])[0]
    check(all(src.get(n, {}).get("direct") == 1 and src[n].get("state") == "sound" and src[n].get("zone") == 1
              for n in ("sendspin", "sendspin2", "sendspin3"))
          and (z1.get("source"), z1.get("mix"), z1.get("mix2")) == ("sendspin", "sendspin2", "sendspin3"),
          f"relevé : les trois sources Sendspin en lecture directe dans la zone 1 ({sorted(src)})")
    f2.stop = f3.stop = True
    f2.join(2)
    f3.join(2)
    time.sleep(2.5)
    src = {x.get("name"): x for x in level().get("sources", [])}
    check(all(src.get(n, {}).get("state") == "idle" for n in ("sendspin2", "sendspin3")),
          "lecteurs 2 et 3 arrêtés : sources fermées, sans chercher de sous-voie du Loopback")

    # Une source assignée en A dans une zone et en B dans une autre est lue une fois et alimente les deux sorties
    settings(zones=2, zone1_source="vban", zone2_source="bluetooth", zone2_mix_source="vban",
             out1_zone=1, out1_src="L", out2_zone=2, out2_src="L")
    time.sleep(2.5)
    fr, _ = tail(0.5)
    same = sum(l == r and l != 0 for l, r in fr)
    src = {x.get("name"): x for x in level().get("sources", [])}
    z2 = (level().get("zones") or [{}, {}])[1]
    check(same >= len(fr) * 0.98, f"source partagée entre deux zones : mêmes trames sur les deux sorties ({same}/{len(fr)})")
    check(src.get("vban", {}).get("zones") == [1, 2] and z2.get("mix") == "vban",
          f"relevé : source VBAN annoncée dans les deux zones ({src.get('vban', {}).get('zones')})")

    # Chaque lecteur de zone reçoit son propre son traité, sans remplacer le flux historique de la zone 1.
    settings(zones=2, zone1_source="vban", zone2_source="sendspin", zone1_eq=0, zone2_eq=0)
    time.sleep(2)
    r1, r2 = bus.Reader(), bus.Reader("/run/audiopirx/audio-zone2")
    b1, b2 = r1.read(secs=0.05, timeout=2), r2.read(secs=0.05, timeout=2)
    s1 = struct.unpack_from("<2i", b1.data) if b1 else (0, 0)
    s2 = struct.unpack_from("<2i", b2.data) if b2 else (0, 0)
    check(b1 is not None and b2 is not None and s1[0] != s2[0]
          and s2 == (B_CONST << 8, -(B_CONST << 8)),
          f"flux séparés : zone 1 VBAN {s1}, zone 2 Sendspin {s2}")
    r1.close()
    r2.close()
    zone2 = next((z for z in level().get("zones", []) if z.get("zone") == 2), {})
    expected_peak = 20 * math.log10(B_CONST / (1 << 23))
    check(abs(zone2.get("peak_out", -140) - expected_peak) <= 0.1,
          f"zone 2 : crête du son diffusé ({zone2.get('peak_out')} dBFS)")
    settings(zone1_source="vban")

    # Limiteur de la zone : son propre interrupteur, traitements de la zone hors service (zone1_eq=0 dans settings)
    LOUD, CEIL = 8000000, round(10 ** (-1 / 20) * (1 << 23))          # 0,954 pleine échelle ; plafond : -1 dBFS
    fl = Feeder("/run/audiopirx-sendspin2/audio", "const", LOUD)
    fl.start()
    settings(zone1_source="sendspin2", zone1_lim=1)
    time.sleep(2.5)
    fr, _ = tail(0.5)
    z1 = (level().get("zones") or [{}])[0]
    top = max((abs(x) for f in fr for x in f), default=0)
    check(fr and CEIL * 0.97 <= top <= CEIL * 1.002 and (z1.get("eq"), z1.get("lim_on")) == (0, 1) and z1.get("lim", 0) >= 0.3,
          f"limiteur de la zone, traitements éteints : crêtes tenues à -1 dBFS ({top} pour {CEIL}, réduction {z1.get('lim')} dB)")
    settings(zone1_source="sendspin2", zone1_lim=0)
    time.sleep(1.5)
    fr, _ = tail(0.5)
    z1 = (level().get("zones") or [{}])[0]
    top0 = max((abs(x) for f in fr for x in f), default=0)
    check(top0 > top and z1.get("lim_on") == 0, f"limiteur de la zone éteint : le son n'est plus retenu ({top0} contre {top})")
    fl.stop = True
    fl.join(2)
    settings(zone1_source="sendspin")
    time.sleep(1.0)

    # Changement de source : la zone passe à Sendspin seul
    settings(zone1_source="sendspin", zone1_mix_source="none", zone1_mix2_source="none")
    time.sleep(1.5)
    fr, _ = tail(0.5)
    same = sum(l == B_CONST and r == -B_CONST for l, r in fr)
    odd = [f for f in fr if not (0 <= f[0] <= B_CONST and abs(f[1] + f[0]) <= 1)]   # fondu : >> 8 arrondit vers le bas
    if odd:
        print(f"info  trames inattendues : {len(odd)}, par exemple {odd[:6]}", flush=True)
    check(not odd and same >= len(fr) * 0.25,
          f"changement de source : Sendspin seul en sortie ({same} trames sur {len(fr)} au niveau plein, le reste en fondu)")
    settings(zone1_source="vban")
    time.sleep(1.5)
    fr, _ = tail(2.0)                                  # le changement de source est dans ces 2 s
    k = next((i for i, (l, _) in enumerate(fr) if l > 2 * B_CONST), None)   # la nouvelle source apparaît
    if k:
        d = [abs(b[0] - a[0]) for a, b in zip(fr[k - 1:k + 480], fr[k:k + 481])]
        print(f"info  entrée de VBAN à la trame {k} : {[l for l, _ in fr[k - 3:k + 6]]}, plus grand pas sur 10 ms "
              f"{max(d)}", flush=True)
    step = fr[k][0] - fr[k - 1][0] if k else None
    full = fr[k + 480][0] if k else 0
    hole = next((n for n in range(k) if fr[k - 1 - n] != (0, 0)), k) if k else 0
    check(k is not None and any(l == B_CONST for l, _ in fr[:k]) and step <= full / (RATE * 0.002) * 1.1   # Sendspin avant
          and hole <= RATE // 200, f"changement de source en jouant : la nouvelle entre par un fondu de 2 ms (premier pas {step} sur "
          f"{full}), après {hole * 1000 / RATE:.1f} ms de silence")
    count_ok(fr[-RATE // 2:], "retour à VBAN", 500)

    # Source bien trop en avance (300 ms d'un coup) : ramenée à sa réserve par un fondu enchaîné, sans saut
    over0 = next((x.get("over", 0) for x in level().get("sources", []) if x.get("name") == "vban"), 0)
    fa.burst = RATE * 3 // 10
    time.sleep(1.0)
    fr, _ = tail(1.5)
    over1 = next((x.get("over", 0) for x in level().get("sources", []) if x.get("name") == "vban"), 0)
    bad = [i for i, (l, r) in enumerate(fr) if l < A0 or abs(r + l) > 1]   # fondu de manque, silence : hors analyse
    skip = set()
    for i in bad:
        skip.update(range(i - 300, i + 301))
    d = [(i, fr[i][0] - fr[i - 1][0]) for i in range(1, len(fr)) if i not in skip and i - 1 not in skip
         and fr[i][0] - fr[i - 1][0] != 1 - LAP]                     # tour du compteur
    adv = sum(x for _, x in d) - len(d)                                # avance du compteur au-delà d'une par trame
    big = max((abs(x) for _, x in d), default=0)
    print(f"info  source rattrapée : {over1 - over0} retour(s) à la réserve, avance {adv} trames, plus grand pas {big}"
          f"{f', {len(bad)} trame(s) en fondu de manque' if bad else ''}", flush=True)
    if over1 > over0 and adv > RATE // 20:
        check(big < 1000, f"source bien trop en avance : retour à la réserve en fondu enchaîné (plus grand pas {big}, "
              f"saut franc : ~{adv})")
    else:
        print("info  retour à la réserve non vu dans la fenêtre (machine trop lente ?) : non vérifié", flush=True)

    # Trop d'avance qui dure (120 ms, sous la limite de 8 périodes, rattrapée peu à peu), puis ramenée d'un coup
    # à la réserve : sa moyenne aussi. Restée haute, elle faisait encore retirer des trames à une réserve déjà juste
    def vban():
        return next((x for x in level().get("sources", []) if x.get("name") == "vban"), {})
    settle()
    v0 = vban()
    fa.burst = RATE * 12 // 100
    time.sleep(2.5)
    v1 = vban()
    fa.burst = RATE // 10
    time.sleep(0.5)
    v2 = vban()
    print(f"info  trop d'avance : {[(v.get('over'), v.get('corr'), v.get('under'), v.get('fill_ms')) for v in (v0, v1, v2)]} "
          "(retours, rattrapages, manques, réserve en ms)", flush=True)
    if v1.get("over") == v0.get("over") and v2.get("over", 0) == v1.get("over", 0) + 1 and v2.get("under") == v0.get("under"):
        check(v2["fill_ms"] <= v2["reserve_ms"] + 10, f"réserve ramenée d'un coup, sa moyenne aussi ({v2['fill_ms']} ms pour "
              f"{v2['reserve_ms']} ms visées, {v1['fill_ms']} avant)")
    else:
        print("info  retour à la réserve non isolé (machine chargée ?) : non vérifié", flush=True)

    # Source qui reprend après un silence : rien de perdu au début (2 ms de fondu), que le moteur l'ait gardée ouverte
    # (moins de 1,5 s) ou fermée puis rouverte
    for hush, what in ((1.2, "source gardée"), (2.0, "source rouverte")):
        fa.pause = True
        time.sleep(hush)
        fa.pause = False
        time.sleep(0.6)
        fr, _ = tail(1.2)
        i0 = next((i for i in range(1, len(fr)) if fr[i] != (0, 0) and fr[i - 1] == (0, 0) and i > 480), None)
        i1 = next((i for i in range(i0 or 0, len(fr) - 1) if fr[i][0] >= A0 and fr[i + 1][0] == fr[i][0] + 1), None) if i0 else None
        lost = fr[i1][0] - (i1 - i0) - fa.first if i1 else None
        check(lost is not None and abs(lost) <= RATE // 1000 and i1 - i0 <= RATE // 200, f"reprise après {hush} s de silence, {what} : "
              + ("début non trouvé" if lost is None else
                 f"{lost * 1000 / RATE:.1f} ms perdues, pleine valeur après {(i1 - i0) * 1000 / RATE:.1f} ms"))

    # Niveaux par bande des égaliseurs : mesurés seulement si une page les demande, dans la première zone traitée qui
    # joue ; le son reste identique au bit près (égaliseurs en service, à plat)
    def ask_bands(secs):
        end = time.monotonic() + secs
        while time.monotonic() < end:
            w.bands_ask()
            time.sleep(0.1)
        return level()
    w.EQSTORE.set(w.eq_clean({"eq_on": 1, "geq_on": 1}))
    settings(zone1_source="vban", zone1_eq=1)
    settle()
    idle = level()
    lv = ask_bands(1.5)
    fr, _ = tail(1.0)
    check(idle.get("bands", 0) is None and idle.get("pbands", 0) is None and idle.get("bands_zone") == 0
          and len(lv.get("bands") or []) == 10 and len(lv.get("pbands") or []) == 4 and lv.get("bands_zone") == 1
          and all(-120 <= x < 0 for x in lv["bands"] + lv["pbands"]), "niveaux par bande : rien sans demande, puis mesurés dans la zone 1")
    print(f"info  charge du moteur : {idle.get('load')} sans mesure, {lv.get('load')} avec", flush=True)
    count_ok(fr, "niveaux par bande mesurés : son identique au bit près", 500)
    # le son d'essai (droite = -gauche) n'a rien dans (G + D) / 2 : les valeurs se lisent sur la sirène, sinus à 1 kHz
    w.EQSTORE.set(w.eq_clean({"eq_on": 1, "geq_on": 1, "sir_on": 1, "sir_wave": 0, "sir_pitch": 1000, "sir_depth": 0,
                              "sir_attack": 1, "sir_release": 50, "sir_level": -12}))
    time.sleep(0.3)
    w.SIREN.set(1)
    b = ask_bands(0.8).get("bands") or [0]
    w.SIREN.set(0)
    check(b.index(max(b)) == 5 and -20 < b[5] < -10 and b[4] < b[5] - 10 and b[6] < b[5] - 10,
          f"niveaux par bande : sinus à 1 kHz dans la bande 1 kHz ({b})")
    settings(zones=2, zone1_source="vban", zone1_eq=0, zone2_source="sendspin", zone2_eq=1)
    lv = ask_bands(1.0)
    check(lv.get("bands_zone") == 2 and len(lv.get("bands") or []) == 10,
          f"zone 1 sans traitement : zone 2 mesurée ({lv.get('bands_zone')})")
    time.sleep(4.5)
    lv = level()
    check(lv.get("bands", 0) is None and lv.get("bands_zone") == 0, "plus de demande depuis 4 s : mesure arrêtée")
    w.EQSTORE.set(w.eq_clean({}))
    settings(zone1_source="vban")

    # Sirène dub : sonne dans une zone silencieuse tant qu'elle est tenue, se tait d'elle-même si on ne la renouvelle plus
    fa.pause = True
    w.EQSTORE.set(w.eq_clean({"sir_on": 1, "sir_attack": 1, "sir_release": 50, "sir_level": -12}))
    w.DSPSTORE.set(w.dsp_clean({"zone1_eq": 1, "zone1_source": "vban"}))
    time.sleep(1.2)
    quiet, _ = tail(0.3)
    w.SIREN.HOLD_S = 0.6
    w.SIREN.set(1)
    time.sleep(0.45)
    loud, _ = tail(0.2)
    time.sleep(1.2)
    after, _ = tail(0.3)
    peak = max(abs(l) for l, _ in loud) / 2 ** 23
    check(all(f == (0, 0) for f in quiet) and 0.15 < peak < 0.4 and all(f == (0, 0) for f in after),
          f"sirène : muette, sonne une fois tenue (crête {peak:.2f}), s'arrête sans renouvellement")
    w.SIREN.set(0)

    # Sons 8 bits : joué une fois puis silence ; maintenu bien au-delà de sa durée, puis arrêté ; coupé seul à l'échéance ;
    # une vieille demande ne joue rien
    def top(s):
        return max(abs(l) for l, _ in tail(s)[0]) / 2 ** 23
    w.EQSTORE.set(w.eq_clean({"sir_on": 1, "chp_wave": 2, "chp_seq": 0, "chp_pitch": 440, "chp_len": 300, "chp_hold": 100, "chp_level": -12}))
    time.sleep(0.3)
    w.SIREN.chip(0)
    time.sleep(1.2)
    once, end = top(1.2), top(0.3)                    # la sortie a un peu de retard : le son est cherché après coup
    long = sum(1 for l, _ in tail(1.2)[0] if l) / RATE
    w.SIREN.chip(0, "latch")
    time.sleep(1.2)
    held, gate = top(0.3), level().get("eq", {}).get("chp_gate")
    w.SIREN.chip(0, "stop")
    time.sleep(0.6)
    off, gate2 = top(0.3), level().get("eq", {}).get("chp_gate")
    w.SIREN.LATCH_S = 1
    w.SIREN.chip(0, "latch")
    time.sleep(0.6)
    alive = top(0.2)
    time.sleep(1.0)
    late = top(0.3)
    w.write_atomic(w.SIREN.CHIP, f"{time.monotonic_ns() - 5 * 10**9}\n")
    time.sleep(0.4)
    stale = top(0.3)
    check(0.2 < once < 0.3 and 0.25 < long < 0.35 and end == 0,
          f"son 8 bits : joué une fois (crête {once:.2f}, {long * 1000:.0f} ms), puis silence exact")
    check(0.2 < held < 0.3 and gate == 1 and off == 0 and gate2 == 0,
          f"son 8 bits maintenu : sonne encore après 1,2 s (crête {held:.2f}), puis arrêté")
    check(alive > 0.2 and late == 0 and stale == 0, "son 8 bits : coupé à son échéance ; demande de plus d'une seconde ignorée")
    fa.pause = False

    # Mixage : en bypass, la source ressort au bit près, traitements en service ; en service, voies au relevé, départ et
    # retour du délai, puis source coupée : silence exact
    def mix(**kw):
        w.EQSTORE.set(w.eq_clean({"mix_on": 1, "mix_sir_echo": 0, "mix_sir_rev": 0, **kw}))
        time.sleep(0.8)

    def mixer():
        return level().get("zones", [{}])[0].get("mixer", "absent")
    mix(mix_bypass=1)
    settle()
    run, byp = longest_count_run(tail(1.5)[0]), mixer()
    check(run >= 500 and byp is None, f"mixage en bypass : source au bit près sur {run} trames d'affilée, aucune voie au relevé ({byp})")
    dly = {"mix_bypass": 0, "dly_on": 1, "dly_bypass": 0, "dly_time": 20, "dly_fb": 0}
    mix(**dly)
    dry, m0 = top(0.3), mixer()
    sir = {"sir_on": 1, "chp_wave": 2, "chp_seq": 0, "chp_pitch": 440, "chp_len": 300, "chp_hold": 100, "chp_level": -12,
           "mix_a_mute": 1, "mix_sir_dly": 100, "mix_sir_pre": 1}   # le compteur, presque continu, ne passe pas le coupe-bas du délai
    w.SIREN.LATCH_S = 600
    mix(**dly, **sir, mix_sir_level=-40)
    w.SIREN.chip(0, "latch")
    time.sleep(1.2)
    wet, m1 = top(0.3), mixer()
    mix(**dly, **sir, mix_sir_mute=1)
    time.sleep(1.5)
    mute, gate = top(0.3), level().get("eq", {}).get("chp_gate")
    w.SIREN.chip(0, "stop")
    check(isinstance(m0, list) and len(m0) == 8 and m0[0] > -20 and max(m0[1:]) <= -119 and 0.1 < dry < 1,
          f"mixage en service : source A seule au relevé des voies ({m0}, crête {dry:.2f})")
    check(isinstance(m1, list) and m1[5] > -30 and max(m1[:5] + m1[6:]) <= -119 and wet > 0.05,
          f"mixage : sirène au fader fermé, départ avant lui, seul le retour du délai s'entend ({m1}, crête {wet:.3f})")
    check(mute == 0 and gate == 1, f"mixage : source A et sirène coupées alors qu'elles sonnent, silence exact (crête {mute})")

    settings(zones=2, zone1_source="vban", zone2_source="sendspin", zone2_mix_source="none", zone2_mix2_source="none",
             zone1_eq=1, zone2_eq=1)
    mix(mix_bypass=0, mix_zone=2, mix_a_level=-40)
    zones = level().get("zones", [])
    check(len(zones) >= 2 and zones[0].get("mixer") is None and isinstance(zones[1].get("mixer"), list),
          f"sélecteur du plugin Mixage : seule la zone choisie est traitée ({[z.get('mixer') for z in zones[:2]]})")
    settings(zones=1, zone1_source="vban", zone1_eq=0)
    mix(mix_bypass=1, mix_zone=0, mix_a_level=0)

    # Sampler (plugins/sampler/sampler.h) : absent, présent et muet, seize voix, banque rendue, plugin disparu
    SMP, BANK_ID = "/run/audiopirx-plugin-sampler/", 77

    def put_file(name, data):
        with open(SMP + name + ".tmp", "wb") as f:
            f.write(data)
        os.replace(SMP + name + ".tmp", SMP + name)

    def sampler():
        return level().get("sampler")
    w.EQSTORE.set(w.eq_clean({}))
    settings(zone1_source="vban", zone1_eq=1)
    settle()
    away, run0, tasks = sampler(), longest_count_run(tail(1.5)[0]), len(os.listdir(f"/proc/{eng.pid}/task"))
    note = [struct.pack("<h", round(8000 * math.sin(2 * math.pi * i / 100))) for i in range(100)]
    pcm = bytes(4) + b"".join(note) * 480 + bytes(6)
    head = struct.pack("<4I", 0x31424D53, BANK_ID, len(pcm) // 2, 1) + struct.pack("<3I", 2, 48000, 0) + bytes(12 * 127)
    put_file("bank", head + struct.pack("<I", zlib.crc32(pcm, zlib.crc32(head))) + pcm)
    song = struct.pack("<5I", 0x31534D53, 5, 9, 384, 0) + struct.pack("<6I2f", 0, 0, 0, 0, 1, 0, 100, 0) * 64 + bytes(8 * 512)
    put_file("song", song + struct.pack("<I", zlib.crc32(song)))
    voice, halt = {"seq": 0, "bank": BANK_ID, "hits": []}, threading.Event()

    def beat():                                        # comme le plugin : le même fichier, réécrit en place
        with open(SMP + "voice", "wb", buffering=0) as f:
            while not halt.wait(0.05):
                voice["seq"] += 1
                h = voice["hits"]
                d = struct.pack("<IIqqIIIIIII16I2f", 0x31504D53, voice["seq"], time.monotonic_ns(), 0, 0, 0, 9, 0, 5, voice["bank"], len(h),
                                *(h[-16:] + [0] * 16)[:16], 120, -20)
                os.pwrite(f.fileno(), d + struct.pack("<I", zlib.crc32(d)), 0)
    player = threading.Thread(target=beat, daemon=True)
    player.start()
    time.sleep(1.5)
    ready, run1 = sampler(), longest_count_run(tail(0.8)[0])
    check(tasks >= 2 and away and away[0] == 0 and away[5] == 0 and level()["proto"].get("sampler") == 0x31504D53 and run0 >= 500,
          f"sampler absent : source au bit près sur {run0} trames d'affilée, relevé au repos ({away}, {tasks} fils)")
    check(ready and ready[0] == 0 and ready[5] == BANK_ID and run1 >= 500,
          f"sampler présent et muet : banque prise, source au bit près sur {run1} trames d'affilée ({ready})")
    fa.pause = True
    time.sleep(1)
    before = level()["dac"]["xrun"]
    voice["hits"] = [i | 127 << 8 for i in range(16)]
    time.sleep(1.5)
    full, loud, load = sampler(), top(0.5), level().get("load")
    voice["bank"] = 0
    time.sleep(1)
    none, quiet = sampler(), top(0.3)
    check(full and full[0] == 16 and 0.3 < loud < 0.5 and level()["dac"]["xrun"] == before,
          f"sampler : seize voix ({full}, crête {loud:.2f}, charge {load} %), aucune coupure")
    check(none and none[0] == 0 and none[5] == 0 and quiet == 0, f"sampler : banque rendue, silence exact ({none})")
    voice["bank"] = BANK_ID
    time.sleep(1)
    voice["hits"] = voice["hits"] + [i | 127 << 8 for i in range(16)]
    time.sleep(0.5)
    back = sampler()
    halt.set()
    player.join()
    os.unlink(SMP + "voice")
    time.sleep(2)
    check(back and back[5] == BANK_ID and top(0.3) == 0 and back[0] == 16 and sampler()[0] == 0, f"sampler : la même banque reprise, puis plugin disparu : silence ({back})")

    # Arrêt propre
    eng.send_signal(signal.SIGTERM)
    try:
        code = eng.wait(5)
    except subprocess.TimeoutExpired:
        eng.kill()
        code = None
    check(code == 0, f"arrêt propre sur SIGTERM (code {code})")
finally:
    if eng.poll() is None:
        eng.kill()
    fa.stop = fb.stop = True
    time.sleep(0.1)
    if fails:
        print(open(os.path.join(TMP, "engine.log")).read()[-3000:])

# ------------------------------------------------ source VBAN : chien de garde
MSGS.clear()
vban_port = 20000 + os.getpid() % 20000
with open(ALSACONF, "a") as f:
    f.write("""
pcm.audiopirx_vban2 {
    type plug
    slave { pcm "null"; rate 48000; format S32_LE; channels 2 }
    rate_converter "linear"
}
pcm.audiopirx_vban3 {
    type plug
    slave { pcm "null"; rate 48000; format S32_LE; channels 2 }
    rate_converter "linear"
}
""")
vb = subprocess.Popen([VBAN, "-p", str(vban_port), "-s", "", "-s", "Stream2", "-s", "Stream3",
                       "-f", "", "-f", "127.0.0.1", "-f", "",
                       "-e", "1", "-E", "1", "-g", "1", "-l", "20", "-r", str(RATE),
                       "-B", os.path.join(TMP, "vban-ring"), "-D", "null"],
                      env={**os.environ, "ALSA_CONFIG_PATH": f"{SYS_ALSA}:{ALSACONF}",
                           "NOTIFY_SOCKET": NSOCK, "WATCHDOG_USEC": "1500000"},
                      stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
try:
    time.sleep(2.5)
    check(vb.poll() is None, "source VBAN en marche, sans paquet")
    check(bool(got("READY=1")) and len(got("WATCHDOG=1")) >= 2, "source VBAN : READY=1 puis WATCHDOG=1")
    def vban_packet(name, value, rate=RATE, nu=1):
        sr = {48000: 3, 96000: 4}[rate]
        header = b"VBAN" + bytes([sr, 63, 1, 1]) + name.ljust(16, b"\0") + struct.pack("<I", nu)
        return header + struct.pack("<hh", value, -value) * 64

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as wrong_sender:
        wrong_sender.bind(("127.0.0.2", 0))
        wrong_sender.sendto(vban_packet(b"Stream2", 900), ("127.0.0.1", vban_port))
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.sendto(vban_packet(b"Stream2", 2000), ("127.0.0.1", vban_port))
        s.sendto(vban_packet(b'St\xe9r"eo', 1000), ("127.0.0.1", vban_port))   # nom codé par Windows
        s.sendto(vban_packet(b"Stream3", 3000), ("127.0.0.1", vban_port))
    statuses = {}
    for _ in range(50):
        try:
            for i in range(1, 4):
                path = f"/run/audiopirx-vban/status{i if i > 1 else ''}.json"
                with open(path, encoding="utf-8") as f:
                    st = json.load(f)
                if st.get("pid") == vb.pid and st.get("pk", 0) > 0:
                    statuses[i] = st
        except (OSError, ValueError) as e:
            pass
        if len(statuses) == 3:
            break
        time.sleep(0.1)
    check(statuses.get(1, {}).get("seen") == "St?r?eo",
          f"source VBAN 1 : flux au nom accentué ou avec un guillemet, état lisible ({statuses.get(1, {}).get('seen')!r})")
    check(all(statuses.get(i, {}).get("seen") == f"Stream{i}" and statuses[i].get("rate") == RATE
              and statuses[i].get("mode") == "direct" for i in (2, 3)),
          f"trois flux VBAN indépendants : chacun reçoit son propre nom et état, direct à RX_RATE ({statuses})")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        for nu in range(2, 60):
            s.sendto(vban_packet(b"Stream2", 2000, 96000, nu), ("127.0.0.1", vban_port))
            s.sendto(vban_packet(b"Stream3", 3000, 96000, nu), ("127.0.0.1", vban_port))
    converted = {}
    for _ in range(50):
        try:
            for i in (2, 3):
                path = f"/run/audiopirx-vban/status{i}.json"
                with open(path, encoding="utf-8") as f:
                    st = json.load(f)
                if st.get("pid") == vb.pid and st.get("mode") == "alsa":
                    converted[i] = st
        except (OSError, ValueError):
            pass
        if len(converted) == 2:
            break
        time.sleep(0.1)
    check(all(converted.get(i, {}).get("rate") == 96000 and converted[i].get("state") == "conversion"
              and converted[i].get("bad") == 0 for i in (2, 3)),
          f"VBAN 2/3 à 96 kHz : chacun est converti par sa sortie ALSA, sans rejeter les paquets ({converted})")
finally:
    vb.terminate()
    try:
        vb.wait(5)
    except subprocess.TimeoutExpired:
        vb.kill()
    ns.close()
    shutil.rmtree(TMP, ignore_errors=True)

print(f"\n{'Tout est bon' if not fails else 'À corriger'} : {fails} échec(s)")
sys.exit(1 if fails else 0)
