#!/usr/bin/env python3
"""Lecteur Sendspin : transitions sans clic (trou dans le flux : fondus de 2 ms ; trame ajoutée ou retirée : glissement fin
sur le bloc avec numpy, moyenne des voisines sinon), volume en rampe. Sans réseau : aiohttp et aiosendspin sont remplacés par des modules vides.

    python3 tests/test_sendspin.py
"""
import os, struct, sys, time, types

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "sendspin"))
sys.path.insert(0, os.path.join(ROOT, "engine"))


class _Any(types.ModuleType):
    def __getattr__(self, name):
        return type(name, (), {})


for m in ("aiohttp", "aiosendspin", "aiosendspin.client", "aiosendspin.models", "aiosendspin.models.core",
          "aiosendspin.models.player", "aiosendspin.models.types", "aiosendspin.noise"):
    sys.modules.setdefault(m, _Any(m))
sys.modules["aiohttp"].web = _Any("aiohttp.web")

import audiopirx_sendspin as ss  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what, flush=True)
    fails += not ok


class Bus:
    def __init__(self):
        self.data = bytearray()

    def write(self, b):
        self.data += b


def frames(b):
    v = struct.unpack(f"<{len(b) // 4}i", bytes(b))
    return [(v[i], v[i + 1]) for i in range(0, len(v), 2)]


p = object.__new__(ss.Player)
p.rate, p.volume, p.muted, p.gain, p.last, p.fadein, p.bus = 48000, 100, False, 1.0, (0, 0), False, Bus()
A = 400_000_000
blk = bytearray(struct.pack("<2i", A, -A) * 480)

p.faded = 0
p._put(p._shape(bytearray(blk)))
check(frames(p.bus.data) == [(A, -A)] * 480 and p.last == (A, -A), "bloc à 100 % : intact au bit près")

e = int(ss.EDGE_S * p.rate)
gap = frames(p._gap(500))
dec = [l for l, _ in gap[:e]]
check(len(gap) == 500 and all(x > y for x, y in zip([A] + dec, dec)) and dec[-1] < A // e + 1
      and all(f == (0, 0) for f in gap[e:]) and all(r == -l for l, r in gap),
      f"trou dans le flux : descente de {e} trames depuis la dernière, puis silence")
check(p.last == (0, 0), "après un trou : plus de dernière trame (un second trou est un silence pur)")

p._put(bytearray(blk))
cut = [f for k in (50, 1, 300) for f in frames(p._gap(k))]
check(cut[:351] == gap[:351], "fondu de sortie étalé sur plusieurs dépôts : le même que d'un seul coup")

p.fadein, p.bus = True, Bus()
p._put(p._shape(bytearray(blk)))
out = frames(p.bus.data)
ramp = [l for l, _ in out[:e]]
check(ramp[0] == 0 and all(x < y for x, y in zip(ramp, ramp[1:])) and out[e:] == [(A, -A)] * (480 - e) and not p.fadein,
      f"reprise après un trou : montée de {e} trames, puis le bloc intact")

two = bytearray(struct.pack("<8i", 0, 0, 100, 100, 300, 300, 400, 400))
add = frames(ss.nudge(two, True))
rem = frames(ss.nudge(two, False))
check(len(add) == 5 and len(rem) == 3
      and all(abs(b[0] - a[0]) <= 300 for a, b in zip(add, add[1:])) and all(abs(b[0] - a[0]) <= 300 for a, b in zip(rem, rem[1:])),
      "trame ajoutée ou retirée : moyenne des voisines, pas de marche")

if ss.np is None:
    print("info  numpy absent : glissement fin non essayé")
