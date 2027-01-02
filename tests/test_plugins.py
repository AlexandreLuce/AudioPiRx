"""Plugins de traitement et surface MIDI, sans Pi ni service : la page web est remplacée par ses propres règles de
bornage (audiopirx_web.eq_clean) en mémoire.

Vérifie : manifestes (catégorie, illustration, exécutable) ; préréglages d'usine et réglages par défaut dans les bornes
de la page, rappelés et reconnus, enregistrés, relus après un redémarrage ; fichier abîmé ; préréglages du filtre d'une
version 1.x repris ; réglages par défaut identiques dans la console (page) et dans le plugin ; surface MIDI : filtre 2,
kills, délai, sirène tenue, renouvelée puis relâchée dans l'ordre, sons 8 bits, mixage, messages du contrôleur ;
égaliseur automatique (si numpy est là).

    python3 tests/test_plugins.py
"""
import glob, importlib.util, json, os, re, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = tempfile.mkdtemp(prefix="audiopirx-plugins-")
os.environ.update(AUDIOPIRX_PLUGIN_DIR=TMP, STATE_DIRECTORY=TMP, RUNTIME_DIRECTORY=TMP, AUDIOPIRX_SHM=TMP,
                  AUDIOPIRX_WEB_RUN=os.path.join(TMP, "run"), AUDIOPIRX_EQ_SAVED=os.path.join(TMP, "eq"),
                  AUDIOPIRX_DSP_SAVED=os.path.join(TMP, "dsp"), AUDIOPIRX_CONF=os.path.join(TMP, "conf"))
sys.path[:0] = [os.path.join(ROOT, "web"), os.path.join(ROOT, "plugins", "sdk"), os.path.join(ROOT, "engine"),
                os.path.join(ROOT, "plugins", "midi")]
import audiopirx_plugin as ap  # noqa: E402
import audiopirx_bus as bus  # noqa: E402
import audiopirx_plugins as plugins  # noqa: E402
import audiopirx_web as w  # noqa: E402
import audiopirx_page as web_page  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what, flush=True)
    fails += not ok


def status_choices():
    spec = plugins._settings([{"key": "ZONE", "label": "Zone", "type": "text", "choices": True, "default": "1"}])
    old = plugins.read_from_plugin
    plugins.read_from_plugin = lambda _path: json.dumps(
        {"t": time.time(), "choices": {"ZONE": [["1", "Zone 1"], ["2", "Zone 2"], ["bad\n", "invalide"]]}}
    ).encode()
    try:
        st = plugins.read_status("discord")
    finally:
        plugins.read_from_plugin = old
    check(spec[0].get("choices") is True, "manifest : réglage texte à choix dynamiques accepté")
    check(st and st["choices"] == {"ZONE": [["1", "Zone 1"], ["2", "Zone 2"]]},
          "état : choix dynamiques transmis après validation")


def audio_zone():
    paths, original = [], bus.Reader

    class Reader:
        def __init__(self, path, prefill=0.0):
            paths.append(path)

        def close(self):
            pass

    bus.Reader = Reader
    try:
        first, second = ap.Audio(bits=32), ap.Audio(bits=32, zone=2)
        check(paths == [ap.BUS, ap.BUS + "-zone2"], "Audio(zone) lit le bus de la zone demandée")
        first.close()
        second.close()
        try:
            ap.Audio(zone=5)
        except ValueError:
            bad = True
        else:
            bad = False
        check(bad, "Audio(zone) refuse une zone hors limites")
    finally:
        bus.Reader = original


status_choices()
audio_zone()

EQ = w.eq_clean({})
CALLS = []                                               # (instant, chemin, corps) des demandes à la page
CHIP_HELD = [False]                                      # son 8 bits maintenu


