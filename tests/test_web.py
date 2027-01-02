"""Vérifie les réglages de la page web (zones, matrice, égaliseurs), sans Raspberry Pi.

    python3 tests/test_web.py
"""
import os
import re, shutil
import sys
import tempfile

TMP = tempfile.mkdtemp()
os.environ.update(AUDIOPIRX_WEB_RUN=os.path.join(TMP, "run"), AUDIOPIRX_DSP_SAVED=os.path.join(TMP, "dsp"),
                  AUDIOPIRX_EQ_SAVED=os.path.join(TMP, "eq"), AUDIOPIRX_CONF=os.path.join(TMP, "conf"))
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "web"))
import audiopirx_web as w  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what)
    fails += not ok


# Fichier livré (conf/audiopirx-dsp.conf) : toutes les clés reconnues, valeurs par défaut
kv = w.read_kv(os.path.join(ROOT, "conf", "audiopirx-dsp.conf"))
known = {t[0] for t in w.DSP_TABLE.values()}
check(set(kv) <= known, f"clés de conf/audiopirx-dsp.conf connues de la page ({sorted(set(kv) - known)})")
check(known <= set(kv), f"clés de la page présentes dans conf/audiopirx-dsp.conf ({sorted(known - set(kv))})")
d = w.dsp_clean({k: kv[t[0]] for k, t in w.DSP_TABLE.items() if t[0] in kv})
check(d == w.dsp_clean({}), "conf/audiopirx-dsp.conf : valeurs par défaut de la page")
check(d["out1_src"] == "L" and d["out2_src"] == "R" and d["out3_src"] == "off", "stéréo sur les voies 1 et 2")

# Bornes et choix
d = w.dsp_clean({"zones": 9, "out3_zone": "2", "out3_src": "X", "out1_hp": "80.5", "out1_gain_db": 40,
                 "out1_name": "Tweeter G\n=x", "zone2_source": "bluetooth", "zone3_source": "rm -rf", "xo_slope": 99})
check(d["zones"] == 4 and d["out3_zone"] == 2 and d["out3_src"] == "off", "zones bornées, entrée inconnue : muette")
check(d["out1_hp"] == 80.5 and d["out1_gain_db"] == 12, "fréquence gardée, gain borné à +12 dB")
check(d["out1_name"] == "Tweeter Gx", "nom : caractères de contrôle et = retirés")
check(d["zone2_source"] == "bluetooth" and d["zone3_source"] == "auto" and d["xo_slope"] == "24", "choix inconnus : défaut")

# Écriture puis relecture, comme le moteur la lit (clé=valeur)
w.DSPSTORE.set(d)
w.DSPSTORE.flush()
saved = w.read_kv(w.DSP_SAVED)
check(saved.get("OUT3_ZONE") == "2" and saved.get("ZONE2_SOURCE") == "bluetooth", "fichier enregistré : clés du moteur")
check(w.read_dsp() == d, "relu à l'identique")
check(all("\n" not in v for v in saved.values()), "une valeur par ligne")

e = w.eq_clean({"b1_q": 40, "geq_3": 20})
check(e["geq_3"] == 12, "égaliseur 10 bandes borné à +12 dB")
e = w.eq_clean({"flt_type": 1.6, "echo_time": 5000, "fx_on": 1})
check(e["flt_type"] == 2 and e["echo_time"] == 2000 and e["flt_bypass"] == 1, "filtre et écho : bornes, entier, bypass par défaut")
e = w.eq_clean({"mix_zone": 9})
check(e["mix_zone"] == 4 and w.EQ["mix_zone"][0] == "MIX_ZONE", "zone du plugin Mixage bornée et écrite pour le moteur")
check(set(w.DSP_KEYS) == set(w.plugins.DSP), "traitements du moteur : mêmes blocs pour la page et les plugins")

# Égaliseurs et effets : conf/audiopirx-eq.conf, clés du moteur, valeurs que la page décide seule
kv = w.read_kv(os.path.join(ROOT, "conf", "audiopirx-eq.conf"))
known = {t[0] for t in w.EQ.values()}
check(set(kv) == known, f"clés de conf/audiopirx-eq.conf : celles de la page ({sorted(set(kv) ^ known)})")
check(w.eq_clean({k: kv[t[0]] for k, t in w.EQ.items() if t[0] in kv}) == w.eq_clean({}), "conf/audiopirx-eq.conf : valeurs par défaut de la page")
eng = open(os.path.join(ROOT, "engine", "eq.h"), encoding="utf-8").read()
# Mixage : clés composées par le moteur (mx_key) à partir des noms de voies et d'effets de eq.h
cn, fn = (re.findall(r'"(\w+)"', re.search(rf"MX_{x}N\[.*?\}}", eng, re.S).group(0)) for x in "CF")
mix = {"MIX_ON", "MIX_BYPASS", "MIX_FLT_POS", "MIX_ZONE"} | {f"MIX_{c}_{k}" for c in cn for k in ["LEVEL", "MUTE", "PRE", *fn]}
mix |= {f"MIX_{e}_{k}" for i, e in enumerate(fn) for k in ["RET", "MUTE", *fn[i + 1:]]}
odd = sorted(mix ^ {k for k in known if k.startswith("MIX_")})
check(not odd and len(mix) == 4 + 4 * 7 + 4 * 2 + 6, f"mixage : {len(mix)} clés, les mêmes dans la page et le moteur ({odd})")
miss = sorted(k for k in known - mix if f'"{k}"' not in eng and not (k == "MIX_ZONE" and '"ZONE"' in eng)
              and not re.match(r"(EQ_B\d_|GEQ_\d+$|FLT2?_|DLY_|SIR_|ECHO_|REV_)", k))
check(not miss, f"clés de la page lues par le moteur ({miss})")
e = w.eq_clean({"flt2_type": 0.4, "dly_fb": 500, "sir_lfo": 3.7, "sir_sweep": -99, "lim_on": 7, "dly_mode": 1, "sir_rate": 0.001})
check((e["flt2_type"], e["dly_fb"], e["sir_lfo"], e["sir_sweep"], e["lim_on"], e["dly_mode"], e["sir_rate"]) == (0, 110, 4, -36, 1, 1, 0.05),
      "filtre 2, délai, sirène, limiteur : bornes, entiers et interrupteurs")
e = w.eq_clean({"mix_a_level": -99, "mix_c_level": 40, "mix_b_echo": 250, "mix_sir_flt": -3, "mix_flt_pos": 1.6, "mix_dly_rev": 3,
                "mix_rev_ret": 9, "mix_b_mute": 1, "mix_b_pre": 2})
