#!/usr/bin/env python3
"""Écoute longue d'AudioPiRx, sur le Pi, avec le moteur en service (rien n'est arrêté ni réglé).

Toutes les PERIODE secondes, la source change, dans cet ordre, en boucle :
  vban     flux VBAN envoyé en UDP à 127.0.0.1 (nom et port de /etc/default/audiopirx) : chaîne réelle, lecteur VBAN
           puis anneau partagé puis moteur
  test     son joué dans la sous-voie « test » du Loopback (aplay -D audiopirx_test) : chemin des autres lecteurs
  les deux VBAN et Loopback ensemble (passage d'une source à l'autre selon la zone)
  silence  rien : le moteur repasse au repos
Les deux sons sont des sinus à -60 dBFS (--niveau), à peine audibles mais au-dessus du seuil de son du moteur
(-70 dBFS) : 440 Hz pour VBAN, 1 kHz pour le Loopback. La zone garde ses réglages : si elle est réglée sur une seule
source, elle ne bascule pas, mais chaque source est lue et décodée par le moteur (état « sound »), ce que vérifie le
bilan.

Toutes les 5 s, une ligne JSON dans le journal (--log) : phase, source vue par le moteur, xruns et pertes de la carte
principale et des cartes en plus, réserve, mémoire (RSS) et charge du moteur, de la page et des lecteurs VBAN et
Sendspin, température, limitation de fréquence (vcgencmd), relances du moteur. À la fin (durée écoulée ou Ctrl-C,
SIGTERM), un bilan : xruns gagnés, mémoire au début et à la fin de chaque service, relances, températures.

  python3 tools/soak.py --heures 12 --log ~/soak.jsonl      # bilan sur la sortie, aussi en dernière ligne du journal
Code de sortie : 0 si aucun xrun, aucune relance, une mémoire stable (moins de 8 Mo gagnés par service) et chaque
source entendue par le moteur dans sa phase ; 1 sinon.
"""
import argparse
import json
import math
import os
import re
import signal
import socket
import struct
import subprocess
import sys
import threading
import time

LEVEL = "/dev/shm/audiopirx-level"
CONF = "/etc/default/audiopirx"
UNITS = ("audiopirx-engine", "audiopirx-web", "audiopirx-front", "audiopirx-vban", "audiopirx-sendspin",
         "audiopirx-sendspin2", "audiopirx-sendspin3")
PHASES = ("vban", "test", "les deux", "silence")
SR_LIST = (6000, 12000, 24000, 48000, 96000, 192000, 384000, 8000, 16000, 32000, 64000, 128000, 256000, 512000,
           11025, 22050, 44100, 88200, 176400, 352800, 705600)
GROWTH_MAX_KB = 8 * 1024
EXPECT = {"vban": {"vban"}, "test": {"test"}, "les deux": {"vban", "test"}}   # sources à entendre par phase
AMP = 10 ** (-60 / 20)                                # --niveau


def conf():
    out = {}
    try:
        for ln in open(CONF, encoding="utf-8"):
            m = re.match(r'\s*([A-Z0-9_]+)=(.*)', ln)
            if m:
                out[m.group(1)] = m.group(2).strip().strip('"\'')
    except OSError:
        pass
    return out


_TABLES = {}


def sine_s16(freq, rate, n0, k):
    """k trames stéréo 16 bits d'un sinus (fréquence entière : une seconde de son, calculée une fois, se répète)."""
    t = _TABLES.get((freq, rate))
    if t is None:
        w = 2 * math.pi * freq / rate
        v = [int(32767 * AMP * math.sin(w * i)) for i in range(rate)]
        t = _TABLES[(freq, rate)] = struct.pack(f"<{2 * rate}h", *[x for s in v for x in (s, s)]) * 2
    i = (n0 % rate) * 4
    return t[i:i + 4 * k]