def api(method, path, body=None, timeout=5):
    if method == "POST":
        CALLS.append((time.monotonic(), path, body))
    if path == "/api/eq":
        if body:
            bad = [k for k in body if k not in w.EQ or k in w.EQ_SERVER]
            if bad:
                raise ap.ApiError(f"réglages inconnus : {bad}")
            EQ.update(w.eq_clean({**EQ, **body}))
        return dict(EQ)
    if path == "/api/siren" and "chip" in (body or {}):
        CHIP_HELD[0] = not CHIP_HELD[0] if body.get("mode") == "toggle" else CHIP_HELD[0] and body.get("mode") != "stop"
        EQ["chp_sel"] = body["chip"] or EQ["chp_sel"]
        return {k: v for k, v in EQ.items() if k.startswith("chp_")}
    if path == "/api/siren":
        on = bool((body or {}).get("gate") or (body or {}).get("toggle"))
        return {"gate": on, "mode": (body or {}).get("mode") if on else None, "left": 2.0, "chip": CHIP_HELD[0]}
    raise ap.ApiError(f"pas d'essai pour {path}")


ap.api = api


def load(pid):
    spec = importlib.util.spec_from_file_location(f"plugin_{pid}", os.path.join(ROOT, "plugins", pid, "main.py"))
    m = importlib.util.module_from_spec(spec)
    for f in ("presets.json", "mapping.json"):
        if os.path.exists(os.path.join(TMP, f)):
            os.remove(os.path.join(TMP, f))
    spec.loader.exec_module(m)
    return m


# ------------------------------------------------------------------ manifestes
ids = sorted(os.path.basename(os.path.dirname(p)) for p in glob.glob(os.path.join(ROOT, "plugins", "*", "plugin.json")))
bad, noimg = [], []
for pid in ids:
    with open(os.path.join(ROOT, "plugins", pid, "plugin.json"), encoding="utf-8") as f:
        raw = json.load(f)
    if raw["id"] != pid or raw.get("category") not in plugins.CATEGORIES or raw.get("category") == plugins.OTHER:
        bad.append(pid)
    img = os.path.join(ROOT, "plugins", pid, "image.svg")
    svg = open(img, encoding="utf-8").read() if os.path.isfile(img) else ""
    if not svg.startswith("<svg") or len(svg) > plugins.MAX_IMAGE or re.search(r"<script|\son\w+=|https?://(?!www\.w3\.org)", svg):
        noimg.append(pid)
check(not bad and not noimg, f"{len(ids)} plugins : catégorie connue, illustration sans script ni lien"
      + (f" (à revoir : {bad + noimg})" if bad or noimg else ""))

# ------------------------------------------------------------------ préréglages et réglages par défaut
page = web_page.build()
RST = {}
for pid, body in re.findall(r"^  (filter|delay|siren|echo|mixer): \(\) => \(\{ (.*?) \}\),$", page, re.M):
    RST[pid] = {k: float(v) for k, v in re.findall(r"(\w+): (-?[\d.]+)", body)}
for pid, dsp in (("filter", "filter"), ("delay", "delay"), ("siren", "siren"), ("echo", "echo"), ("mixer", "mixer"),
                 ("eq10", "geq10"), ("peq", "peq")):
    m = load(pid)
    P, keys = m.PRESETS, set(w.DSP_KEYS[dsp][1])
    out = [n for n, v in P.factory if any(abs(float(w.eq_clean({**EQ, k: x})[k]) - float(x)) > 1e-6 for k, x in v.items())]
    back = []
    for n in range(1, len(P.factory) + 1):               # rappel : la page l'applique, le plugin le reconnaît
        P.command(f"preset{n}")
        back.append(P.current(ap.eq()))
    first = next(k for k in P.keys if k.endswith(("_freq", "_time", "_pitch")) or k in ("geq_1", "mix_a_level"))
    api("POST", "/api/eq", {first: EQ[first] * 1.31 + 1})
    changed = P.current(ap.eq())
    P.command("save2")
    again = ap.Presets(P.keys, P.factory, P.default, P.describe, P.ints, P.same, P.migrate)   # plugin redémarré
    check(not out and set(P.keys) <= keys and back == list(range(1, len(back) + 1)) and changed == 0 and again.current(ap.eq()) == 2
          and all(isinstance(x, (str, int, float, bool)) for x in P.data(ap.eq()).values()),
          f"{pid} : {len(back)} préréglages d'usine dans les bornes, rappelés, reconnus ; enregistré, relu"
          + (f" (hors bornes : {out}, reconnus : {back}, modifié : {changed}, relu : {again.current(ap.eq())})"
             if out or changed or again.current(ap.eq()) != 2 else ""))
    with open(P.file, "w", encoding="utf-8") as f:
        f.write('[{"name": 3}, 12, {"values": {"x": "y"}}]')
    check([p["name"] for p in P.load()] == [n for n, _ in P.factory], f"{pid} : fichier de préréglages abîmé, ceux d'usine")
    if pid in RST:
        d = {k: float(v) for k, v in m.DEFAULT.items() if not k.endswith("_bypass")}
        web = {k: float(v) for k, v in w.eq_clean({}).items() if k in d}
        check(RST[pid] == d == web, f"{pid} : mêmes réglages par défaut dans le plugin, la console et la page web"
              + ("" if RST[pid] == d == web else f" (console {RST[pid]}, plugin {d}, web {web})"))

