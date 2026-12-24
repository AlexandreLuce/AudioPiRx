"""Vérifie les réglages de la page web (zones, matrice, égaliseurs), sans Raspberry Pi.

    python3 tests/test_web.py
"""
import os
import re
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
check(set(w.DSP_KEYS) == set(w.plugins.DSP), "traitements du moteur : mêmes blocs pour la page et les plugins")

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

# Réglages d'usine : sources en marche comme à l'installation
kv = w.read_kv(os.path.join(ROOT, "conf", "audiopirx.conf"))
check(w.FACTORY_SOURCES == {sid: kv.get(flag) == "1" for sid, (_, flag, _u, _c) in w.SOURCES.items()},
      "réglages d'usine : sources en marche identiques à conf/audiopirx.conf")

# Journal des versions : la version du projet y a sa section, « Non publié » en tête
chl = open(os.path.join(ROOT, "CHANGELOG.md"), encoding="utf-8").read()
heads = re.findall(r"^## (.+)$", chl, re.M)
check(heads[:1] == ["Non publié"] and any(h.startswith(w.RELEASE + " ") for h in heads),
      f"CHANGELOG.md : « Non publié » puis une section {w.RELEASE}")

print(f"\n{'ÉCHEC' if fails else 'Tout est bon'} : {fails} échec(s)")
sys.exit(1 if fails else 0)
