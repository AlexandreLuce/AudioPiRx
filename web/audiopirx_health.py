"""Pastilles « Santé » et « Connexion » de l'en-tête de la page (reprises d'AudioPiTx).

Santé : incidents de la dernière minute, d'après les hausses des compteurs du moteur et des lecteurs, et services arrêtés.
Connexion : liaison du Pi (Ethernet, Wi-Fi et son signal, point d'accès) et ping vers la box.
Une source qui se tait n'est pas un défaut, et « la source s'arrête » ressemble pour le moteur à un manque de son : un
manque n'est donc retenu que si le son continue CONFIRM_S plus tard.
"""
import os, re, socket, subprocess, threading, time
from collections import deque

import audiopirx_wifi as wifi

WINDOW_S = 60                               # les incidents comptent pendant une minute
CONFIRM_S = 7                               # le moteur dit « sound » encore 5 s après le dernier son (HOLD_MS)
SILENT_S = 15                               # service en marche qui ne publie plus son état
TXT = {"xrun": "interruption de la sortie", "blown": "calcul instable, traitements remis à zéro", "clips": "sortie saturée",
       "drops": "saut de son", "read": "son lu trop tard", "under": "manque de son", "over": "réserve ramenée d'un coup",
       "lost": "paquet perdu", "full": "paquet refusé, réserve pleine", "bad": "paquet illisible", "resyncs": "recalage",
       "mismatch": "bloc d'un format refusé"}
NO_COUNT = {"clips"}                        # nombre d'échantillons : sans intérêt à l'écran


def card_name(dev):
    m = re.search(r"CARD=([^,]+)", dev or "")
    return m.group(1) if m else dev or "?"