# sons 8 bits de la sirène : publiés sous la forme que la page relit, enregistrés, relus, remis d'usine
m = load("siren")
SN = m.SOUNDS
out = [n for n, v in SN.factory if any(abs(float(w.eq_clean({k: x})[k]) - float(x)) > 1e-6 for k, x in v.items())]
run0, w.plugins.running = w.plugins.running, lambda pid: {"status": {"data": SN.data(ap.eq())}}
got = [{k: float(v) for k, v in w.chip_sound(n).items()} for n in range(1, len(SN.factory) + 1)]
check(not out and len(got) == 8 and got == [{k: float(v[k]) for k in w.CHIP_KEYS} for _, v in SN.factory],
      "sirène : 8 sons 8 bits d'usine dans les bornes, relus par la page tels que le plugin les publie" + (f" (hors bornes : {out})" if out else ""))
api("POST", "/api/eq", {"chp_sel": 3, "chp_pitch": 1234, "chp_len": 321})
SN.store(None)
again = m.Sounds()                                       # plugin redémarré
w.plugins.running = lambda pid: {"status": {"data": again.data(ap.eq())}}
one = w.chip_sound(3)
SN.restore(None)
check(float(one["chp_pitch"]) == 1234 and float(one["chp_len"]) == 321 and m.Sounds().list[2]["name"] == SN.factory[2][0],
      "sirène : son 8 bits enregistré, relu, puis sons d'usine remis")
CALLS.clear()
for f in (m.play, m.hold, m.stop):
    f(None)
check([c[2] for c in CALLS if "chip" in c[2]] == [{"chip": 0}, {"chip": 0, "mode": "toggle"}, {"chip": 0, "mode": "stop"}],
      "sirène : boutons des sons 8 bits (jouer, maintenir, arrêter)")
w.plugins.running = run0

m = load("filter")
old = {"flt_type": 1, "flt_slope": 1, "flt_freq": 220.0, "flt_res": 40.0, "flt_gain": -1.0}      # version 1.x
with open(m.PRESETS.file, "w", encoding="utf-8") as f:
    json.dump([{"name": "Ancien", "values": old}], f)
v = m.PRESETS.load()[0]
check(v["name"] == "Ancien" and v["values"]["flt_freq"] == 220 and v["values"]["flt_bypass"] == 0 and v["values"]["flt2_bypass"] == 1,
      "filtre : préréglage d'une version 1.x repris (filtre 1 en service, filtre 2 en bypass)")

# mixage : routage choisi dans les réglages du plugin, appliqué au moteur ; état publié ; boutons
SETS = {"B_SENDS": "pre", "SIREN_SENDS": "pre", "FILTER": "zone", "DLY_REV": "1"}
os.environ.update(SETS)
m = load("mixer")
for k in SETS:
    del os.environ[k]
EQ.update(w.eq_clean({}), mix_on=1)
said = []
status0, ap.status = ap.status, lambda text, ok=True, data=None, **kv: said.append((text, ok, data, kv))
m.show(ap.eq())
got = {k: EQ[k] for k in m.ROUTING if EQ[k]}
check(got == {"mix_b_pre": 1, "mix_sir_pre": 1, "mix_flt_pos": 1, "mix_dly_rev": 1}, f"mixage : routage des réglages du plugin appliqué ({got})")
m.bypass(None)
api("POST", "/api/eq", {"mix_a_dly": 60, "mix_c_mute": 1, "mix_echo_ret": -6, "mix_rev_mute": 1})
m.show(ap.eq())
text, ok, data, kv = said[-1]
check(text == "En service" and ok and data["bypass"] is False and (kv["Source A"], kv["Source B"], kv["Source C"]) == ("0 dB, délai 60 %", "0 dB", "coupée")
      and kv["Instruments"] == "0 dB, écho 50 %, réverb 30 %" and kv["Retours"] == "écho −6 dB, réverb coupé", f"mixage : état publié voie par voie ({kv})")
