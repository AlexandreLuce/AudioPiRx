"""Pastilles « Santé » et « Connexion » : incidents comptés ou non, services arrêtés, ping. À lancer : python3 tests/test_health.py"""
import os, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "web"))
import audiopirx_health as h                     # noqa: E402

fails = 0


def check(ok, what, got=""):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what + ("" if ok else f" : {got!r}"), flush=True)
    fails += not ok


def st(**k):
    """Relevé de la page : moteur en marche, AirPlay et Sendspin 1 activés."""
    src = {"airplay": "idle", "sendspin": "idle", **k.get("state", {})}
    cnt = k.get("cnt", {})
    d = {"engine": {"dac": {"xrun": k.get("xrun", 3)}, "blown": 0, "clips": k.get("clips", 0), "stall": 1,
                    "extra": k.get("extra", []),
                    "sources": [{"name": n, "state": s, "xrun": 0, "under": 1, "over": 0, **cnt.get(n, {})} for n, s in src.items()]},
         "vban": None, "sendspin": {"sendspin": {"connected": False, "resyncs": 0, "mismatch": 0}, "sendspin2": None},
         "services": {"audiopirx-engine": "active"},
         "sources": [{"id": "airplay", "label": "AirPlay", "enabled": True, "installed": True, "services": {"audiopirx-airplay": k.get("svc", "active")}},
                     {"id": "sendspin", "label": "Sendspin 1", "enabled": True, "installed": True, "services": {"audiopirx-sendspin": "active"}},
                     {"id": "dlna", "label": "DLNA", "enabled": False, "installed": True, "services": {"audiopirx-dlna": "inactive"}},
                     {"id": "vban", "label": "VBAN", "enabled": True, "installed": False, "services": {"audiopirx-vban": "inactive"}}]}
    return {**d, **k.get("top", {})}


def flow(r, fid):
    return next((f for f in r["flows"] if f["id"] == fid), None)


def run(H, a, b, s, step=1.0):
    """Relevés de a à b (s) avec le même état ; le dernier rapport."""
    t, r = a, None
    while t <= b:
        r = H.report(s, t)
        t += step
    return r


H = h.Health()
r = H.report(st(), 0)
check(r["state"] == "ok" and [f["id"] for f in r["flows"]] == ["engine", "airplay", "sendspin"],
      "rien ne joue, anciens incidents du moteur, aucun serveur Music Assistant : tout va bien", r)
r = H.report(st(xrun=5), 1)
check(r["state"] == "warn" and flow(r, "engine")["issues"] == ["2 × interruption de la sortie"], "interruption du DAC : alerte", r)
check(run(H, 2, 59, st(xrun=5))["state"] == "warn" and run(H, 60, 62, st(xrun=5))["state"] == "ok", "… oubliée au bout d'une minute")
check(H.report(st(xrun=0), 63)["state"] == "ok", "moteur relancé, compteurs à zéro : pas d'incident")
r = H.report(st(xrun=0, clips=4812), 64)
check(flow(r, "engine")["issues"] == ["sortie saturée"], "saturation : sans le nombre d'échantillons", r)

H = h.Health()
play, more = {"airplay": "sound"}, {"airplay": {"under": 2}}
run(H, 0, 3, st(state=play))
r = run(H, 4, 8, st(state=play, cnt=more))
check(r["state"] == "ok", "manque de son tout juste vu : pas encore une alerte", r)
r = run(H, 9, 20, st(cnt=more))
check(r["state"] == "ok", "… la source s'est arrêtée : fin de morceau, aucune alerte", r)
run(H, 21, 22, st(state=play, cnt=more))
r = run(H, 23, 31, st(state=play, cnt={"airplay": {"under": 3}}))
check(flow(r, "airplay")["issues"] == ["1 × manque de son"], "… le son continue : vraie coupure, alerte", r)