check([e[k] for k in ("mix_a_level", "mix_c_level", "mix_b_echo", "mix_sir_flt", "mix_flt_pos", "mix_dly_rev", "mix_rev_ret",
                      "mix_b_mute", "mix_b_pre")] == [-40, 6, 100, 0, 2, 1, 6, 1, 1], "mixage : bornes, entier et interrupteurs")
d0 = {k: v for k, v in w.eq_clean({}).items() if k.startswith("mix_")}
check({k: v for k, v in d0.items() if v} == {"mix_bypass": 1, "mix_sir_echo": 50, "mix_sir_rev": 30} and "mix_on" in w.EQ_SERVER
      and "mixer" in w.CONSOLE, "mixage : par défaut en bypass, faders à 0 dB, seule la sirène part vers l'écho et la réverbération")
st0, w.plugins.dsp_state = w.plugins.dsp_state, lambda block: (True, block == "mixer")
w.EQSTORE.set(w.eq_clean({"mix_bypass": 0, "mix_a_dly": 40, "echo_time": 500}))
w.dsp_sync()
on = w.read_eq()
w.plugins.dsp_state = lambda block: (block != "mixer", False)
w.dsp_sync()
off = w.read_eq()
w.plugins.dsp_state = st0
check((on["mix_on"], on["mix_a_dly"], on["mix_bypass"]) == (1, 40, 0) and off["echo_time"] == 500
      and {k: v for k, v in off.items() if k.startswith("mix_")} == d0,
      "mixage : en service avec son plugin ; plugin retiré, réglages par défaut (ceux des autres gardés)")
w.EQSTORE.set(w.eq_clean({}))

# Niveaux par bande des égaliseurs : demande au moteur (fichier touché), deux fois par seconde au plus
import time  # noqa: E402
w.bands_ask()
first = os.stat(w.BANDS)
os.utime(w.BANDS, (1, 1))
w.bands_ask()
soon = os.stat(w.BANDS).st_mtime
time.sleep(0.55)
w.bands_ask()
check(first.st_size == 0 and abs(first.st_mtime - time.time()) < 5 and soon == 1 and abs(os.stat(w.BANDS).st_mtime - time.time()) < 5,
      "niveaux par bande : demande écrite pour le moteur, renouvelée au plus deux fois par seconde")

# Sirène : fichier lu par le moteur (instant de fin sur l'horloge monotone), relâchée seule sans nouvelle du client
S = w.Siren()
S.HOLD_S = 0.3
st = S.set(1)
v = open(S.PATH).read().split()
check(st["gate"] and st["mode"] == "hold" and v[0] == "1" and 0 < int(v[1]) / 1e9 - time.monotonic() < 0.32, "sirène tenue : instant de fin écrit pour le moteur")
check(w.siren_gate() and w.level_reply()["siren"] is True, "sirène tenue : vue aussi par le frontal, dans le relevé rapide")
time.sleep(0.35)
check(not S.state()["gate"] and w.level_reply()["siren"] is False, "sirène tenue : relâchée seule sans nouvelle demande")
check(S.set(1, "latch")["left"] > 500 and S.toggle()["gate"] is False and open(S.PATH).read() == "0\n", "sirène maintenue, puis arrêtée")

# Sons 8 bits (même plugin) : bornes, fichier lu par le moteur, sons mémorisés publiés par le plugin
e = w.eq_clean({"chp_wave": 9, "chp_pitch": 1e6, "chp_slide": -99, "chp_seq": 2.6, "chp_rate": 0, "chp_len": 9999, "chp_hold": 120,
                "chp_level": 0, "chp_sel": 12})
check([e[k] for k in w.EQ if k.startswith("chp_")] == [5, 5000, -48, 3, 1, 3000, 100, -3, 8], "sons 8 bits : bornes et entiers")
check(all(k in w.DSP_KEYS["siren"][1] for k in (*w.CHIP_KEYS, "chp_level", "chp_sel")), "sons 8 bits : réglages du plugin « Sirène dub »")
running = w.plugins.running
w.plugins.running = lambda pid: {"status": {"data": {
    "s2": "Saut | haut|wave=1,pitch=240,slide=19,seq=0,rate=14,len=260,hold=50", "s3": "Abîmé|wave=1,pitch=240",
    "s4": "Fou|wave=99,pitch=x,slide=-99,seq=1,rate=2,len=1e9,hold=5"}}}
w.EQSTORE.set(w.eq_clean({"sir_on": 1, "chp_level": -30}))
w.EQSTORE.flush()


def ask():
    """Dernière demande de son écrite pour le moteur."""
    with open(S.CHIP) as f:
        return [int(x) for x in f.read().split()]


r = S.chip(2)
a = ask()
check(len(a) == 1 and 0 <= time.monotonic_ns() - a[0] < 1e9 and not S.state()["chip"], "son 8 bits joué une fois : instant de la demande écrit")
check((r["chp_pitch"], r["chp_slide"], r["chp_sel"], r["chp_level"]) == (240, 19, 2, -30) and w.read_eq()["chp_len"] == 260,
      "son mémorisé : devient le son en cours, niveau commun gardé")
check(w.EQSTORE.timer is None and w.read_kv(w.EQ_SAVED)["CHP_SEL"] == "1", "son joué : rien n'est écrit sur la carte SD")
r = S.chip(4)
check((r["chp_wave"], r["chp_pitch"], r["chp_slide"], r["chp_len"]) == (5, 880, -48, 3000), "son aux valeurs abîmées : bornées ou par défaut")
bad = 0
for n in (3, 7):
    try:
        S.chip(n)
    except ValueError:
        bad += 1
check(bad == 2 and w.read_eq()["chp_sel"] == 4, "son incomplet ou absent : refusé, rien de changé")
S.chip(2, "latch")
a = ask()
check(len(a) == 2 and a[1] - a[0] == S.LATCH_S * 10**9 and S.state()["chip"], "son maintenu : échéance écrite pour le moteur")
S.chip(4, "pad")
other = len(ask()) == 2 and w.read_eq()["chp_sel"] == 4
S.chip(4, "pad")
same = ask() == [0]
S.chip(2, "pad")
check(other and same and len(ask()) == 1, "touche : un autre son prend la place du maintenu, le même l'arrête, sinon joué une fois")
S.chip(0, "toggle")
on = S.state()["chip"]
S.chip(0, "toggle")
check(on and ask() == [0] and not S.state()["chip"], "maintien basculé, puis arrêté")
S.chip(0, "latch")
S.set(1, "latch")
S.quiet()
check(ask() == [0] and not S.state()["gate"] and not w.siren_gate(), "plugin désactivé : sirène et son maintenu arrêtés")
S.chip(0, "latch")
S.set(1, "latch")
w.Siren().quiet()
check(ask() == [0] and not w.siren_gate(), "page redémarrée : sirène et son maintenu arrêtés")
w.plugins.running = running

