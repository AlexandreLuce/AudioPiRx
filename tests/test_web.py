"""Vérifie les réglages de la page web (zones, matrice, égaliseurs), sans Raspberry Pi.

    python3 tests/test_web.py
"""
import os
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

print(f"\n{'ÉCHEC' if fails else 'Tout est bon'} : {fails} échec(s)")
sys.exit(1 if fails else 0)