m.reset(None)
check(EQ["mix_bypass"] == 1 and all(EQ[k] == v for k, v in m.DEFAULT.items()), "mixage : réglages par défaut, en bypass")
CALLS.clear()
m.show({k: v for k, v in EQ.items() if not k.startswith("mix_")})
check(said[-1][1] is False and "redémarrer" in said[-1][0] and not CALLS, "mixage : moteur d'avant signalé, rien d'envoyé")
ap.status = status0
EQ.update(w.eq_clean({}))

# ------------------------------------------------------------------ surface MIDI
M = load("midi")
M.load_map()
miss = [f for f, d in M.FUNCS.items() if d.get("key") and not M.is_zone(d["key"]) and not f.startswith(("syn_", "tb_", "tr_", "smp_")) and d["key"] not in w.EQ]
lim = [f for f, d in M.FUNCS.items() if d.get("key") in w.EQ and d["kind"] == "knob"
       and (d["lo"], d["hi"]) != tuple(float(x) for x in w.EQ[d["key"]][1:3])]
check(not miss and not lim and all(f in M.SHORT for f in M.FUNCS), f"MIDI : {len(M.FUNCS)} fonctions, réglages connus de la page, mêmes bornes"
      + (f" (inconnus : {miss} ; bornes : {lim})" if miss or lim else ""))
Y = load("synth")                                      # réglages du synthé : ceux de son plugin, pas de la page
syn = {f[4:]: (d["lo"], d["hi"]) for f, d in M.FUNCS.items() if f.startswith("syn_") and d["kind"] == "knob"}
check(syn and all(v == Y.PARAMS.get(k, ())[:2] for k, v in syn.items()), f"MIDI : {len(syn)} boutons pour le synthé, mêmes bornes que son plugin")
Y = load("bass33")
syn = {f[3:]: (d["lo"], d["hi"]) for f, d in M.FUNCS.items() if f.startswith("tb_") and d["kind"] == "knob"}
check(syn and all(v == Y.PARAMS.get(k, ())[:2] for k, v in syn.items()), f"MIDI : {len(syn)} boutons pour la basse acid, mêmes bornes que son plugin")
Y = load("beat88")
syn = {f[3:]: (d["lo"], d["hi"]) for f, d in M.FUNCS.items() if f.startswith("tr_") and d["kind"] == "knob"}
check(syn and all(v == Y.PARAMS.get(k, ())[:2] for k, v in syn.items()), f"MIDI : {len(syn)} boutons pour la boîte à rythmes, mêmes bornes que son plugin")
sys.path.insert(0, os.path.join(ROOT, "plugins", "sampler"))               # son module kit
Y = load("sampler")
syn = {f[4:]: (d["lo"], d["hi"]) for f, d in M.FUNCS.items() if f.startswith("smp_") and d["kind"] == "knob"}
check(syn and all(v == tuple({**Y.PARAMS, **Y.CTRL}.get(k, ())[:2]) for k, v in syn.items()), f"MIDI : {len(syn)} boutons pour le sampler, mêmes bornes que son plugin")
slow = [M.to_value(M.FUNCS["sir_rate"], x / 100) for x in range(101)]
check(slow[0] == 0.05 and slow[-1] == 40 and slow == sorted(slow) and len(set(slow)) > 85,
      f"MIDI : vitesse de la sirène progressive de 0,05 à 40 Hz ({len(set(slow))} valeurs sur 101 positions)")
for t in (M.eq_flusher, M.siren_keeper):
    threading.Thread(target=t, daemon=True).start()