# Illustration des plugins : celle du catalogue, seulement un petit fichier du dossier du plugin
plug = w.plugins
cat0, plug.CATALOG = plug.CATALOG, os.path.join(ROOT, "plugins")
ids = [d for d in sorted(os.listdir(plug.CATALOG)) if os.path.isfile(os.path.join(plug.CATALOG, d, "plugin.json"))]
check(len(ids) >= 12 and all(plug._image(d) for d in ids), f"{len(ids)} plugins fournis, chacun avec son illustration")
check(not any(map(plug._image, ("../plugins/siren", "", None, "absent", "siren\n"))), "illustration : identifiant faux ou absent, rien n'est lu")
plug.CATALOG = tempfile.mkdtemp()
os.mkdir(os.path.join(plug.CATALOG, "gros"))
open(os.path.join(plug.CATALOG, "gros", "image.svg"), "w").write("<svg>" + " " * plug.MAX_IMAGE)
check(plug._image("gros") is None, "illustration trop grosse : ignorée")
plug.CATALOG = cat0

# Mixage : sources B et C, niveaux, correcteurs (mêmes clés que le moteur, mix.h)
d = w.dsp_clean({"zone1_mix2_source": "airplay", "zone1_mix_c_on": 0, "zone1_b_treble_db": 30, "zone2_c_bass_db": -40,
                 "zone1_mix_c_db": 5, "zone3_mix2_source": "radio"})
check(d["zone1_mix2_source"] == "airplay" and d["zone1_mix_c_on"] == 0 and d["zone1_mix_b_on"] == 1
      and d["zone1_b_treble_db"] == 12 and d["zone2_c_bass_db"] == -12 and d["zone1_mix_c_db"] == 0
      and d["zone3_mix2_source"] == "none", "mixage : source C, B et C en service, correcteurs bornés à ±12 dB")
check(w.DSP_TABLE["zone2_a_treble_db"][0] == "ZONE2_A_TREBLE_DB" and w.DSP_TABLE["zone4_mix2_source"][0] == "ZONE4_MIX2_SOURCE",
      "mixage : clés du fichier lues par le moteur")
check(all(k in w.ZONE_KEYS for k in ("zone1_mix2_source", "zone1_c_mid_db", "zone1_mix_c_on")), "mixage : réglables par les plugins (droit zones)")

# Chaque plugin fourni passe la vérification de son manifeste (sinon il n'apparaît pas dans le catalogue)
import glob  # noqa: E402
for pj in sorted(glob.glob(os.path.join(ROOT, "plugins", "*", "plugin.json"))):
    d = os.path.dirname(pj)
    try:
        m = w.plugins.manifest_cached(d)
        ok = all(b in w.plugins.DSP for b in m["dsp"])
        check(ok, f"plugin {os.path.basename(d)} : manifeste valide")
    except ValueError as ex:
        check(False, f"plugin {os.path.basename(d)} : {ex}")

# Carte son : détection (fichiers /proc/asound d'un Pi 3 avec une petite carte USB PCM2704 à sortie optique)
A = os.path.join(TMP, "asound")
for n in (0, 1, 2, 10):
    os.makedirs(os.path.join(A, f"card{n}", "pcm0p"), exist_ok=True)
with open(os.path.join(A, "cards"), "w") as f:
    f.write(" 0 [Headphones     ]: bcm2835_headpho - bcm2835 Headphones\n                      bcm2835 Headphones\n"
            " 1 [DAC            ]: USB-Audio - USB Audio DAC\n                      Burr-Brown from TI USB Audio DAC at usb-3f980000.usb-1.4, full speed\n"
            " 2 [vc4hdmi        ]: vc4-hdmi - vc4-hdmi\n                      vc4-hdmi\n"
            "10 [Loopback       ]: Loopback - Loopback\n                      Loopback 1\n")
with open(os.path.join(A, "card1", "usbid"), "w") as f:
    f.write("08bb:2704\n")
with open(os.path.join(A, "card1", "stream0"), "w") as f:
    f.write("Playback:\n  Interface 1\n    Altset 1\n    Format: S16_LE\n    Channels: 2\n    Rates: 32000, 44100, 48000\n"
            "  Interface 1\n    Altset 2\n    Format: S16_LE\n    Channels: 1\n    Rates: 32000, 44100, 48000\n")
w.dac.ASOUND = A
cards = {c["id"]: c for c in w.dac.detect()}
check(set(cards) == {"Headphones", "DAC", "vc4hdmi"}, f"cartes détectées, sans le Loopback ({sorted(cards)})")
u = cards.get("DAC", {})
check(u.get("kind") == "usb" and u.get("chip") == "PCM2704" and u.get("outputs") == ["analog", "optical"]
      and u.get("channels") == 2 and u.get("formats") == ["S16_LE"] and u.get("rates") == [32000, 44100, 48000],
      "carte USB PCM2704 : sorties analogique et optique, 16 bits, 2 voies")
check(cards["vc4hdmi"]["kind"] == "hdmi" and cards["Headphones"]["kind"] == "jack", "HDMI et prise casque reconnues")
conf = {"RX_OUTPUT": "i2s", "DAC_OVERLAY": "hifiberry-dac", "DAC_DEVICE": "hw:CARD=sndrpihifiberry,DEV=0",
        "RX_CHANNELS": "2", "RX_BUFSIZE": "384", "RX_PERIOD": "128"}
keys, reboot = w.dac.plan(conf, "usb")
check(keys["DAC_DEVICE"] == "hw:CARD=DAC,DEV=0" and keys["DAC_OVERLAY"] == "" and keys["RX_OUTPUT"] == "usb"
      and keys["RX_BUFSIZE"] == "1024" and not reboot, "carte USB choisie : périphérique, tampon USB, overlay retiré")