H = h.Health()
H.report(st(), 0)
r = H.report(st(xrun=900), 3600)
check(r["state"] == "ok", "page rouverte une heure plus tard : incidents d'avant non datés, non comptés", r)
r = H.report(st(svc="failed"), 3601)
check(r["state"] == "bad" and flow(r, "airplay")["issues"] == ["service en panne"], "service d'une source en panne : défaut", r)
H.report(st(svc="activating"), 3602)
check(flow(H.report(st(svc="activating"), 3603), "airplay")["state"] == "warn", "service qui démarre : alerte")
check(flow(run(H, 3604, 3620, st(svc="activating")), "airplay")["state"] == "bad", "… relancé sans fin : défaut")
card = [{"dev": "hw:CARD=DAC,DEV=0", "ok": 0, "xrun": 0, "drops": 0, "why": "débranchée"}]
r = H.report(st(extra=card), 3621)
check(r["state"] == "bad" and flow(r, "card:DAC")["issues"] == ["carte en plus arrêtée (débranchée)"], "carte en plus débranchée : défaut", r)
off = st(top={"engine": None})
check(flow(H.report(off, 3622), "engine")["state"] == "warn", "moteur en marche, relevé absent depuis peu : alerte")
r = run(H, 3623, 3640, off)
check(flow(r, "engine")["issues"] == ["carte son qui ne s'ouvre pas"] and r["state"] == "bad", "… depuis plus de 15 s : défaut", r)
r = H.report(st(top={"engine": None, "services": {"audiopirx-engine": "inactive"}}), 3641)
check(flow(r, "engine")["issues"] == ["moteur audio arrêté"], "moteur arrêté : défaut", r)
mute = st(top={"sendspin": {"sendspin": None}})
H.report(mute, 3642)
check("état non publié" in flow(run(H, 3643, 3660, mute), "sendspin")["issues"][0], "lecteur Sendspin muet : alerte")

out = "3 packets transmitted, 2 received, 33.3333% packet loss, time 603ms\nrtt min/avg/max/mdev = 0.412/0.523/0.633/0.090 ms\n"
check(h.NetProbe.parse_ping(out) == [0.523, 0.523, None], "ping : moyenne et perte lues", h.NetProbe.parse_ping(out))
check(h.NetProbe.parse_ping("3 packets transmitted, 0 received, 100% packet loss, time 2031ms\n") == [None] * 3, "ping : tout perdu")
check(h.NetProbe.parse_ping("") == [], "ping absent : aucune mesure")
with tempfile.NamedTemporaryFile("w", suffix=".route", delete=False) as f:
    f.write("Iface\tDestination\tGateway\tFlags\tRefCnt\tUse\tMetric\neth0\t0001A8C0\t00000000\t0001\t0\t0\t100\neth0\t00000000\t0101A8C0\t0003\t0\t0\t100\n")
check(h.NetProbe.route(f.name) == ("192.168.1.1", "eth0"), "route par défaut lue", h.NetProbe.route(f.name))
os.unlink(f.name)
N, eth = h.NetProbe(), {"link": "ethernet", "interface": "eth0", "gateway": "192.168.1.1"}
check(N.judge(eth)["state"] == "ok" and N.judge(eth)["ping"]["count"] == 0, "pas encore de mesure : rien d'affirmé")
N.add("192.168.1.1", [None] * 3)
check(N.judge(eth)["state"] == "ok" and N.judge(eth)["ping"]["no_answer"], "box qui n'a jamais répondu au ping : pas une panne")
N.add("192.168.1.1", [1.0] * 27)
check(N.judge(eth)["state"] == "warn" and N.judge(eth)["ping"]["loss_pct"] == 10, "10 % perdus : alerte", N.judge(eth))
N.add("192.168.1.1", [None] * 10)
check(N.judge(eth)["state"] == "bad", "plus de 30 % perdus : défaut", N.judge(eth))
N.add("10.0.0.1", [2.0] * 3)
check(N.judge({**eth, "gateway": "10.0.0.1"})["ping"]["count"] == 3, "autre box : mesure reprise de zéro")
wl = {"link": "wifi", "interface": "wlan0", "gateway": "10.0.0.1"}
check([N.judge({**wl, "signal": s})["state"] for s in (51, 39)] == ["ok", "warn"], "signal Wi-Fi faible : alerte")
check(N.judge({"link": "none", "gateway": None})["state"] == "bad" and N.judge({"link": "ap", "gateway": None})["state"] == "warn",
      "hors réseau : défaut ; point d'accès de secours : alerte")

print("Santé et connexion : " + ("tout est bon" if not fails else f"{fails} échec(s)"))
sys.exit(bool(fails))