time.sleep(0.1)
EQ.update(w.eq_clean({}))
CALLS.clear()
t0 = time.monotonic()
M.press("flt2_kill")
M.press("lim_on")
time.sleep(0.3)
sent = [c for c in CALLS if c[1] == "/api/eq"]
zsent = [c[2] for c in CALLS if c[1] == "/api/zones"]
check(EQ["flt2_kill"] == 1 and sent and sent[0][0] - t0 < 0.1 and "lim_on" not in sent[0][2],
      f"MIDI : kill du filtre 2, envoyé en {(sent[0][0] - t0) * 1000 if sent else -1:.0f} ms")
check(zsent == [{"zone1_lim": 1}] and M.FUNCS["z2_lim"]["key"] == "zone2_lim" and "zone4_lim" in w.ZONE_KEYS,
      f"MIDI : limiteur zone par zone (touche « lim_on » d'avant : zone 1), envoyé aux zones {zsent}")
for _ in range(3):
    M.press("dly_tap")
    time.sleep(0.25)
time.sleep(0.2)
check(abs(EQ["dly_time"] - 250) < 30 and EQ["echo_time"] == 350, f"MIDI : tap tempo du délai ({EQ['dly_time']:g} ms), écho inchangé")
CALLS.clear()
pad = {"type": "note", "ch": 9, "num": 40, "fn": "sir_play"}
M.button(pad, "sir_play", True)
time.sleep(2.2)
M.button(pad, "sir_play", False)
time.sleep(0.15)
g = [c[2].get("gate") for c in CALLS if c[1] == "/api/siren"]
time.sleep(1.2)
g2 = [c[2].get("gate") for c in CALLS if c[1] == "/api/siren"]
check(g[0] == 1 and g.count(1) >= 2 and g[-1] == 0 and g2 == g, f"MIDI : sirène tenue ({g.count(1)} demandes), relâchée, plus rien ensuite")
CALLS.clear()
pc = {"type": "pc", "ch": 0, "num": 3, "fn": "sir_play"}                      # aucun relâchement n'arrivera
M.button(pc, "sir_play", True)
time.sleep(0.2)
sounding = M.SIREN["held"]
time.sleep(M.TAP_S + 0.4)
g = [c[2].get("gate") for c in CALLS]
check(sounding and g[0] == 1 and g[-1] == 0 and g.count(0) == 1 and not M.SIREN["held"],
      f"MIDI : sirène sur un changement de programme : coup bref, relâchée seule ({g})")
CALLS.clear()
M.button(pc, "sir_play", True)
M.button(pad, "sir_play", True)                          # puis un pad tenu
time.sleep(M.TAP_S + 0.3)
check(M.SIREN["held"] and 0 not in [c[2].get("gate") for c in CALLS], "MIDI : sirène au pad tenue, même après un coup bref")
M.button(pad, "sir_play", False)
asked, press = [], M.press
M.press = asked.append
M.button({"fn": "bypass", "type": "pc", "ch": 0, "num": 4, "btn": "follow"}, "bypass", True)
M.press = press
check(asked == ["bypass"], "MIDI : changement de programme réglé sur « Suit la commande » : bascule, sinon jamais éteint")
got = (M.fmt_value("sir_rate", 0.35), M.fmt_value("sir_rate", 12.5), M.short_value("sir_rate", {"sir_rate": 0.35}), M.fmt_value("sir_pitch", 600))
check(got == ("0,35 Hz", "12,5 Hz", "0.35", "600 Hz"), f"MIDI : vitesse de la sirène, décimales affichées {got}")

# sons 8 bits
time.sleep(0.2)
CALLS.clear()
M.PLUG["siren"] = {"s3": "Laser|wave=0,pitch=2400"}
for typ, down in (("note", True), ("note", False), ("pc", True)):
    M.button({"fn": "chip_3", "type": typ, "ch": 0, "num": 9}, "chip_3", down)
M.button({"fn": "chip_hold", "type": "note", "ch": 0, "num": 10}, "chip_hold", True)
time.sleep(0.3)
got = [c[1:] for c in CALLS]
check(got == [("/api/siren", {"chip": 3, "mode": "pad"})] * 2 + [("/api/siren", {"chip": 0, "mode": "toggle"})],
      f"MIDI : sons 8 bits, une demande par appui, dans l'ordre, rien au relâchement ({got})")