_usb = {**conf, **keys}
keys, _ = w.dac.plan({**_usb, "DAC_OVERLAY": ""}, "dacplus")
check((keys.get("RX_BUFSIZE"), keys.get("RX_PERIOD")) == ("384", "128"), "de la carte USB à une carte I2S : tampon court de nouveau")
keys, _ = w.dac.plan({**conf, "RX_BUFSIZE": "1024", "RX_PERIOD": "256"}, "dacplus")
check("RX_BUFSIZE" not in keys, "d'une carte I2S à une autre : tampon choisi à la main gardé")
_calls, _run, _kv, _ex = [], w.subprocess.run, w.update_kv, w.os.path.exists
w.subprocess.run, w.update_kv = (lambda c, **k: _calls.append(c)), (lambda *a: None)
w.os.path.exists = lambda p: True
try:
    w.set_source_enabled("snapcast", False)
    w.set_source_enabled("snapcast", True)
finally:
    w.subprocess.run, w.update_kv, w.os.path.exists = _run, _kv, _ex
check([c[1] for c in _calls] == ["stop", "disable", "start", "enable"] and not any("--now" in c for c in _calls),
      f"interrupteur d'une source : service arrêté (ou lancé) d'abord, démarrage automatique ensuite ({[c[1] for c in _calls]})")
_calls, _run, _kv, _read, _ex = [], w.subprocess.run, w.update_kv, w.read_kv, w.os.path.exists
_vban_conf = {"VBAN_ENABLED": "1", "VBAN2_ENABLED": "1", "VBAN3_ENABLED": "1"}
w.subprocess.run, w.os.path.exists = (lambda c, **k: _calls.append(c)), (lambda p: True)
w.read_kv = lambda _p: dict(_vban_conf)
w.update_kv = lambda _p, updates: _vban_conf.update(updates)
try:
    w.set_source_enabled("vban", False)
    w.set_source_enabled("vban2", False)
    w.set_source_enabled("vban3", False)
finally:
    w.subprocess.run, w.update_kv, w.read_kv, w.os.path.exists = _run, _kv, _read, _ex
check([c[1] for c in _calls] == ["restart", "enable", "restart", "enable", "stop", "disable"],
      f"interrupteurs VBAN indépendants : service gardé jusqu'à l'arrêt du dernier flux ({[c[1] for c in _calls]})")
try:
    w.dac.plan(conf, "usb", channels=6)
    check(False, "6 voies refusées sur une carte stéréo")
except ValueError:
    check(True, "6 voies refusées sur une carte stéréo")
keys, reboot = w.dac.plan({**conf, "DAC_OVERLAY": ""}, "dacplus")
check(keys["DAC_OVERLAY"] == "hifiberry-dacplus" and keys["DAC_DEVICE"] == "hw:CARD=sndrpihifiberry,DEV=0" and reboot,
      "DAC I2S choisi : overlay, redémarrage demandé")
cfg = os.path.join(TMP, "config.txt")
with open(cfg, "w") as f:
    f.write("dtparam=audio=on\n[pi4]\narm_boost=1\n")
check(w.dac.write_boot_block(cfg, "hifiberry-digi", False) and "[all]\ndtoverlay=hifiberry-digi\n" in open(cfg).read(),
      "config.txt : bloc du DAC écrit dans une section [all]")
check(not w.dac.write_boot_block(cfg, "hifiberry-digi", False), "config.txt : inchangé si rien ne change")
w.dac.write_boot_block(cfg, "", False)
check("AudioPiRx" not in open(cfg).read() and "arm_boost=1" in open(cfg).read(), "config.txt : bloc retiré, le reste gardé")
sg = lambda *a: w.dac.suggest([{"addr": x, "chip": "", "bound": False} for x in a])[0]   # noqa: E731
check(sg(0x4c, 0x3b) == "pcm5122-wm8804" and sg(0x4d, 0x3b) == "justboom-both" and sg(0x3b) == "hifiberry-digi"
      and sg(0x4c) == "rpi-dacplus" and sg(0x4d) == "dacplus" and sg() is None, "carte I2S : puces I2C -> carte courante")
keys, reboot = w.dac.plan({**conf, "DAC_OVERLAY": ""}, "pcm5122-wm8804")
check(keys["DAC_OVERLAY"] == "hifiberry-digi" and keys["DAC_PCM512X"] == "0x4c" and keys["RX_OUTPUT"] == "spdif",
      "PCM5122 + WM8804 : overlay du WM8804, PCM5122 réveillé par le moteur")
os.makedirs(os.path.join(A, "card3", "pcm0p"), exist_ok=True)
with open(os.path.join(A, "cards"), "a") as f:
    f.write(" 3 [sndrpihifiberry]: RPi-WM8804 - snd_rpi_hifiberry_digi\n                      snd_rpi_hifiberry_digi\n")
cards = {c["id"]: c for c in w.dac.detect({"DAC_PROFILE": "pcm5122-wm8804"})}
check(cards.get("sndrpihifiberry", {}).get("outputs") == ["analog", "optical"], "carte I2S à deux puces : analogique et optique")
check(w.dac.detect()[-1]["kind"] == "spdif", "carte WM8804 seule reconnue comme sortie S/PDIF")
keys, reboot = w.dac.plan({**conf, "DAC_OVERLAY": "hifiberry-digi"}, "pcm5122-wm8804")
check(not reboot, "carte I2S déjà chargée : moteur relancé, sans redémarrage")

# Fréquence de sortie : ce que les cartes acceptent, tampon de même durée, sorties ALSA des sources réécrites
def refused(fn, *a):
    try:
        fn(*a)
    except ValueError as e:
        return str(e)
    return ""


digi = {**conf, "DAC_PROFILE": "pcm5122-wm8804", "RX_OUTPUT": "spdif", "RX_RATE": "48000", "RX_BUFSIZE": "1024", "RX_PERIOD": "256"}
usb = {**digi, "DAC_PROFILE": "usb", "RX_OUTPUT": "usb", "DAC_DEVICE": "hw:CARD=DAC,DEV=0"}
k = w.dac.plan_rate(digi, 96000)
check(k == {"RX_RATE": "96000", "RX_BUFSIZE": "2048", "RX_PERIOD": "512"}, f"96 kHz : tampon et période doublés, même durée ({k})")
check(w.dac.plan_rate({**digi, **k}, 44100) == {"RX_RATE": "44100", "RX_BUFSIZE": "1024", "RX_PERIOD": "256"}
      and w.dac.plan_rate(digi, 44100) == {"RX_RATE": "44100"}, "retour à 44,1 kHz : tampon d'avant")