class Health:
    """État de chaque élément en marche : ok, warn (incident dans la dernière minute) ou bad (arrêt)."""
    def __init__(self):
        self.lock = threading.Lock()
        self.seen = None                    # instant du dernier relevé
        self.last = {}                      # (élément, compteur) -> valeur
        self.events = deque()               # (instant, élément, compteur, hausse)
        self.pending = []                   # manques à confirmer, même forme
        self.mute = {}                      # élément -> muet depuis

    @staticmethod
    def counters(st):
        """(élément, compteur) -> valeur cumulée, et les sources qui jouent."""
        c, e, playing = {}, st.get("engine") or {}, set()
        dac = e.get("dac") or {}
        if e:
            c.update({("engine", "xrun"): dac.get("xrun"), ("engine", "blown"): e.get("blown"), ("engine", "clips"): e.get("clips")})
        for x in e.get("extra") or []:
            fid = "card:" + card_name(x.get("dev"))
            c.update({(fid, "xrun"): x.get("xrun"), (fid, "drops"): x.get("drops")})
        for s in e.get("sources") or []:
            if s.get("state") == "sound":
                playing.add(s["name"])
            c.update({(s["name"], "read"): s.get("xrun"), (s["name"], "under"): s.get("under"), (s["name"], "over"): s.get("over")})
        v = st.get("vban") or {}
        c.update({("vban", "lost"): v.get("lost"), ("vban", "full"): v.get("over"), ("vban", "bad"): v.get("bad")})
        for sid, s in (st.get("sendspin") or {}).items():
            c.update({(sid, k): (s or {}).get(k) for k in ("resyncs", "mismatch")})
        return {k: n for k, n in c.items() if isinstance(n, (int, float))}, playing

    def silent(self, fid, mute, now):
        """Muet depuis plus de SILENT_S ? (démarrage : quelques secondes)"""
        if not mute:
            self.mute.pop(fid, None)
            return False
        return now - self.mute.setdefault(fid, now) > SILENT_S

    def _collect(self, st, now):
        cur, playing = self.counters(st)
        if self.seen is None or now - self.seen > SILENT_S:   # page fermée entre-temps : quand était-ce ? pas connu
            self.last, self.pending = {}, []
            self.events.clear()
            self.mute.clear()
        self.seen = now
        for key, n in cur.items():
            d = n - self.last.get(key, n)                     # négatif : service relancé, compteurs remis à zéro
            if d > 0:
                fid, k = key
                if k == "under":
                    self.pending.append((now, fid, k, d))
                elif k not in ("read", "over") or fid in playing:
                    self.events.append((now, fid, k, d))
        self.last.update(cur)
        wait = []
        for p in self.pending:
            if p[1] not in playing:                           # la source s'est arrêtée : fin normale
                continue
            if now - p[0] >= CONFIRM_S:
                self.events.append((now, *p[1:]))
            else:
                wait.append(p)
        self.pending = wait
        while self.events and now - self.events[0][0] >= WINDOW_S:
            self.events.popleft()

    def _issues(self, fid):
        n = {}
        for _, f, k, d in self.events:
            if f == fid:
                n[k] = n.get(k, 0) + d
        return [TXT[k] if k in NO_COUNT else f"{d:.0f} × {TXT[k]}" for k, d in n.items()]

    def report(self, st, now=None):
        now = time.monotonic() if now is None else now
        with self.lock:
            self._collect(st, now)
            flows, e = [], st.get("engine")

            def add(fid, name, bad=None, more=()):
                iss = self._issues(fid) + [m for m in more if m]
                flows.append({"id": fid, "name": name, "state": "bad" if bad else "warn" if iss else "ok",
                              "issues": [bad] if bad else iss})

            svc = (st.get("services") or {}).get("audiopirx-engine")
            late = self.silent("engine", not e, now)
            if e:
                add("engine", "Moteur audio")
            elif svc in ("active", "activating") and not late:
                add("engine", "Moteur audio", more=["démarrage"])
            else:
                add("engine", "Moteur audio", "moteur audio arrêté" if svc not in ("active", "activating") else "carte son qui ne s'ouvre pas")
            for x in (e or {}).get("extra") or []:
                n = card_name(x.get("dev"))
                add("card:" + n, "Carte " + n, None if x.get("ok") else "carte en plus arrêtée" + (f" ({x['why']})" if x.get("why") else ""))
            known = set()
            for s in st.get("sources") or []:
                known.add(s["id"])
                if not (s["enabled"] and s["installed"]):
                    continue
                states = list(s["services"].values())
                starting = "activating" in states and not self.silent("start:" + s["id"], True, now)
                if "activating" not in states:
                    self.silent("start:" + s["id"], False, now)
                if all(v == "active" for v in states) or starting:
                    own = (st.get("sendspin") or {}).get(s["id"], 0) if s["id"].startswith("sendspin") else 0
                    gone = self.silent(s["id"], own is None and not starting, now)
                    add(s["id"], s["label"], more=["démarrage" if starting else "", f"état non publié depuis plus de {SILENT_S} s" if gone else ""])
                else:
                    add(s["id"], s["label"], "service en panne")
            for s in (e or {}).get("sources") or []:          # sources des plugins : montrées quand elles jouent
                if s["name"] not in known and s["name"] != "test" and s.get("state") == "sound":
                    add(s["name"], s["name"].capitalize())
        worst = next((w for w in ("bad", "warn") if any(f["state"] == w for f in flows)), "ok")
        return {"state": worst, "window_s": WINDOW_S, "flows": flows}


