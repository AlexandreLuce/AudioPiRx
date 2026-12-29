"""Vérifie l'anneau partagé écrit en Python (lecteur Sendspin) avec le lecteur Python, sans Raspberry Pi (Linux).

    python3 tests/test_bus.py
"""
import os
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "engine"))
import audiopirx_bus as bus  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what)
    fails += not ok


path = os.path.join(tempfile.mkdtemp(), "audio")
w = bus.Writer(path, 48000, frames=1 << 14)
r = bus.Reader(path)
check(r.state() == "stall", "anneau neuf : en attente (stall)")


def block(start, n):
    return struct.pack(f"<{2 * n}i", *[v for i in range(start, start + n) for v in (i, -i)])


ok = True
for k in range(3):                                     # 3 × 6000 trames : passe le bout de l'anneau (16384)
    w.write(block(k * 6000, 6000))
    blk = r.read_nowait(frames=1, max_frames=8000)
    ok &= blk is not None and blk.frames == 6000 and blk.rate == 48000
    ok &= blk is not None and struct.unpack_from("<2i", blk.data, 0) == (k * 6000, -k * 6000)
    ok &= blk is not None and struct.unpack_from("<2i", blk.data, 5999 * 8) == (k * 6000 + 5999, -(k * 6000 + 5999))
check(ok, "3 blocs de 6000 trames relus intacts, à cheval sur le bout de l'anneau")
check(r.state() == "running", "état : son reçu (running)")
w.heartbeat(bus.STALL)
check(r.state() == "stall", "plus de son : stall")
sn = r.snapshot()
check(sn.wpos == 18000 and sn.pid == os.getpid(), "position 18000, pid de l'écrivain")
# Lu par un autre processus pendant l'écriture : ni position ni état à moitié écrits (le moteur coupait alors le son)
w.wpos = 0x01020000                                    # des octets partout : une écriture partielle se verrait
w.write(bytes(8))
TEAR = """
import mmap, sys, time
f = open(sys.argv[1], "rb"); v = memoryview(mmap.mmap(f.fileno(), 4096, access=mmap.ACCESS_READ)).cast("I")
t, bad, n = time.monotonic() + 2, 0, 0
while time.monotonic() < t:
    for _ in range(1000):
        p, s = v[11], v[16]; n += 1
        bad += not 0x01020000 < p < 0x01FF0000 or s != 1
print(bad, n)
"""
kid = subprocess.Popen([sys.executable, "-c", TEAR, path], stdout=subprocess.PIPE, text=True)
while kid.poll() is None:
    for _ in range(200):
        w.write(bytes(8))
        w.heartbeat(bus.RUNNING)
bad, n = map(int, kid.stdout.read().split())
check(bad == 0 and n > 10000, f"en-tête lu pendant l'écriture : {bad} valeur à moitié écrite sur {n} lectures")
w.close()
check(not os.path.exists(path), "fichier retiré à la fermeture")
r.close()

print(f"\n{'ÉCHEC' if fails else 'Tout est bon'} : {fails} échec(s)")
sys.exit(1 if fails else 0)