low = {**digi, "RX_RATE": "96000", "RX_BUFSIZE": "384", "RX_PERIOD": "128"}
check(w.dac.plan_rate(low, 48000) == {"RX_RATE": "48000", "RX_BUFSIZE": "384", "RX_PERIOD": "128"},
      "de 96 kHz en tampon court à 48 kHz : pas moins de 384 et 128")
check(w.dac.plan_rate({**digi, "RX_BUFSIZE": "192", "RX_PERIOD": "64"}, 96000) == {"RX_RATE": "96000", "RX_BUFSIZE": "384", "RX_PERIOD": "128"},
      "de 48 à 96 kHz : tampon court choisi à la main gardé, même durée")
check(all(refused(w.dac.plan_rate, digi, x) for x in (22050, 0, "96000", None, True, 96000.5)), "fréquence hors liste refusée")
check("ne joue pas à 96 kHz" in refused(w.dac.plan_rate, usb, 96000), "carte USB à 48 kHz au plus : 96 kHz refusé")
x = refused(w.dac.plan_rate, {**digi, "DAC_EXTRA": "hw:CARD=DAC,DEV=0:2"}, 96000)
check("carte supplémentaire" in x and "retirez-la" in x, f"carte supplémentaire à 48 kHz : 96 kHz refusé ({x})")
check("48 kHz" in refused(w.dac.plan_rate, {**digi, "RX_OUTPUT": "ac3"}, 96000), "AC-3 : 96 kHz refusé")
hi = {**digi, **k}
check("ne joue pas à 96 kHz" in refused(w.dac.plan_extras, hi, [{"card": "DAC", "channels": 2}]), "carte à 48 kHz en plus d'une sortie à 96 : refusée")
keys, _ = w.dac.plan({**hi, "RX_BUFSIZE": "768", "RX_PERIOD": "256"}, "usb")
check(keys.get("RX_RATE") == "48000" and keys["RX_BUFSIZE"] == "1024" and keys["RX_PERIOD"] == "256", "de 96 kHz à une carte USB limitée : 48 kHz, tampon USB")
r = w.dac.rate_state(usb)
check(r["now"] == 48000 and [(c["hz"], bool(c["why"])) for c in r["choices"]] == [(44100, False), (48000, False), (96000, True)], "choix de fréquence d'une carte USB")
check([c["hz"] for c in w.dac.rate_state({**digi, "RX_RATE": "192000"})["choices"]] == [44100, 48000, 96000, 192000], "fréquence réglée à la main : montrée aussi")
a = w.dac.alsa_conf(hi, cores=4)
with open(os.path.join(ROOT, "engine", "audiopirx_engine.c"), encoding="utf-8") as f:
    order = re.findall(r'"(\w+)"', re.search(r"SRC_NAME\[NSRC\] = \{([^}]*)\}", f.read()).group(1))
check(a.count("rate 96000;") == 10 and 'pcm "hw:Loopback,1,0"; rate 96000;' in a
      and 'pcm "hw:Loopback,1,1"; rate 96000;' in a and "samplerate_medium" in a and "a52" not in a
      and "samplerate_medium" not in w.dac.alsa_conf(hi, cores=1),
      "sorties ALSA : huit sources et VBAN 2/3 convertis à 96 kHz, convertisseur selon le Pi")
check(tuple(order[:8]) == w.dac.ALSA_SOURCES and order[8:] == ["sendspin2", "sendspin3", "vban2", "vban3"],
      "sorties ALSA : sous-voies dans l'ordre du moteur ; ensuite, les sources directes sans sous-voie")
a = w.dac.alsa_conf({"RX_RATE": "48000", "RX_OUTPUT": "ac3", "SPDIF_CARD": "sndrpihifiberry"}, cores=4)
check("type a52" in a and 'card "sndrpihifiberry"' in a and a.count("{") == a.count("}"), "sorties ALSA : optique AC-3")
check(cards["DAC"]["port"] == "1.4" and "usb" in cards["DAC"]["fits"], "carte USB : port USB (deux cartes identiques distinctes)")
check("pcm5122-wm8804" in cards["sndrpihifiberry"]["fits"] and "hifiberry-digi" in cards["sndrpihifiberry"]["fits"],
      "carte I2S : modèles qui lui conviennent")
c2 = {"DAC_PROFILE": "pcm5122-wm8804"}
check(w.dac.outputs_on(c2) == ["analog", "optical"] and w.dac.outputs_on({**c2, "DAC_OUTPUTS": "optical"}) == ["optical"]
      and w.dac.outputs_on({**c2, "DAC_OUTPUTS": "hdmi"}) == ["analog", "optical"] and w.dac.outputs_on({"DAC_PROFILE": "usb"}) == [],
      "sorties séparées : en service selon DAC_OUTPUTS (vide ou invalide : toutes)")
keys, _ = w.dac.plan({**conf, "DAC_PROFILE": "pcm5122-wm8804", "DAC_OUTPUTS": "optical"}, "usb")
check(keys["DAC_OUTPUTS"] == "", "autre carte choisie : toutes ses sorties en service")
check(w.dac.set_outputs({"DAC_PROFILE": "usb"}) == [], "carte USB : rien à séparer (sorties câblées ensemble)")
calls = []
real = w.dac.subprocess.run
w.dac.subprocess.run = lambda *a, **k: calls.append(a) or real(["true"] if os.name != "nt" else ["cmd", "/c", "rem"], capture_output=True)
n0 = len(calls)
w.dac.detect({"DAC_PROFILE": "pcm5122-wm8804"})
w.dac.detect({"DAC_PROFILE": "pcm5122-wm8804"})
check(len(calls) == n0, "détection gardée en mémoire : pas d'amixer tant que les cartes ne changent pas")
w.dac.subprocess.run = real

# Cartes supplémentaires (en même temps que le DAC)
w.dac._I2C.update(chips=None, done=True)
mc = {"DAC_DEVICE": "hw:CARD=sndrpihifiberry,DEV=0", "DAC_PROFILE": "pcm5122-wm8804", "RX_CHANNELS": "2"}
k = w.dac.plan_extras(mc, [{"card": "DAC", "channels": 2}])
check(k["DAC_EXTRA"] == "hw:CARD=DAC,DEV=0:2" and k["DAC_PCM512X"] == "0x4c" and k["DAC_JACK"] == "0"
      and k["DAC_EXTRA_OVERLAY"] == "", "carte USB en plus de la carte I2S : voies 3 et 4, PCM5122 toujours réveillé")