else:                                                    # sinus de 10 kHz : le glissement ne lui ajoute presque rien
    import math
    n, w = 1200, 2 * math.pi * 10000 / 48000
    sine = bytearray(struct.pack(f"<{2 * n}i", *(256 * round(4e6 * f(w * i)) for i in range(n) for f in (math.sin, math.cos))))
    for plus in (True, False):
        g = ss.nudge(bytearray(sine), plus)
        out, src, m = frames(g), frames(sine), n + (1 if plus else -1)
        err = 0.0
        for k, (l, r) in enumerate(out):                 # amplitude (sinus et cosinus : module constant) et phase attendue
            u = min(1.0, max(0.0, (k - (n - ss.GL_LEN) // 2 + 1) / (ss.GL_LEN + (2 if plus else 0))))   # au milieu du bloc
            pos = k - (0.5 - 0.5 * math.cos(math.pi * u)) * (1 if plus else -1)
            err = max(err, abs(l / 256 / 4e6 - math.sin(w * pos)), abs(r / 256 / 4e6 - math.cos(w * pos)))
        check(isinstance(g, bytearray) and len(out) == m and out[:88] == src[:88] and out[-88:] == src[-88:] and 20 * math.log10(err) < -80,
              f"trame {'ajoutée' if plus else 'retirée'} par glissement : bords intacts, écart de {20 * math.log10(err):.0f} dB à 10 kHz")
    big, t0 = bytearray(2400 * 8), time.process_time()
    for _ in range(100):
        ss.nudge(big, False)
    dt = (time.process_time() - t0) * 10
    check(dt < 8, f"glissement d'un bloc de 25 ms à 96 kHz : {dt:.2f} ms de calcul")   # 30 ms autrefois : le dépôt ne suivait plus
    p.fadein, p.bus = True, Bus()
    p._put(p._shape(ss.nudge(bytearray(sine), True)))              # à la reprise après un trou : fondu et glissement ensemble
    check(len(p.bus.data) == len(sine) + 8 and frames(p.bus.data)[0] == (0, 0), "glissement puis fondu d'entrée : bloc modifiable")

# Ligne du temps : blocs de 25 ms à 96 kHz (heures arrondies à la µs), dépôts irréguliers (0,5 à 30 ms) : à chaque
# instant, les trames dues et elles seules ; puis un trou, un saut en arrière, la fin
import collections, random  # noqa: E402
random.seed(4)
FR = 1e6 / 96000
N = 2400


def player():
    q = object.__new__(ss.Player)
    q.rate, q.volume, q.muted, q.gain, q.last, q.fadein, q.faded, q.bus = 96000, 100, False, 1.0, (0, 0), False, 0, Bus()
    q.queue, q.wt, q.cur, q.pos, q.quiet_us, q.stats = collections.deque(), None, None, 0, 0.0, collections.Counter()
    return q


def tone(a):                                             # compteur sur 24 bits : chaque trame se reconnaît
    return bytearray(struct.pack(f"<{2 * N}i", *(v for i in range(a, a + N) for v in ((100000 + i) << 8, -(100000 + i) << 8))))


q = player()
T0 = 1_000_000
q.queue.extend((round(T0 + k * N * FR) + random.choice((-1, 0, 1)), tone(k * N)) for k in range(80))
now, worst = T0 - 7000.0, 0.0
while now < T0 + 1_900_000:
    now += random.choice((500, 4000, 4200, 9000, 30000))
    q._deposit(now)
    if now > T0:
        worst = max(worst, abs(len(q.bus.data) / 8 * FR - (now - T0)))
out = frames(q.bus.data)
check(all(f == ((100000 + i) << 8, -(100000 + i) << 8) for i, f in enumerate(out)) and worst < 25 and not q.stats["resyncs"],
      f"dépôt juste à temps : {len(out)} trames intactes, réserve juste à {worst:.0f} µs près")
end = q.wt
q.queue.clear()                                          # saut dans le morceau : la suite reprend 80 ms plus tard
q.cur = None
q.queue.append((round(end + 80000), tone(0)))
for _ in range(60):
    now += 4000
    q._deposit(now)
new = frames(q.bus.data)[len(out):]
i0 = next(i for i, f in enumerate(new) if i > 400 and f != (0, 0))
step = max(abs(b[0] - a[0]) for a, b in zip([out[-1]] + new, new))
check(abs(i0 - 0.08 * 96000) <= 2 and step < out[-1][0] / 90 and all(f == (0, 0) for f in new[192:i0]),
      f"trou de 80 ms : silence exact ({i0 / 96:.1f} ms), le bloc à son heure, fondus sans marche")
q.queue.append((round(q.wt - 60000), tone(0)))           # bloc déjà passé en entier : jamais joué en retard
n0 = q.stats["late"]
q._deposit(now + 4000)
check(q.stats["late"] == n0 + 1 and q.cur is None, "bloc dont l'heure est passée : écarté")
for _ in range(300):
    now += 4000
    q._deposit(now)
check(q.wt is None and frames(q.bus.data)[-1] == (0, 0), "plus rien à jouer : silence pendant 1 s, puis anneau en attente")

p.volume, p.bus, p.gain = 50, Bus(), 1.0
p._put(p._shape(bytearray(blk)))
out = [l for l, _ in frames(p.bus.data)]
check(out[0] <= A and all(x >= y for x, y in zip(out, out[1:])) and out[-1] >= A * p._target_gain() - 1
      and out[0] - out[-1] > A * (1 - p._target_gain()) / 4,
      "volume baissé : rampe (pas de marche), sans dépasser la valeur visée")

# Volume tiré dans Music Assistant : une seule écriture sur la carte SD, 5 s après le dernier pas
import asyncio, tempfile  # noqa: E402
writes = []
ss.write_atomic = lambda path, txt, mode=0o644: writes.append(txt)
p.state, p.save_at, ss.SAVE_DELAY_S = {}, None, 0.05
p.state_dir = ss.Path(tempfile.mkdtemp())


async def drag():
    for v in range(30, 80, 2):
        p.volume = v
        p._save_state()
    n0 = len(writes)
    await asyncio.sleep(0.15)
    return n0
n0 = asyncio.run(drag())
check(n0 == 0 and len(writes) == 1 and '"volume": 78' in writes[0] and p.save_at is None,
      f"volume changé 25 fois de suite : une seule écriture, la dernière valeur ({n0} puis {len(writes)})")
p._save_state(True)
check(len(writes) == 2, "réglage hors volume (retard de sortie), arrêt : écrit tout de suite")

# Trois lecteurs : chacun son identité, son anneau, son état, ses demandes ; le lecteur 1 garde ses chemins d'avant
i1, i2, i3 = (ss.instance(n, {"SENDSPIN_NAME": "Salon"}, {}) for n in (1, 2, 3))
check((i1["src"], i1["name"], i1["port"], str(i1["state_dir"]), i1["bus"], i1["status"], i1["cmd"])
      == ("sendspin", "Salon", 8928, "/var/lib/audiopirx-sendspin", "/run/audiopirx-sendspin/audio",
          "/dev/shm/audiopirx-sendspin.json", "/run/audiopirx-web/sendspin-cmd"),
      "lecteur 1 : source, nom, port et chemins d'avant")
check((i2["src"], i2["name"], i2["port"], i3["src"], i3["name"], i3["port"])
      == ("sendspin2", "Salon 2", 8929, "sendspin3", "Salon 3", 8930), "lecteurs 2 et 3 : source, nom et port à eux")
check(all(len({i[k] for i in (i1, i2, i3)}) == 3 for k in ("src", "name", "port", "state_dir", "bus", "status", "cmd")),
      "rien de commun entre les trois lecteurs (dossier d'état, anneau, état publié, demandes)")
c2 = ss.instance(2, {"SENDSPIN_NAME": "AudioPiRx 1", "SENDSPIN2_NAME": "Platine B", "SENDSPIN2_PORT": "9001"}, {})
check((c2["name"], c2["port"], ss.instance(3, {"SENDSPIN_NAME": "AudioPiRx 1"}, {})["name"])
      == ("Platine B", 9001, "AudioPiRx 3"), "nom et port réglés (SENDSPIN2_NAME, SENDSPIN2_PORT) ; « AudioPiRx 1 » -> « AudioPiRx 3 »")
try:
    ss.instance(4, {}, {})
    check(False, "lecteur 4 refusé")
except ValueError:
    check(True, "lecteur 4 refusé")

# Réserve du moteur : chaque lecteur lit celle de sa propre source
ss.read_level = lambda: {"latency_ms": 8.0, "sources": [{"name": "sendspin", "direct": 1, "reserve_ms": 60.0},
                                                        {"name": "sendspin2", "direct": 1, "reserve_ms": 40.0}]}
p.src = "sendspin2"
lead2 = p._lead_us()
p.src = "sendspin3"                       # pas encore ouverte par le moteur : la réserve qu'elle aura
check((lead2, p._lead_us()) == (48000, 68000), "avance du dépôt : réserve de sa propre source + tampon de la carte")

# Lecture / pause : commande choisie d'après l'état du groupe et ce que Music Assistant accepte
p.controls, p.playback = ("play", "pause", "next"), "playing"
t1 = (p.transport("toggle"), p.transport("play"), p.transport("pause"))
p.playback = "stopped"
t2 = p.transport("toggle")
p.playback = None
check(t1 == ("pause", "play", "pause") and t2 == "play" and p.transport("toggle") == "play",
      "bouton lecture / pause : pause quand le groupe joue, lecture sinon")
p.controls, p.playback = ("play", "stop"), "playing"
check(p.transport("toggle") == "stop", "serveur sans « pause » : « stop » à la place")
p.controls = ()
check(p.transport("toggle") is None and p.transport("play") is None, "serveur qui n'accepte rien : aucune commande envoyée")


class _Client:
    sent = []

    async def send_group_command(self, cmd):
        self.sent.append(cmd)


ss.MediaCommand = lambda v: v
p.client, p.controls, p.playback, p.last_error = _Client(), ("play", "pause"), "playing", "avant"
asyncio.run(p._transport("toggle"))
p.controls = ()
asyncio.run(p._transport("play"))
check(_Client.sent == ["pause"] and p.last_error.startswith("Music Assistant"),
      "commande envoyée au serveur par le rôle controller ; refus signalé dans l'état, rien d'envoyé")



# Arrêt : Music Assistant se reconnecte dès la coupure, port encore ouvert ; le serveur web attend la fin de ses liaisons
class _Ws:
    code = None

    async def close(self, code=1000):
        self.code = code


class _Link:
    """Client et écoute à la fois : attach_websocket dure autant que la liaison, stop attend les liaisons ouvertes."""

    def __init__(self, player, stuck=False):
        self.p, self.stuck, self.up, self.tasks, self.ws, self.stopped = player, stuck, None, [], [], False

    def connect(self):
        self.ws.append(_Ws())
        self.tasks.append(asyncio.ensure_future(self.p._on_connection(self.ws[-1])))

    async def attach_websocket(self, ws):
        self.up = asyncio.Event()
        await self.up.wait()

    async def disconnect(self):
        if not self.stuck:
            self.up.set()
        self.connect()
        await asyncio.sleep(0.01)

    async def stop(self):
        await asyncio.gather(*self.tasks)
        self.stopped = True


async def halt(stuck):
    p.closing = False
    p.client = link = _Link(p, stuck)
    link.connect()
    await asyncio.sleep(0.01)
    t = time.monotonic()
    try:
        await asyncio.wait_for(p._shutdown(link), 2)
    except asyncio.TimeoutError:
        pass
    return link, time.monotonic() - t
ss.STOP_S = 0.5
link, dt = asyncio.run(halt(False))
check(link.stopped and dt < 0.3 and [w.code for w in link.ws] == [None, 1001],
      f"arrêt : reconnexion de Music Assistant refusée, fermeture sans attendre ({1000 * dt:.0f} ms)")
link, dt = asyncio.run(halt(True))
check(not link.stopped and 0.4 < dt < 1.5, f"arrêt : liaison qui ne se ferme pas, abandonnée après STOP_S ({1000 * dt:.0f} ms)")

import subprocess  # noqa: E402
_conf = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "conf", "audiopirx.conf")
_r = subprocess.run(["sh", "-c", 'set -e; . "$1"; printf "%s|%s|%s" "$SENDSPIN_NAME" "$SENDSPIN2_NAME" "$SENDSPIN3_NAME"', "sh", _conf],
                    capture_output=True, text=True)
check(_r.returncode == 0 and _r.stdout == "AudioPiRx 1|AudioPiRx 2|AudioPiRx 3" and not _r.stderr,
      f"réglages d'usine lus par le shell (install.sh) : noms des trois lecteurs entiers ({_r.stdout!r} {_r.stderr.strip()!r})")

print(f"\n{'Tout est bon' if not fails else 'À corriger'} : {fails} échec(s)")
sys.exit(1 if fails else 0)
