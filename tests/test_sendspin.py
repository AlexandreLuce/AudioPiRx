#!/usr/bin/env python3
"""Lecteur Sendspin : transitions sans clic (trou dans le flux : fondus de 2 ms ; trame ajoutée ou retirée : glissement fin
sur le bloc avec numpy, moyenne des voisines sinon), volume en rampe. Sans réseau : aiohttp et aiosendspin sont remplacés par des modules vides.

    python3 tests/test_sendspin.py
"""
import os, struct, sys, types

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

p._put(bytearray(blk))
check(frames(p.bus.data) == [(A, -A)] * 480 and p.last == (A, -A), "bloc à 100 % : intact au bit près")

e = int(ss.EDGE_S * p.rate)
gap = frames(p._gap(500))
dec = [l for l, _ in gap[:e]]
check(len(gap) == 500 and all(x > y for x, y in zip([A] + dec, dec)) and dec[-1] < A // e + 1
      and all(f == (0, 0) for f in gap[e:]) and all(r == -l for l, r in gap),
      f"trou dans le flux : descente de {e} trames depuis la dernière, puis silence")
check(p.last == (0, 0), "après un trou : plus de dernière trame (un second trou est un silence pur)")

p.fadein, p.bus = True, Bus()
p._put(bytearray(blk))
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
            u = min(1.0, max(0.0, (k - 17) / (m - 35)))
            pos = k - (0.5 - 0.5 * math.cos(math.pi * u)) * (1 if plus else -1)
            err = max(err, abs(l / 256 / 4e6 - math.sin(w * pos)), abs(r / 256 / 4e6 - math.cos(w * pos)))
        check(isinstance(g, bytearray) and len(out) == m and out[:17] == src[:17] and out[-17:] == src[-17:] and 20 * math.log10(err) < -80,
              f"trame {'ajoutée' if plus else 'retirée'} par glissement : bords intacts, écart de {20 * math.log10(err):.0f} dB à 10 kHz")
    p.fadein, p.bus = True, Bus()
    p._put(ss.nudge(bytearray(sine), True))              # à la reprise après un trou : fondu et glissement ensemble
    check(len(p.bus.data) == len(sine) + 8 and frames(p.bus.data)[0] == (0, 0), "glissement puis fondu d'entrée : bloc modifiable")

p.volume, p.bus, p.gain = 50, Bus(), 1.0
p._put(bytearray(blk))
out = [l for l, _ in frames(p.bus.data)]
check(out[0] <= A and all(x >= y for x, y in zip(out, out[1:])) and out[-1] >= A * p._target_gain() - 1
      and out[0] - out[-1] > A * (1 - p._target_gain()) / 4,
      "volume baissé : rampe (pas de marche), sans dépasser la valeur visée")

# Volume tiré dans Music Assistant : une seule écriture sur la carte SD, 5 s après le dernier pas
import asyncio, tempfile  # noqa: E402
writes = []
ss.write_atomic = lambda path, txt, mode=0o644: writes.append(txt)
p.state, p.save_at, ss.SAVE_DELAY_S = {}, None, 0.05
ss.STATE_DIR = ss.Path(tempfile.mkdtemp())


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

print(f"\n{'Tout est bon' if not fails else 'À corriger'} : {fails} échec(s)")
sys.exit(1 if fails else 0)