check(w.dac.plan_extras(mc, [{"card": "Headphones", "channels": 2}])["DAC_JACK"] == "1",
      "prise casque en carte supplémentaire : audio du Pi gardé (dtparam=audio=on)")
def refused(conf, ex, what):
    try:
        w.dac.plan_extras(conf, ex)
        check(False, what)
    except ValueError as e:
        check(True, f"{what} ({e})")
refused(mc, [{"card": "DAC", "channels": 2}, {"card": "vc4hdmi", "channels": 8}], "plus de 8 voies en tout refusé")
refused(mc, [{"card": "DAC"}, {"card": "DAC"}], "même carte deux fois refusée")
refused(mc, [{"card": "sndrpihifiberry"}], "carte principale en carte supplémentaire refusée")
refused(mc, [{"card": "absente"}], "carte absente refusée")
refused(mc, [{"card": "DAC", "channels": 6}], "plus de voies que la carte refusé")
uc = {"DAC_DEVICE": "hw:CARD=DAC,DEV=0", "DAC_PROFILE": "usb", "RX_CHANNELS": "2"}
k = w.dac.plan_extras(uc, [{"card": "sndrpihifiberry", "channels": 2}])
check(k["DAC_EXTRA_PROFILE"] == "hifiberry-digi" and k["DAC_EXTRA_OVERLAY"] == "hifiberry-digi" and k["DAC_PCM512X"] == "",
      "carte I2S en carte supplémentaire : son overlay gardé (modèle simple sans puce I2C repérée)")
w.dac._I2C.update(chips=[{"addr": 0x4c, "chip": "pcm512x", "bound": False}, {"addr": 0x3b, "chip": "wm8804", "bound": True}],
                  full=True)
k = w.dac.plan_extras(uc, [{"card": "sndrpihifiberry", "channels": 2}])
check(k["DAC_EXTRA_PROFILE"] == "pcm5122-wm8804" and k["DAC_PCM512X"] == "0x4c",
      "carte PCM5122 + WM8804 repérée sur le bus I2C : PCM5122 réveillé aussi en carte supplémentaire")
try:                                              # PCM5122 en 0x4c : un modèle qui l'attend en 0x4d est refusé
    w.dac.plan(mc, "justboom-both")
    check(False, "modèle contraire aux puces repérées refusé")
except ValueError as e:
    check("0x4d" in str(e) and "0x4c" in str(e) and "PCM5122 (0x4c)" in str(e),
          f"modèle contraire aux puces repérées refusé, le bon proposé ({e})")
check(w.dac.i2c_mismatch("pcm5122-wm8804", w.dac.scan_i2c()) is None
      and w.dac.i2c_mismatch("hifiberry-digi", w.dac.scan_i2c()) is None
      and w.dac.i2c_mismatch("dacplus", None) is None and w.dac.i2c_mismatch("dacplus", []) is None
      and w.dac.i2c_mismatch("pcm5102", w.dac.scan_i2c()) is None,
      "modèles qui conviennent acceptés ; rien refusé sans puce repérée (bus éteint, carte sans I2C)")
w.dac._I2C.update(chips=[{"addr": 0x3b, "chip": "wm8804", "bound": True}], full=False)
check(w.dac.i2c_mismatch("pcm5122-wm8804", w.dac.scan_i2c()) is None,
      "bus I2C pas lu en entier (seules les puces tenues par un pilote vues) : rien refusé")
w.dac._I2C.update(chips=None, full=False)
keys, _ = w.dac.plan({**mc, "DAC_EXTRA": "hw:CARD=DAC,DEV=0:2 hw:CARD=Headphones,DEV=0:2"}, "usb", "DAC")
check(keys["DAC_EXTRA"] == "hw:CARD=Headphones,DEV=0:2" and keys["DAC_JACK"] == "1",
      "carte supplémentaire devenue le DAC : retirée des cartes supplémentaires, les autres gardées")
check([e["card"] for e in w.dac.extras_of({"DAC_EXTRA": "hw:CARD=DAC,DEV=0:2  hw:CARD=vc4hdmi,DEV=0:6 n'importe"})] == ["DAC", "vc4hdmi"],
      "DAC_EXTRA relu (entrées invalides ignorées)")
oc = w.out_channels({"RX_CHANNELS": "2", "DAC_EXTRA": "hw:CARD=DAC,DEV=0:2 hw:CARD=Headphones,DEV=0:2"})
check(oc["channels"] == 6 and oc["main_channels"] == 2 and [e["first"] for e in oc["extra"]] == [3, 5],
      "page : 6 voies de matrice, cartes supplémentaires sur les voies 3-4 et 5-6")
cfg2 = os.path.join(TMP, "config2.txt")
open(cfg2, "w").write("arm_boost=1\n")
w.dac.write_boot_block(cfg2, ["", "hifiberry-digi", "hifiberry-digi"], True)
check(open(cfg2).read().count("dtoverlay=hifiberry-digi") == 1 and "dtparam=audio=on" in open(cfg2).read(),
      "config.txt : overlay de la carte supplémentaire écrit une fois, prise casque gardée")
check(set(w.dac.BY_ID) >= {"usb", "pcm5102", "dacplus", "hifiberry-digi", "rpi-dacplus", "justboom-dac", "allo-boss", "hdmi"},
      "cartes courantes proposées")

# Rapport de diagnostic : masquage
import audiopirx_diag as diag  # noqa: E402
r = diag.redact("2026-12-24T01:35:41+01:00 salon-marie x\nDec/2026:01:35:41 fe80::ba27:ebff:fe12:3456 2a01:e0a:1f:2::1\n"
                "b8:27:eb:12:34:56 10.0.0.5 127.0.0.1 UPDATE_TOKEN=github_pat_abcdefghijklmnop password=hunter22", "salon-marie")
check("01:35:41" in r and "fe80" not in r and "2a01" not in r and "b8:27" not in r and "10.0.0.5" not in r
      and "127.0.0.1" in r and "abcdefghij" not in r and "hunter22" not in r and "salon-marie" not in r,
      "diagnostic : IP, MAC, jetons, mots de passe et nom du Pi masqués, heures gardées")
check(diag.redact("audiopirx systemd", "audiopirx") == "audiopirx systemd", "diagnostic : nom du Pi par défaut gardé")
check(diag.conf_clean("# c\nA=1\nSNAP_PASSWORD=x\nWIFI_SSID=maison\nB=\n") == "A=1\nSNAP_PASSWORD=***\nWIFI_SSID=***\nB=",
      "diagnostic : réglages sans commentaires, valeurs secrètes remplacées")

