#!/usr/bin/env python3
"""Réactivité du moteur, mesurée sur le récepteur en marche (root) :

    sudo python3 tools/reactivite.py [passes]

- réglage : délai entre l'écriture d'un réglage (comme le fait la page web) et la première trame où il s'entend dans
  le flux commun ; s'y ajoute le tampon du DAC (« latency_ms » du relevé) ;
- départ : son perdu au début d'un morceau (trames comptées, jouées dans la sous-voie « test » du Loopback) ;
- calcul : part d'un cœur prise par le moteur, et période la plus longue si le moteur la donne.

La zone 1 passe sur la source « test », volume à -80 dB : rien ne s'entend. Les réglages en direct sont remis à la fin
(rien n'est écrit dans /etc). Environ 20 s.
"""
import json, os, random, signal, struct, subprocess, sys, tempfile, time

sys.path[:0] = [os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "engine"), "/opt/audiopirx-web"]
import audiopirx_bus as bus  # noqa: E402

RUN, LEVEL = "/run/audiopirx-web", "/dev/shm/audiopirx-level"
BASE = 1 << 20                                        # trame k : (BASE + k) << 8, soit -18 dBFS au moins


def put(name, text):
    tmp = os.path.join(RUN, name + ".essai")
    with open(tmp, "w") as f:
        f.write(text)
    os.replace(tmp, os.path.join(RUN, name))
    return time.monotonic()


def level():
    with open(LEVEL) as f:
        return json.load(f)


def cpu(pid):
    with open(f"/proc/{pid}/stat") as f:
        p = f.read().rsplit(")", 1)[1].split()
    return (int(p[11]) + int(p[12])) / os.sysconf("SC_CLK_TCK")


def stats(v):
    v = sorted(v)
    return f"moyenne {sum(v) / len(v):.1f} ms, au pire {v[-1]:.1f} ms ({len(v)} mesures)" if v else "aucune mesure"


def ramp(fr):
    """Numéro de la première trame de l'essai reconnue dans fr (8 trames comptées de suite), None sinon : ni le fondu
    d'entrée de 2 ms ni une autre musique ne s'y trompent."""
    for k in range(len(fr) - 8):
        if fr[k] >= BASE << 8 and all(fr[k + i + 1] - fr[k + i] == 256 for i in range(8)):
            return (fr[k] >> 8) - BASE
    return None


class Tap:
    """Suit le flux commun ; next() renvoie (heure, première trame, dernière trame) de la voie gauche."""

    def __init__(self):
        self.r = bus.Reader()
        self.r.read_nowait(1, 1 << 16)

    def next(self, until):
        while time.monotonic() < until:
            b = self.r.read_nowait(1, 1 << 16)
            if b:
                d = bytes(b.data)
                return time.monotonic(), struct.unpack("<%di" % (len(d) // 4), d)[::2]
            time.sleep(0.0005)
        return None, ()


def main():
    passes = int(sys.argv[1]) if len(sys.argv) > 1 else 40
    saved = {n: open(os.path.join(RUN, n)).read() for n in ("dsp", "eq") if os.path.exists(os.path.join(RUN, n))}
    rate = level()["rate"]
    raw = tempfile.NamedTemporaryFile(prefix="reactivite-", suffix=".raw")
    raw.write(b"".join(struct.pack("<ii", (BASE + k) << 8, (BASE + k) << 8) for k in range(rate * 12)))
    raw.flush()
    dsp = "ZONES=1\nZONE1_SOURCE=%s\nZONE1_VOLUME_DB=-80\nZONE1_EQ=1\n"
    eq = "EQ_ON=1\nEQ_BYPASS=0\nEQ_GAIN=%g\n"
    play = ["aplay", "-q", "-D", "audiopirx_test", "-t", "raw", "-f", "S32_LE", "-c", "2", "-r", str(rate), raw.name]
    kid = None
    try:
        for mode in ("test", "auto"):
            put("dsp", dsp % mode)
            put("eq", "")
            time.sleep(0.4)
            lost = []
            for _ in range(6):
                tap = Tap()
                kid = subprocess.Popen(play)
                end, first = time.monotonic() + 3, None
                while first is None and time.monotonic() < end:
                    _, fr = tap.next(end)
                    first = ramp(fr)
                kid.kill()
                kid.wait()
                if first is not None:
                    lost.append(1000.0 * first / rate)
                time.sleep(0.25 + random.random() * 0.1)
            print(f"départ, source {'imposée' if mode == 'test' else 'automatique'} : son perdu (dont fondu de 2 ms), {stats(lost)}", flush=True)
        put("dsp", dsp % "test")
        kid = subprocess.Popen(play)
        time.sleep(0.6)
        tap, late, gain = Tap(), [], 0.0
        pid, c0, t0 = level()["pid"], None, time.monotonic()
        c0 = cpu(pid)
        prev = None
        for _ in range(passes):
            tap.next(time.monotonic() + 1)
            gain = -6.0 if gain == 0.0 else 0.0
            t, end, prev = put("eq", eq % gain), time.monotonic() + 1, None
            while time.monotonic() < end:
                now, fr = tap.next(end)
                if fr and prev is not None and abs(fr[-1] / prev - 1) > 0.02:
                    late.append(1000 * (now - t))
                    break
                prev = fr[-1] if fr else prev
            time.sleep(0.12 + random.random() * 0.1)
        lv = level()
        print("réglage : premier effet,", stats(late))
        print(f"  puis tampon du DAC : {lv['latency_ms']:.1f} ms")
        print(f"calcul : {100 * (cpu(pid) - c0) / (time.monotonic() - t0):.1f} % d'un cœur"
              + (f", période la plus longue {lv['load'][1]:.0f} % du temps disponible" if lv.get("load") else ""))
        print(f"incidents DAC : {lv['dac']['xrun']}")
    finally:
        if kid and kid.poll() is None:
            kid.send_signal(signal.SIGKILL)
            kid.wait()
        for n in ("dsp", "eq"):
            if n in saved:
                put(n, saved[n])
            else:
                os.unlink(os.path.join(RUN, n))


if __name__ == "__main__":
    main()