class VbanSender(threading.Thread):
    """Flux VBAN 16 bits stéréo vers 127.0.0.1, au rythme de l'horloge du système, tant que `on` est vrai."""
    NBS = 128

    def __init__(self, port, stream, rate):
        super().__init__(daemon=True, name="vban")
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.port, self.rate = port, rate
        self.stream = stream.encode()[:16].ljust(16, b"\0")
        self.sr = SR_LIST.index(rate) if rate in SR_LIST else 3
        self.on, self.quit, self.sent, self.nu = False, False, 0, 0

    def run(self):
        t0, n = None, 0
        while not self.quit:
            if not self.on:
                t0 = None
                time.sleep(0.01)
                continue
            if t0 is None:
                t0, n = time.monotonic(), 0
            hdr = b"VBAN" + bytes((self.sr, self.NBS - 1, 1, 1)) + self.stream + struct.pack("<I", self.nu)
            self.sock.sendto(hdr + sine_s16(440.0, self.rate, self.sent, self.NBS), ("127.0.0.1", self.port))
            self.sent += self.NBS
            self.nu = (self.nu + 1) & 0xFFFFFFFF
            n += self.NBS
            d = t0 + n / self.rate - time.monotonic()
            if d > 0:
                time.sleep(d)
            elif d < -0.2:                            # endormi trop longtemps : on repart sans rattraper en rafale
                t0, n = time.monotonic(), 0


class LoopPlayer:
    """aplay dans la sous-voie « test » du Loopback, nourri d'un sinus (fil à part)."""

    def __init__(self, rate):
        self.rate, self.p, self.th = rate, None, None

    def start(self):
        if self.p:
            return
        self.p = subprocess.Popen(["aplay", "-q", "-D", "audiopirx_test", "-t", "raw", "-f", "S16_LE", "-c", "2",
                                   "-r", str(self.rate)], stdin=subprocess.PIPE, stderr=subprocess.PIPE)
        self.th = threading.Thread(target=self._feed, args=(self.p,), daemon=True)
        self.th.start()

    def _feed(self, p):
        n, k = 0, self.rate // 50
        try:
            while p.poll() is None:
                p.stdin.write(sine_s16(1000.0, self.rate, n, k))   # aplay bloque au rythme de la carte
                n += k
        except (BrokenPipeError, ValueError, OSError):
            pass

    def stop(self):
        p, self.p = self.p, None
        if p:
            try:
                p.stdin.close()
            except OSError:
                pass
            p.terminate()
            try:
                p.wait(3)
            except subprocess.TimeoutExpired:
                p.kill()
            err = p.stderr.read().decode(errors="replace") if p.stderr else ""
            err = "\n".join(ln for ln in err.splitlines() if ln.strip() and "Interrupted system call" not in ln)
            return err[-300:]                         # sans le message de l'arrêt demandé
        return ""


def main_pid(unit):
    try:
        out = subprocess.run(["systemctl", "show", "-p", "MainPID", "--value", unit], capture_output=True,
                             text=True, timeout=5).stdout.strip()
        return int(out or 0)
    except (OSError, ValueError, subprocess.TimeoutExpired):
        return 0


def proc(pid):
    """RSS (Ko) et temps CPU (s) d'un processus."""
    if not pid:
        return None, None
    try:
        rss = int(re.search(r"VmRSS:\s+(\d+)", open(f"/proc/{pid}/status").read()).group(1))
        f = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
        return rss, (int(f[11]) + int(f[12])) / os.sysconf("SC_CLK_TCK")
    except (OSError, AttributeError, IndexError, ValueError):
        return None, None


def level():
    try:
        return json.load(open(LEVEL))
    except (OSError, ValueError):
        return {}


def temp_c():
    try:
        return int(open("/sys/class/thermal/thermal_zone0/temp").read()) / 1000
    except (OSError, ValueError):
        return None


def throttled():
    try:
        out = subprocess.run(["vcgencmd", "get_throttled"], capture_output=True, text=True, timeout=3).stdout
        return int(re.search(r"0x([0-9a-fA-F]+)", out).group(1), 16)
    except (OSError, AttributeError, ValueError, subprocess.TimeoutExpired):
        return None