# Demandes à la fois : rien de perdu, rien de refusé à tort
import json  # noqa: E402
import threading  # noqa: E402
import time  # noqa: E402


def at_once(*fns):
    """Lance les fonctions ensemble ; renvoie les exceptions levées."""
    bad = []

    def go(f):
        try:
            f()
        except Exception as e:
            bad.append(repr(e))
    ts = [threading.Thread(target=go, args=(f,)) for f in fns]
    for t in ts:
        t.start()
    for t in ts:
        t.join(60)
    return bad


with open(w.CONF, "w") as f:
    f.write("VBAN_ENABLED=1\nSNAPCAST_ENABLED=1\nAIRPLAY_ENABLED=1\nDLNA_ENABLED=1\n")
_run, _ex, _rd = w.subprocess.run, w.os.path.exists, w.read_conf_text


def slow_read(p):                                 # deux lectures avant la première écriture, si rien ne l'empêche
    t = _rd(p)
    time.sleep(0.05)
    return t


w.subprocess.run, w.os.path.exists, w.read_conf_text = (lambda c, **k: None), (lambda p: True), slow_read
try:
    bad = at_once(*[lambda s=s: w.set_source_enabled(s, False) for s in ("vban", "snapcast", "airplay", "dlna")])
finally:
    w.subprocess.run, w.os.path.exists, w.read_conf_text = _run, _ex, _rd
kv = w.read_kv(w.CONF)
check(not bad and set(kv.values()) == {"0"}, f"quatre sources arrêtées à la fois : les quatre enregistrées ({kv} {bad})")
check(w.clean_num(10 ** 400, 0, 1, 0.5) == 0.5, "nombre démesuré : valeur par défaut")

P = w.plugins
P.ROOT, P.CONF_DIR, P.UNIT_DIR = (os.path.join(TMP, x) for x in ("plugins", "pconf", "units"))
for d in (P.CONF_DIR, P.UNIT_DIR):
    os.makedirs(d)


def plugin(d, version):
    os.makedirs(d)
    with open(os.path.join(d, "plugin.json"), "w") as f:
        json.dump({"id": os.path.basename(d) if version == "1.0" else "essai0", "name": "Essai", "version": version,
                   "exec": ["python3", "main.py"], "api": ["eq"]}, f)
    with open(os.path.join(d, "main.py"), "w") as f:
        f.write(f"# {version}\n")


for i in range(8):
    plugin(os.path.join(P.ROOT, f"essai{i}"), "1.0")
    with open(P.token_path(f"essai{i}"), "w") as f:
        f.write(f"AUDIOPIRX_API_TOKEN={i:048d}\n")
miss, end = [], time.monotonic() + 1.0


def ask(i):
    while time.monotonic() < end:
        P._TOKENS_T[0] = -1e9                     # toujours à relire : le pire cas
        if P.token_lookup(f"{i:048d}") != (f"essai{i}", ("eq",)):
            miss.append(i)


_sw = sys.getswitchinterval()
sys.setswitchinterval(1e-6)                       # fils entrelacés au plus serré
bad = at_once(*[lambda i=i: ask(i) for i in range(6)])
sys.setswitchinterval(_sw)
check(not bad and not miss, f"jetons des plugins relus pendant d'autres demandes : aucun refus à tort ({len(miss)} refus, {bad[:1]})")
check(P.token_lookup("é" * 48) is None and P.token_lookup("9" * 48) is None, "jeton inconnu ou pas en ASCII : refusé")

# Mise à jour d'un plugin qui échoue après l'échange des dossiers (carte pleine) : la version d'avant reste
P.CATALOG = os.path.join(TMP, "catalogue")
plugin(os.path.join(P.CATALOG, "essai0"), "2.0")
_prun, _wc, ran = P.run, P.write_conf, []


def full(*a):
    raise OSError(28, "No space left on device")


P.run, P.write_conf = (lambda *c, **k: ran.append(c) or ("active" if "is-active" in c else "")), full
try:
    P._install("catalog", "essai0")
    kept = P.load_manifest(os.path.join(P.ROOT, "essai0"))["version"]
    err, last = dict(P.JOB), ran[-1]
    P.write_conf = _wc
    P._install("catalog", "essai0")
    new = P.load_manifest(os.path.join(P.ROOT, "essai0"))["version"]
finally:
    P.run, P.write_conf = _prun, _wc
check(kept == "1.0" and err.get("state") == "error" and last == ("systemctl", "restart", "audiopirx-plugin-essai0.service"),
      f"mise à jour d'un plugin, carte pleine : version d'avant remise et relancée ({kept}, {err.get('msg')}, {last})")
check(new == "2.0" and P.JOB.get("state") == "ok" and not [n for n in os.listdir(P.ROOT) if n.startswith(".new")],
      f"mise à jour d'un plugin : installée ensuite ({P.JOB.get('msg')})")

# plugins qui ont changé d'identifiant
def renamed(author, on):
    """Un ancien plugin installé, réglé et avec ses données, et le nouveau au catalogue. Renvoie (ancien, nouveau)."""
    a, b = next(iter(P.RENAMED.items()))
    for base, pid, v, who in ((P.ROOT, a, "1.0.0", author), (P.CATALOG, b, "1.1.0", "Auteur")):
        d = os.path.join(base, pid)
        shutil.rmtree(d, True)
        os.makedirs(d)
        with open(os.path.join(d, "plugin.json"), "w", encoding="utf-8") as f:
            json.dump({"id": pid, "name": pid, "version": v, "author": who, "exec": ["python3", "main.py"],
                       "settings": [{"key": "CANAL", "label": "Canal", "type": "text", "default": "auto"}]}, f)
        open(os.path.join(d, "main.py"), "w").close()
    shutil.rmtree(os.path.join(P.ROOT, b), True)
    shutil.rmtree(P.DATA, True)
    os.makedirs(os.path.join(P.DATA, "private", P.PREFIX + a))
    with open(os.path.join(P.DATA, "private", P.PREFIX + a, a + ".json"), "w") as f:
        f.write("mes motifs")
    with open(P.conf_path(a), "w") as f:
        f.write('CANAL="7"\n')
    if os.path.exists(P.conf_path(b)):
        os.unlink(P.conf_path(b))
    open(os.path.join(P.UNIT_DIR, P.unit_name(a)), "w").close()
    CMDS.clear()
    ON.clear()
    if on:
        ON.add(P.unit_name(a))
    return a, b


