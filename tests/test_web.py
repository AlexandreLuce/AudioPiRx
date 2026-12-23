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

print(f"\n{'ÉCHEC' if fails else 'Tout est bon'} : {fails} échec(s)")
sys.exit(1 if fails else 0)