def xruns(lv):
    dac = lv.get("dac") or {}
    ex = lv.get("extra") or []
    return {"dac": dac.get("xrun", 0), "extra": sum(e.get("xrun", 0) for e in ex),
            "drops": sum(e.get("drops", 0) for e in ex)}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--heures", type=float, default=1.0)
    ap.add_argument("--periode", type=float, default=60.0, help="secondes par source (60)")
    ap.add_argument("--log", default=os.path.expanduser("~/soak.jsonl"))
    ap.add_argument("--niveau", type=float, default=-60.0, help="niveau des sinus en dBFS (-60)")
    a = ap.parse_args()
    global AMP
    AMP = 10 ** (min(a.niveau, -6.0) / 20)

    c = conf()
    rate = int(c.get("RX_RATE") or 48000)
    vban = VbanSender(int(c.get("VBAN_PORT") or 6980), c.get("VBAN_STREAM", "Stream1") or "Stream1", rate)
    vban.start()
    loop = LoopPlayer(rate)
    stop = threading.Event()
    for s in (signal.SIGINT, signal.SIGTERM):
        signal.signal(s, lambda *_: stop.set())

    log = open(a.log, "a", buffering=1, encoding="utf-8")
    t_start = time.time()
    end = time.monotonic() + a.heures * 3600
    pids = {u: main_pid(u) for u in UNITS}
    first, last, cpu0 = {}, {}, {}
    restarts = {u: 0 for u in UNITS}
    x0 = xruns(level())
    temps, thr_any, aplay_err, heard, zone_src = [], 0, [], {}, {}
    phase_i, phase_t, phase = -1, 0.0, None
    prev_cpu, prev_t = {}, time.monotonic()

    def set_phase(p):
        vban.on = p in ("vban", "les deux")
        if p in ("test", "les deux"):
            loop.start()
        else:
            err = loop.stop()
            if err:
                aplay_err.append(err)

    try:
        while not stop.is_set() and time.monotonic() < end:
            now = time.monotonic()
            if phase is None or now - phase_t >= a.periode:
                phase_i = (phase_i + 1) % len(PHASES)
                phase, phase_t = PHASES[phase_i], now
                set_phase(phase)
            if stop.wait(5):
                break
            now = time.monotonic()
            lv = level()
            row = {"t": round(time.time(), 1), "phase": phase, "source": lv.get("source", ""),
                   "zone1": (lv.get("zones") or [{}])[0].get("source", ""), "fill_ms": lv.get("fill_ms"),
                   "x": {k: v - x0.get(k, 0) for k, v in xruns(lv).items()}, "temp": temp_c(), "mem": {}, "cpu": {}}
            sounding = sorted(x.get("name", "?") for x in lv.get("sources") or [] if x.get("state") == "sound")
            row["son"] = sounding
            heard.setdefault(phase, set()).update(sounding)
            zone_src.setdefault(phase, set()).add(row["zone1"])
            thr = throttled()
            if thr is not None:
                row["throttled"] = hex(thr)
                thr_any |= thr
            if row["temp"] is not None:
                temps.append(row["temp"])
            for u in UNITS:
                pid = main_pid(u)
                if pid != pids[u]:
                    if pids[u] and pid:
                        restarts[u] += 1
                    pids[u] = pid
                    prev_cpu.pop(u, None)
                rss, cpu = proc(pid)
                if rss is None:
                    continue
                row["mem"][u] = rss
                if u in prev_cpu:
                    row["cpu"][u] = round(100 * (cpu - prev_cpu[u]) / max(now - prev_t, 1e-3), 1)
                prev_cpu[u] = cpu
                if time.time() - t_start > 120:      # mémoire de départ : après deux minutes (tampons remplis)
                    first.setdefault(u, rss)
                    cpu0.setdefault(u, cpu)
                last[u] = rss
            prev_t = now
            log.write(json.dumps(row) + "\n")
    finally:
        vban.on, vban.quit = False, True
        err = loop.stop()
        if err:
            aplay_err.append(err)

    lv = level()
    x = {k: v - x0.get(k, 0) for k, v in xruns(lv).items()}
    growth = {u: last[u] - first[u] for u in first if u in last}
    bilan = {"bilan": True, "duree_h": round((time.time() - t_start) / 3600, 2), "periode_s": a.periode,
             "xruns": x, "relances": restarts, "memoire_ko": {u: [first.get(u), last.get(u)] for u in UNITS},
             "croissance_ko": growth, "temp_max": max(temps) if temps else None,
             "temp_moy": round(sum(temps) / len(temps), 1) if temps else None,
             "throttled_vu": hex(thr_any), "entendues": {p: sorted(v) for p, v in heard.items()},
             "zone1": {p: sorted(v) for p, v in zone_src.items()},
             "paquets_vban": vban.nu, "erreurs_aplay": aplay_err[-3:]}
    ok = (x["dac"] == 0 and x["extra"] == 0 and not any(restarts.values())
          and all(g < GROWTH_MAX_KB for g in growth.values())
          and all(want <= heard.get(p, set()) for p, want in EXPECT.items() if p in heard))
    bilan["manque"] = {p: sorted(want - heard.get(p, set())) for p, want in EXPECT.items()
                       if p in heard and not want <= heard[p]}
    bilan["ok"] = ok
    log.write(json.dumps(bilan) + "\n")
    log.close()
    print(json.dumps(bilan, indent=1, ensure_ascii=False))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