def kept_data(pid):
    try:
        with open(os.path.join(P.DATA, "private", P.PREFIX + pid, pid + ".json")) as f:
            return f.read()
    except OSError:
        return None


CMDS, ON = [], set()


def fake_run(*c, **k):
    """systemctl d'essai : retient les services activés."""
    CMDS.append(c[1:])
    unit = c[-1]
    if "is-enabled" in c:
        return "enabled" if unit in ON else "disabled"
    if "enable" in c:
        ON.add(unit)
    elif "disable" in c:
        ON.discard(unit)
    return ""


def renamed_ok(a, b, on):
    """Le nouveau a tout repris ; l'ancien est retiré, ses données gardées ; aucun travail en suspens."""
    return (a not in P.installed_ids() and b in P.installed_ids() and P.read_conf(b) == {"CANAL": "7"} and kept_data(b) == "mes motifs"
            and kept_data(a) == "mes motifs" and not os.path.exists(os.path.join(P.UNIT_DIR, P.unit_name(a)))
            and (P.unit_name(b) in ON) == on and (CMDS[-1] == ("start", P.unit_name(b))) == on
            and not [n for n in os.listdir(P.ROOT) if n.startswith((".reprise-", ".new-"))])


_run, _data, P.DATA = P.run, P.DATA, os.path.join(TMP, "var-lib")
P.run = fake_run
try:
    for on in (True, False):
        a, b = renamed("Auteur", on)
        done = P.rename()
        check(done and renamed_ok(a, b, on), f"plugin renommé, {'en marche' if on else 'arrêté'} : réglages, données et état repris, l'ancien retiré, "
              f"ses données gardées ({CMDS})")
        n = len(CMDS)
        check(not P.rename() and len(CMDS) == n, f"plugin renommé : plus rien à faire ensuite ({CMDS})")
    P._uninstall(b)
    check(kept_data(a) is None and kept_data(b) is None and not os.path.exists(P.conf_path(a)),
          "plugin renommé, désinstallé : les données laissées par l'ancien partent aussi")
    a, b = renamed("Un autre", True)
    P.rename()
    check(a in P.installed_ids() and b not in P.installed_ids() and kept_data(a) == "mes motifs" and not CMDS,
          f"plugin d'un autre auteur sous l'ancien nom : gardé tel quel ({CMDS})")
    # courant coupé à chaque étape (l'exception traverse tout, comme un arrêt) : repris au démarrage suivant, toujours en marche
    for step in range(1, 40):
        a, b = renamed("Auteur", True)
        left = [step]

        def cut(*c, left=left, **k):
            left[0] -= 1
            if left[0] == 0:
                raise KeyboardInterrupt
            return fake_run(*c, **k)
        P.run = cut
        try:
            P.rename()
            break                           # plus d'étape à couper
        except KeyboardInterrupt:
            pass
        P.run = fake_run
        P.rename()
        if not renamed_ok(a, b, True):
            check(False, f"plugin renommé, courant coupé à la commande {step} : {CMDS}")
    P.run = fake_run
    check(8 < step < 39 and renamed_ok(a, b, True), f"plugin renommé, courant coupé à chacune des {step - 1} commandes : repris, rien de perdu")
    # carte pleine, à chaque endroit qui écrit : l'ancien repart, rien ne reste du nouveau
    for name, where in (("write_atomic", P), ("write_conf", P), ("write_unit", P), ("copytree", P.shutil)):
        for nth in (1, 2):
            a, b = renamed("Auteur", True)
            real, left = getattr(where, name), [nth]

            def full(*x, left=left, real=real, **k):
                left[0] -= 1
                if left[0] == 0:
                    raise OSError(28, "No space left on device")
                return real(*x, **k)
            setattr(where, name, full)
            try:
                P.rename()
            finally:
                setattr(where, name, real)
            if left[0] > 0:
                continue                    # appelé une seule fois
            stopped = [i for i, c in enumerate(CMDS) if c[0] == "stop"]
            again = [i for i, c in enumerate(CMDS) if c == ("start", P.unit_name(a))]
            clean = not [n for n in os.listdir(os.path.join(P.DATA, "private")) if b in n] and not os.path.exists(P.conf_path(b)) \
                and not [n for n in os.listdir(P.ROOT) if n.startswith((".reprise-", ".new-"))]
            check(a in P.installed_ids() and b not in P.installed_ids() and kept_data(a) == "mes motifs" and clean and P.unit_name(a) in ON
                  and (not stopped or again and again[-1] > stopped[-1]), f"plugin renommé, carte pleine ({name}, {nth}) : l'ancien repart ({CMDS})")
            P.rename()
            check(renamed_ok(a, b, True), f"plugin renommé, carte pleine ({name}, {nth}) puis place faite : repris ({CMDS})")
    # mise à jour en cours : rien avant la fin
    a, b = renamed("Auteur", True)
    seen, _sleep = [], P.time.sleep
    P.time.sleep = lambda s: seen.append(a in P.installed_ids() and not CMDS)
    try:
        P.rename_later(lambda: len(seen) < 3)
    finally:
        P.time.sleep = _sleep
    check(seen == [True] * 3 and b in P.installed_ids() and a not in P.installed_ids(),
          f"plugin renommé : attend la fin de la mise à jour ({seen})")
finally:
    P.run, P.DATA = _run, _data

# Réglages d'usine : sources en marche comme à l'installation
kv = w.read_kv(os.path.join(ROOT, "conf", "audiopirx.conf"))
check(w.FACTORY_SOURCES == {sid: kv.get(flag) == "1" for sid, (_, flag, _u, _c) in w.SOURCES.items()},
      "réglages d'usine : sources en marche identiques à conf/audiopirx.conf")
check((kv.get("RX_RATE"), kv.get("RX_BUFSIZE"), kv.get("RX_PERIOD")) == ("96000", "768", "256"),
      "moteur d'usine à 96 kHz, tampon DAC gardant 5,3 ms")

# Journal des versions : la version du projet y a sa section, « Non publié » en tête
chl = open(os.path.join(ROOT, "CHANGELOG.md"), encoding="utf-8").read()
heads = re.findall(r"^## (.+)$", chl, re.M)
check(heads[:1] == ["Non publié"] and any(h.startswith(w.RELEASE + " ") for h in heads),
      f"CHANGELOG.md : « Non publié » puis une section {w.RELEASE}")

print(f"\n{'ÉCHEC' if fails else 'Tout est bon'} : {fails} échec(s)")
sys.exit(1 if fails else 0)
