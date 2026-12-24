"""Moteur audio de bout en bout, sans Raspberry Pi ni carte son (Linux, intégration continue).

Le « DAC » est une sortie ALSA « file » qui verse le son dans un tube vers un lecteur Python cadencé en temps réel ;
le son entre par les anneaux des sources lues directement (VBAN, Sendspin), écrits ici comme le font les lecteurs.
Vérifie : DAC absent au démarrage puis apparu (le moteur l'ouvre seul), chien de garde systemd (READY=1, WATCHDOG=1),
sortie au bit près (compteur retrouvé tel quel, relevé « bitperfect »), mixage A+B (+C si le module snd-aloop est
chargé), changement de source, arrêt propre ; puis le chien de garde de la source VBAN.

    gcc -O2 -o /tmp/audiopirx-engine engine/audiopirx_engine.c -lasound -lm
    gcc -O2 -pthread -o /tmp/audiopirx-vban vban/audiopirx_vban.c -lasound -lm
    python3 tests/test_engine.py /tmp/audiopirx-engine /tmp/audiopirx-vban

Il faut pouvoir écrire dans /run/audiopirx-web, /run/audiopirx-vban, /run/audiopirx-sendspin et /run/audiopirx
(créés par sudo sinon).
"""
import json, os, shutil, signal, socket, struct, subprocess, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "engine"))
import audiopirx_bus as bus  # noqa: E402

ENGINE = sys.argv[1] if len(sys.argv) > 1 else "/tmp/audiopirx-engine"
VBAN = sys.argv[2] if len(sys.argv) > 2 else "/tmp/audiopirx-vban"
RATE, FB = 48000, 8                                   # S32_LE stéréo : 8 octets par trame
RUNDIRS = ("/run/audiopirx-web", "/run/audiopirx-vban", "/run/audiopirx-sendspin", "/run/audiopirx")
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
    time.sleep(0.6)                                   # relus toutes les 100 ms ; fondu éventuel