check(M.S["last"][1] == "Son 8 bits 3 (Laser) maintenu" and M.fn_state("chip_hold", {"chp_sel": 3}) and M.fn_state("chip_3", {"chp_sel": 3})
      and M.fn_state("chip_4", {"chp_sel": 3}) is None and not M.fn_state("chip_hold", {"chp_gate": 0}),
      f"MIDI : sons 8 bits, nom du son, maintien, voyants ({M.S['last'][1]})")

# mixage
F = M.FUNCS["mix_a_level"]
check(abs(M.to_pos(F, 0) - (40 / 46) ** 1.6) < 1e-9 and M.to_value(F, 0) == -40 and M.to_value(F, 1) == 6
      and M.fmt_value("mix_a_level", -40) == "fermé" and M.fmt_value("mix_a_level", -6.5) == "−6,5 dB"
      and all(abs(M.to_value(F, M.to_pos(F, v / 2)) - v / 2) < 1e-9 for v in range(-80, 13)),
      "MIDI : faders du mixage, même course que ceux de la console, fermés tout en bas")
for act, want in ((lambda: M.knob("mix_b_level", ("cc", 0, 20), 1.0), {"mix_b_level": 6.0}),
                  (lambda: M.knob("mix_sir_echo", ("cc", 0, 21), 0.25), {"mix_sir_echo": 25.0}),
                  (lambda: M.press("mix_c_mute"), {"mix_c_mute": 1}), (lambda: M.press("mix_c_mute"), {"mix_c_mute": 0})):
    CALLS.clear()
    act()
    time.sleep(0.3)
    got = [c[1:] for c in CALLS]
    check(got == [("/api/eq", want)] and all(EQ[k] == v for k, v in want.items()), f"MIDI : mixage, envoyé {got}")
EQ["mix_a_level"] = M.EQC["eq"]["mix_a_level"] = -40.0
for _ in range(130):
    M.knob_rel("mix_a_level", 1)
time.sleep(0.3)
check(EQ["mix_a_level"] == 6, f"MIDI : fader du mixage à l'encodeur relatif, du bas en haut sans rester bloqué ({EQ['mix_a_level']:g} dB)")
bad = [i for i, f in M.FUNCS.items() if f["kind"] == "knob" and not i.startswith("sel_") and i not in M.ABBR]
check(not bad and all(len(v) <= 6 and v.isascii() for v in M.ABBR.values()), f"MIDI : noms de 6 caractères pour l'écran Mackie {bad or ''}")

# messages du contrôleur : deux commandes bougées ensemble ne font pas un CC de 14 bits
cc = lambda ch, n, v: (0xB0, ch, n, v)                   # noqa: E731
M.CTL, M.MIDX = {("cc", 0, 0): {"ch": 0}, ("cc", 0, 32): {"ch": 0}, ("cc", -1, 49): {"ch": -1}}, {}
M.HI14.clear()
two = [cc(0, 0, 100), cc(0, 32, 127), cc(5, 17, 3), cc(5, 49, 9)]
check(M.pair14(two) == two and not M.HI14, "MIDI : curseur et bouton S du nanoKONTROL2 ensemble : deux messages")
check(M.pair14([cc(1, 7, 64), cc(1, 39, 5), cc(1, 39, 6)]) == [("cc14", 1, 7, 64 << 7 | 5), ("cc14", 1, 7, 64 << 7 | 6)],
      "MIDI : vrai CC de 14 bits reconnu")
p = M.Parser()
p.feed(b"\xf0" + b"\x01" * 100000)
check(not p.sysex and p.feed(b"\xb0\x07\x40") == [(0xB0, 0, 7, 0x40)], "MIDI : SysEx sans fin abandonné, messages suivants lus")

# ------------------------------------------------------------------ égaliseur automatique
try:
    import numpy as np
except ImportError:
    np = None
    print("info  numpy absent : égaliseur automatique non essayé")