class NetProbe:
    """Liaison du Pi et ping vers la box (passerelle par défaut), toutes les 10 s tant qu'une page est ouverte : perte et
    temps d'aller-retour des 30 derniers essais."""
    EVERY_S, IDLE_S = 10, 30

    def __init__(self):
        self.lock = threading.Lock()
        self.pings = deque(maxlen=30)       # ms ; None = perdu
        self.gateway = None
        self.answers = False                # cette box a déjà répondu : certaines ne répondent jamais au ping
        self.asked = 0.0
        self.started = False
        self.cache = (-10.0, {})

    @staticmethod
    def route(path="/proc/net/route"):
        """(passerelle, interface) de la route par défaut."""
        try:
            with open(path) as f:
                for line in f.readlines()[1:]:
                    p = line.split()
                    if len(p) > 3 and p[1] == "00000000" and int(p[3], 16) & 2:
                        return socket.inet_ntoa(int(p[2], 16).to_bytes(4, "little")), p[0]
        except (OSError, ValueError):
            pass
        return None, None

    @staticmethod
    def parse_ping(out):
        """Essais d'une sortie de « ping -q » : ms, None pour chaque perdu."""
        m = re.search(r"(\d+) packets transmitted, (\d+) received", out)
        avg = re.search(r"= [\d.]+/([\d.]+)/", out)
        if not m:
            return []
        sent, got = int(m.group(1)), int(m.group(2))
        return ([float(avg.group(1))] * got if avg else []) + [None] * (sent - got)

    def add(self, gw, res):
        with self.lock:
            if gw != self.gateway:          # autre réseau : autre mesure
                self.pings.clear()
                self.gateway, self.answers = gw, False
            self.pings.extend(res)
            self.answers |= any(v is not None for v in res)

    def loop(self):
        while True:
            if time.monotonic() - self.asked > self.IDLE_S:   # plus de page ouverte : rien à mesurer
                with self.lock:
                    self.pings.clear()
                time.sleep(1)
                continue
            gw, res = self.route()[0], []
            if gw:
                try:
                    res = self.parse_ping(subprocess.run(["ping", "-n", "-q", "-c", "3", "-i", "0.3", "-W", "1", gw], text=True,
                                                         capture_output=True, timeout=6, env={**os.environ, "LC_ALL": "C"}).stdout)
                except (OSError, subprocess.SubprocessError):
                    pass
            self.add(gw, res)
            time.sleep(self.EVERY_S)

    @staticmethod
    def link():
        """Liaison en cours ; signal du Wi-Fi compris."""
        gw, dev = NetProbe.route()
        out = {"interface": dev, "gateway": gw}
        if not dev:
            out["link"] = "ap" if wifi.read_state().get("mode") == "ap" else "none"
        elif dev.startswith(("eth", "en")):
            out["link"] = "ethernet"
        else:
            out["link"] = "wifi"
            try:
                with open("/proc/net/wireless") as f:
                    for line in f.readlines()[2:]:
                        p = line.split()
                        if p and p[0].rstrip(":") == dev:
                            out["signal"] = min(100, round(float(p[2]) / 70 * 100))   # qualité, sur 70 (pilote brcmfmac)
                            out["level_dbm"] = round(float(p[3]))
            except (OSError, ValueError, IndexError):
                pass
        return out

    def info(self):
        now = time.monotonic()
        with self.lock:
            self.asked = now
            start, self.started = not self.started, True
            at, link = self.cache
        if start:
            threading.Thread(target=self.loop, daemon=True).start()
        if now - at > 2:                    # la page relit l'état deux fois par seconde
            link = self.link()
            self.cache = (now, link)
        return self.judge(link)

    def judge(self, link):
        out = dict(link)
        with self.lock:
            pings = list(self.pings) if self.gateway == link.get("gateway") else []
            mute = bool(pings) and not self.answers
        ok = [v for v in pings if v is not None]
        loss = round(100 * (len(pings) - len(ok)) / len(pings)) if pings and not mute else None
        avg = round(sum(ok) / len(ok), 1) if ok else None
        out["ping"] = {"count": len(pings), "no_answer": mute, "loss_pct": loss, "avg_ms": avg, "max_ms": round(max(ok), 1) if ok else None}
        sig = out.get("signal")
        out["state"] = ("bad" if out["link"] == "none" or (loss or 0) >= 30
                        else "warn" if out["link"] == "ap" or loss or (avg or 0) > 30 or (sig is not None and sig < 40) else "ok")
        return out


HEALTH, NET = Health(), NetProbe()