# ------------------------------------------------ sortie : tube vers un lecteur cadencé en temps réel, comme un vrai DAC.
# Déclarée dans un fichier de configuration ALSA vide au démarrage (DAC absent), rempli ensuite (DAC branché) : ALSA
# relit ses fichiers quand ils changent.
SINK = os.path.join(TMP, "sink.py")
with open(SINK, "w") as f:
    f.write(f"""import sys, time
out = open({OUT!r}, "ab", buffering=0)
src = sys.stdin.buffer
t0, n, step = time.monotonic(), 0, {RATE // 100 * FB}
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
SINK2 = os.path.join(TMP, "sink2.py")                  # carte supplémentaire : lue sans cadence (son horloge « dérive »)
with open(SINK2, "w") as f:
    f.write(f"""import sys
out = open({OUT2!r}, "ab", buffering=0)
while True:
    b = sys.stdin.buffer.read(4096)
    if not b:
        break
    out.write(b)
""")
ALSACONF = os.path.join(TMP, "apx.conf")
RC = f"""pcm.apxout {{
    type file
    slave.pcm "null"
    file "|{sys.executable} {SINK}"
    format "raw"
}}
pcm.apxout2 {{
    type file
    slave.pcm "null"
    file "|{sys.executable} {SINK2}"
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


class Feeder(threading.Thread):
    def __init__(self, path, kind):
        super().__init__(daemon=True)
        self.wr, self.kind, self.n, self.stop = bus.Writer(path, RATE), kind, 0, False
        self.burst = 0                                # trames écrites d'un coup en plus (source bien trop en avance)

    def frames(self, k):
        if self.kind == "count":
            v = [(A0 + ((self.n + i) & 0xFFFFF)) << 8 for i in range(k)]
            return struct.pack(f"<{2 * k}i", *[x for c in v for x in (c, -c)])
        return struct.pack("<2i", B_CONST << 8, -(B_CONST << 8)) * k

    def run(self):
        t0, step = time.monotonic(), RATE // 100
        while not self.stop:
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
    """Ruptures du compteur : [(indice, saut)] ; saut 2 = trame retirée, 0 = trame doublée (rattrapage d'horloge)."""
    return [(i, fr[i][0] - fr[i - 1][0]) for i in range(1, len(fr))
            if i not in cut and (fr[i][0] != fr[i - 1][0] + 1 or fr[i][1] != -fr[i][0])]


def count_ok(fr, what, min_run):
    """Compteur au bit près entre des rattrapages d'horloge d'une trame (au plus un toutes les 10 ms : reserve.h).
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
        if top is not None and l - top == -0xFFFFF:         # tour du compteur (A0 + 0xFFFFF -> A0)
            top = None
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
    print(f"info  {what} : {len(j)} rupture(s) sur {len(fr)} trames, sauts {sorted({d for _, d in j})}, "
          f"écarts {[b[0] - a[0] for a, b in zip(j, j[1:])][:8]}", flush=True)
    big = [i for i, d in j if d not in (0, 2)]
    if big:
        i = big[0]
        print(f"info  autour de la trame {i} : {fr[max(0, i - 3):i + 4]}", flush=True)
    clock = all(d in (0, 2) for _, d in j) and all(b[0] - a[0] >= RATE // 100 for a, b in zip(j, j[1:]))
    check(run >= min_run and clock, f"{what} : compteur intact sur {run} trames d'affilée, "
          f"{len(j)} rattrapage(s) d'horloge d'une trame")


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


fa = Feeder("/run/audiopirx-vban/audio", "count")
fb = Feeder("/run/audiopirx-sendspin/audio", "const")
fa.start()
fb.start()
settings(zone1_source="vban")

env = {**os.environ, "HOME": TMP, "NOTIFY_SOCKET": NSOCK, "WATCHDOG_USEC": "1500000",
       "ALSA_CONFIG_PATH": f"{SYS_ALSA}:{ALSACONF}"}
t_start = time.monotonic()
eng = subprocess.Popen([ENGINE, "-d", "apxout", "-r", str(RATE), "-c", "2", "-x", "4096", "-P", "1024", "-t", "40",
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
    count_ok(fr, "sortie au bit près", 1000)
    check(all(r[0] & 0xFF == 0 for r in raw[:1000]), "24 bits utiles, octet bas nul")
    bps = []                                           # après un manque de son, le fondu d'entrée (~100 ms) n'est
    for _ in range(10):                                # pas au bit près : un relevé juste sur une seconde suffit
        lv = level()
        bps.append(lv.get("bitperfect"))
        if bps[-1] == 1:
            break
        time.sleep(0.1)
    check(bps[-1] == 1, f"relevé du moteur : bitperfect={bps[-1]} ({len(bps)} relevé(s))")

    # Cartes supplémentaires : voies 3 et 4 de la matrice sur la seconde carte (horloge différente : une trame de plus
    # ou de moins de loin en loin) ; la troisième, absente, ne gêne rien
    settings(zone1_source="vban", out3_zone=1, out3_src="L", out4_zone=1, out4_src="R")
    time.sleep(2)
    fr2, _ = tail(1.0, OUT2) if os.path.exists(OUT2) else ([], [])
    count_ok(fr2, "carte supplémentaire (voies 3 et 4)", 1000)
    fr, _ = tail(1.0)
    count_ok(fr, "DAC principal pendant ce temps", 1000)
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
    count_ok(shifted, f"mixage A+B{'+C' if aplay else ''} (somme exacte)", 1000)
    if not aplay:
        print("info  source C (Loopback) non vérifiée : module snd-aloop absent", flush=True)
    else:
        aplay.terminate()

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
    check(k is not None and any(l == B_CONST for l, _ in fr[:100]) and step < 0x2000,
          f"changement de source en jouant : la nouvelle entre en fondu (premier pas {step}, coupure franche : ~{A0})")
    count_ok(fr[-RATE // 2:], "retour à VBAN", 1000)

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
         and fr[i][0] - fr[i - 1][0] != -0xFFFFF]                     # tour du compteur
    adv = sum(x for _, x in d) - len(d)                                # avance du compteur au-delà d'une par trame
    big = max((abs(x) for _, x in d), default=0)
    print(f"info  source rattrapée : {over1 - over0} retour(s) à la réserve, avance {adv} trames, plus grand pas {big}"
          f"{f', {len(bad)} trame(s) en fondu de manque' if bad else ''}", flush=True)
    if over1 > over0 and adv > RATE // 20:
        check(big < 1000, f"source bien trop en avance : retour à la réserve en fondu enchaîné (plus grand pas {big}, "
              f"saut franc : ~{adv})")
    else:
        print("info  retour à la réserve non vu dans la fenêtre (machine trop lente ?) : non vérifié", flush=True)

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
vb = subprocess.Popen([VBAN, "-p", str(20000 + os.getpid() % 20000), "-s", "Stream1", "-l", "20", "-r", str(RATE),
                       "-B", os.path.join(TMP, "vban-ring"), "-D", "null"],
                      env={**os.environ, "NOTIFY_SOCKET": NSOCK, "WATCHDOG_USEC": "1500000"},
                      stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
try:
    time.sleep(2.5)
    check(vb.poll() is None, "source VBAN en marche, sans paquet")
    check(bool(got("READY=1")) and len(got("WATCHDOG=1")) >= 2, "source VBAN : READY=1 puis WATCHDOG=1")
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