if np is not None:
    A = load("autoeq")
    # traitements qui faussent la mesure ; mixage en service : un effet ne compte que si une source de la zone y passe
    fx = {"flt_on": 1, "flt_bypass": 0, "fx_on": 1, "fx_bypass": 0, "dly_on": 1, "dly_bypass": 0}
    each = {name: {k: v for k, v in fx.items() if k.startswith(p)} for name, p in (("filtre", "flt"), ("écho", "fx"), ("délai", "dly"))}
    why = lambda **kv: A.blocker({**w.eq_clean({}), **kv}) or ""                 # noqa: E731
    mx = {"mix_on": 1, "mix_bypass": 0}
    check(all(n in why(**v) and n in why(**v, mix_on=1) and n in why(**v, mix_bypass=0) for n, v in each.items()),
          "égaliseur automatique : effet en série, mesure refusée (mixage arrêté ou en bypass)")
    check(not why(**fx, **mx) and not why(**fx, **mx, mix_sir_dly=80, mix_sir_flt=50) and not why(**fx, **mx, mix_flt_pos=2, mix_a_flt=50),
          "égaliseur automatique : mixage en service, effets nourris par la sirène seule, mesure possible")
    check(all(n in why(**fx, **mx, **{f"mix_{c}_{e}": 10}) for c in "abc"
              for e, n in (("flt", "filtre"), ("dly", "délai"), ("echo", "écho"), ("rev", "écho"))) and "filtre" in why(**fx, **mx, mix_flt_pos=1),
          "égaliseur automatique : source A, B ou C envoyée à un effet, ou filtre en série sur la zone, mesure refusée")
    level0, ap.level = ap.level, lambda: {"zones": [{"eq": 0}]}
    off = A.zone_off()
    ap.level = lambda: {"zones": [{"eq": 1}]}
    check("zone 1" in (off or "") and A.zone_off() is None, "égaliseur automatique : zone 1 sans traitements, mesure refusée")
    ap.level = level0
    rate, n = 48000, 48000 * 12
    f = np.fft.rfftfreq(n, 1 / rate)
    f[0] = 1
    shape = np.interp(np.log2(f), np.log2(A.F), A.NEUTRAL)                       # bruit à l'équilibre visé…
    tilt = np.interp(np.log2(f), np.log2([125, 500]), [6, 0])                     # … avec 6 dB de grave en trop
    rng = np.random.default_rng(3)

    def noise(db):
        x = np.fft.irfft(10 ** ((db - 10 * np.log10(f)) / 20) * np.exp(2j * np.pi * rng.random(len(f))), n)
        return x / np.abs(x).max() * 0.25

    def run(x, eq):
        """(gains proposés, écart à la courbe visée de chaque octave avant puis après réglage, en dB)."""
        sp = A.Spectrum(rate, -60)
        pcm = (np.repeat(x[:, None], 2, 1) * 2 ** 31).astype("<i4")
        for i in range(0, n, 2400):
            sp.feed(pcm[i:i + 2400].tobytes(), 2)
        g = A.compute(sp, eq, A.NEUTRAL, 1.0, 9.0)[0]
        src = sp.source(eq)
        dev = [A.levels(sp, p) - A.NEUTRAL for p in (src, src * np.abs(A.geq_h(sp.f, g, rate)) ** 2)]
        return g, *(np.abs(d - np.median(d)).max() for d in dev)

    base = {**w.eq_clean({}), "eq_on": 0, "geq_on": 1}
    g, before, after = run(noise(shape), base)
    check(max(abs(x) for x in g) < 2.5 and after < 0.5, f"égaliseur automatique : son déjà équilibré, peu retouché ({max(abs(x) for x in g):.1f} dB au plus)")
    x = noise(shape + tilt)
    one, before, after = run(x, base)
    check(before > 4 and after < 0.5, f"égaliseur automatique : 6 dB de grave en trop, écart à la courbe visée {before:.1f} dB avant, {after:.1f} dB après")
    y = np.fft.irfft(np.fft.rfft(x) * A.geq_h(f, one, rate), n)                  # le plugin entend le son déjà corrigé
    two = run(y, {**base, **dict(zip(A.KEYS, one))})[0]
    check(max(abs(a - b) for a, b in zip(one, two)) <= 0.5, "égaliseur automatique : recommencer sur le même son donne le même réglage "
          f"({max(abs(a - b) for a, b in zip(one, two)):.1f} dB d'écart au plus)")

print("\nTout est bon : 0 échec(s)" if not fails else f"\nÀ corriger : {fails} échec(s)")
sys.exit(1 if fails else 0)
