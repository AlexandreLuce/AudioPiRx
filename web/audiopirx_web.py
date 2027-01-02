"""AudioPiRx : page web (port 80) et API, bibliothèque standard uniquement.

- Sources : état (moteur audio, source VBAN, services), marche / arrêt de chaque source, source imposée ou auto.
- Sortie : zones (sources jouées en même temps, chacune son volume) et matrice de sortie de 2 à 8 voies
  (entrée, bande, gain, retard, polarité de chaque voie du DAC), avec des modèles (stéréo, 2.1, 2 × 4 voies…).
- Égaliseurs : mêmes réglages et même API (/api/eq) qu'AudioPiTx ; en service tant que leur plugin est activé.
- Plugins : gestion reprise d'AudioPiTx (audiopirx_plugins.py), mêmes manifestes, même bibliothèque pour les
  plugins (audiopirx_plugin.py), mêmes droits (« api » : eq, plugins).
- Système (comme AudioPiTx) : moteur audio (marche, arrêt), Raspberry Pi (état, redémarrage, extinction), Wi-Fi et
  point d'accès de secours (audiopirx_wifi.py), mises à jour, sauvegarde de la configuration (audiopirx_backup.py),
  DAC (valeurs réelles d'ALSA) et journal du moteur.

- Accès (audiopirx_auth.py) : mot de passe choisi à la première ouverture (ou page laissée ouverte, au choix),
  sessions par cookie, essais limités ; la page elle-même est toujours servie et demande le mot de passe.
- Sur le Pi, ce service (root : services, carte son, plugins, mises à jour…) n'écoute qu'un socket local
  (AUDIOPIRX_WEB_SOCKET), réservé au frontal sans droits (audiopirx_front.py) qui tient le port 80, le nom d'hôte, le
  mot de passe et les sessions : il ne reçoit que des requêtes admises. Sans AUDIOPIRX_WEB_SOCKET (essais, ancienne
  installation), il fait tout lui-même sur le port PORT.

Réglages en cours dans /run/audiopirx-web (lus par le moteur en 10 ms) ; enregistrés dans /etc/default
2 s après le dernier changement, forcés sur la carte SD (fsync) avec une copie .bak : tourner un bouton n'use pas la
carte SD et une coupure de courant ne laisse pas de réglage vide.
"""
import base64, glob, hashlib, io, ipaddress, json, math, os, platform, re, shutil, signal, socket, socketserver, subprocess, sys
import threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import audiopirx_plugins as plugins              # noqa: E402
import audiopirx_systemd as systemd              # noqa: E402
import audiopirx_update as update                # noqa: E402
import audiopirx_wifi as wifi                    # noqa: E402
import audiopirx_backup as backup                # noqa: E402
import audiopirx_auth as auth                    # noqa: E402
import audiopirx_dac as dac                      # noqa: E402
import audiopirx_hardware as hardware            # noqa: E402
import audiopirx_diag as diag                    # noqa: E402
import audiopirx_health as health                # noqa: E402
import audiopirx_page as web_page                # noqa: E402

VERSION = "0.4.4"
RELEASE = "0.4.4"                                # version du projet (étiquette GitHub), dans release.json
PORT = int(os.environ.get("AUDIOPIRX_WEB_PORT", "80"))
HERE = os.path.dirname(os.path.abspath(__file__))
RUN = os.environ.get("AUDIOPIRX_WEB_RUN", "/run/audiopirx-web")
CONF = os.environ.get("AUDIOPIRX_CONF", "/etc/default/audiopirx")
DSP_LIVE, DSP_SAVED = os.path.join(RUN, "dsp"), os.environ.get("AUDIOPIRX_DSP_SAVED", "/etc/default/audiopirx-dsp")
EQ_LIVE, EQ_SAVED = os.path.join(RUN, "eq"), os.environ.get("AUDIOPIRX_EQ_SAVED", "/etc/default/audiopirx-eq")
LEVEL = os.environ.get("AUDIOPIRX_LEVEL", "/dev/shm/audiopirx-level")
BANDS = os.path.join(RUN, "bands")          # touché tant qu'une page affiche les niveaux par bande des égaliseurs
VBAN_STATUS = "/run/audiopirx-vban/status.json"
VBAN2_STATUS = "/run/audiopirx-vban/status2.json"
VBAN3_STATUS = "/run/audiopirx-vban/status3.json"
# Lecteurs Sendspin (trois lecteurs de Music Assistant, une source chacun) : état publié par chaque lecteur, et demandes
# de la page (appairage, lecture / pause), lues par lui (sans droits)
SENDSPINS = ("sendspin", "sendspin2", "sendspin3")
SENDSPIN_CMDS = ("pair", "cancel", "play", "pause", "toggle")


def sendspin_status(sid):
    return os.path.join(os.environ.get("AUDIOPIRX_SENDSPIN_STATUS_DIR", "/dev/shm"), f"audiopirx-{sid}.json")


def sendspin_cmd(sid):
    return os.path.join(RUN, f"{sid}-cmd")
SOCK = os.environ.get("AUDIOPIRX_WEB_SOCKET", "")     # derrière le frontal : socket local seul
FRONT_GROUP = os.environ.get("AUDIOPIRX_FRONT_GROUP", "audiopirx-page")

EXTRA_HOSTS = {h.strip().lower().rstrip(".") for h in os.environ.get("AUDIOPIRX_WEB_HOSTS", "").split(",") if h.strip()}
HOST_SUFFIXES = ("", ".local", ".lan", ".home", ".home.arpa", ".internal", ".localdomain", ".box", ".fritz.box")
IP_HOST_RX = re.compile(r"^(\d{1,3}(\.\d{1,3}){3}|\[[0-9a-f:.]+(%[\w.-]+)?\])$")
SEC_HEADERS = (("X-Frame-Options", "DENY"), ("Content-Security-Policy", "frame-ancestors 'none'"),
               ("X-Content-Type-Options", "nosniff"), ("Referrer-Policy", "same-origin"))

# Sources : (nom affiché, drapeau de /etc/default/audiopirx, services, commande qui doit exister)
SOURCES = {
    "vban": ("VBAN", "VBAN_ENABLED", ["audiopirx-vban"], "/usr/local/bin/audiopirx-vban"),
    "vban2": ("VBAN 2", "VBAN2_ENABLED", ["audiopirx-vban"], "/usr/local/bin/audiopirx-vban"),
    "vban3": ("VBAN 3", "VBAN3_ENABLED", ["audiopirx-vban"], "/usr/local/bin/audiopirx-vban"),
    "snapcast": ("Snapcast", "SNAPCAST_ENABLED", ["audiopirx-snapcast"], "/usr/bin/snapclient"),
    "airplay": ("AirPlay", "AIRPLAY_ENABLED", ["audiopirx-airplay"], "/usr/bin/shairport-sync"),
    "dlna": ("DLNA / UPnP", "DLNA_ENABLED", ["audiopirx-dlna"], "/usr/bin/gmediarender"),
    "sendspin": ("Sendspin 1 (Music Assistant)", "SENDSPIN_ENABLED", ["audiopirx-sendspin"],
                 "/opt/audiopirx-sendspin/venv/bin/python"),
    "sendspin2": ("Sendspin 2 (Music Assistant)", "SENDSPIN2_ENABLED", ["audiopirx-sendspin2"],
                  "/opt/audiopirx-sendspin/venv/bin/python"),
    "sendspin3": ("Sendspin 3 (Music Assistant)", "SENDSPIN3_ENABLED", ["audiopirx-sendspin3"],
                  "/opt/audiopirx-sendspin/venv/bin/python"),
    "bluetooth": ("Bluetooth", "BLUETOOTH_ENABLED", ["audiopirx-btagent", "audiopirx-bluetooth"], "/usr/bin/bluealsa-aplay"),
}
# Sources en marche à l'installation (conf/audiopirx.conf, vérifié par tests/test_web.py) : réglages d'usine
FACTORY_SOURCES = {"vban": True, "vban2": True, "vban3": True, "snapcast": True, "airplay": True, "dlna": True,
                   "sendspin": True, "sendspin2": True, "sendspin3": True, "bluetooth": False}
SERVICES = list(dict.fromkeys(["audiopirx-engine", "audiopirx-web", "audiopirx-front"]
                              + [u for s in SOURCES.values() for u in s[2]]))

# Sortie : zones et matrice (mêmes clés que le moteur, engine/dsp.h). Clé JSON -> (clé du fichier, sorte, bornes ou
# choix, défaut) ; sortes : num, int, choice, flag, text
NZONES, NOUT = 4, 8
TONE = ("bass", "mid", "treble")
DSPDEF = {"zones": ("ZONES", "int", (1, NZONES), 1), "xo_slope": ("XO_SLOPE", "choice", ["12", "24", "48"], "24"),
          "preset": ("PRESET", "text", 24, "stereo")}
for _z in range(1, NZONES + 1):
    DSPDEF[f"zone{_z}_source"] = (f"ZONE{_z}_SOURCE", "choice", ["auto"] + list(SOURCES), "auto")
    DSPDEF[f"zone{_z}_volume_db"] = (f"ZONE{_z}_VOLUME_DB", "num", (-80, 0), 0.0)
    # sources B et C mélangées à A (page Mixage), chacune mise hors service sans perdre son choix
    DSPDEF[f"zone{_z}_mix_source"] = (f"ZONE{_z}_MIX_SOURCE", "choice", ["none"] + list(SOURCES), "none")
    DSPDEF[f"zone{_z}_mix2_source"] = (f"ZONE{_z}_MIX2_SOURCE", "choice", ["none"] + list(SOURCES), "none")
    DSPDEF[f"zone{_z}_mix_b_on"] = (f"ZONE{_z}_MIX_B_ON", "flag", None, 1)
    DSPDEF[f"zone{_z}_mix_c_on"] = (f"ZONE{_z}_MIX_C_ON", "flag", None, 1)
    for _s in "abc":
        DSPDEF[f"zone{_z}_mix_{_s}_db"] = (f"ZONE{_z}_MIX_{_s.upper()}_DB", "num", (-80, 0), 0.0)
        for _b in TONE:                                # correcteur graves / médiums / aigus de chaque source (mix.h)
            DSPDEF[f"zone{_z}_{_s}_{_b}_db"] = (f"ZONE{_z}_{_s.upper()}_{_b.upper()}_DB", "num", (-12, 12), 0.0)
    DSPDEF[f"zone{_z}_eq"] = (f"ZONE{_z}_EQ", "flag", None, 1)
    DSPDEF[f"zone{_z}_lim"] = (f"ZONE{_z}_LIM", "flag", None, 0)   # limiteur de la zone, traitements en service ou non
# Réglages des zones que les plugins peuvent changer (droit « zones ») : source, volume, mixage, égaliseurs
ZONE_KEYS = {k for k in DSPDEF if k.startswith("zone") and k[4:5].isdigit()}
for _o in range(1, NOUT + 1):
    DSPDEF[f"out{_o}_zone"] = (f"OUT{_o}_ZONE", "int", (1, NZONES), 1)
    DSPDEF[f"out{_o}_src"] = (f"OUT{_o}_SRC", "choice", ["L", "R", "M", "off"], "L" if _o == 1 else "R" if _o == 2 else "off")
    DSPDEF[f"out{_o}_hp"] = (f"OUT{_o}_HP", "num", (0, 20000), 0.0)
    DSPDEF[f"out{_o}_lp"] = (f"OUT{_o}_LP", "num", (0, 20000), 0.0)
    DSPDEF[f"out{_o}_gain_db"] = (f"OUT{_o}_GAIN_DB", "num", (-24, 12), 0.0)
    DSPDEF[f"out{_o}_delay_ms"] = (f"OUT{_o}_DELAY_MS", "num", (0, 20), 0.0)
    DSPDEF[f"out{_o}_invert"] = (f"OUT{_o}_INVERT", "flag", None, 0)
    DSPDEF[f"out{_o}_subsonic"] = (f"OUT{_o}_SUBSONIC", "num", (0, 200), 0.0)
    DSPDEF[f"out{_o}_name"] = (f"OUT{_o}_NAME", "text", 24, "Gauche" if _o == 1 else "Droite" if _o == 2 else "")
NAME_RX = re.compile(r"[^\w ()+.,'/-]", re.UNICODE)

# Égaliseurs : mêmes bornes que AudioPiTx et que le moteur (eq.h)
EQ_BANDS = [(20, 2000, True, 1, 100.0, 0.71), (40, 8000, False, 0, 400.0, 1.0),
            (200, 16000, False, 0, 2500.0, 1.0), (1000, 20000, True, 1, 8000.0, 0.71)]
EQ = {"eq_on": ("EQ_ON", 0, 1, 0), "bypass": ("EQ_BYPASS", 0, 1, 0), "gain": ("EQ_GAIN", -24, 12, 0.0)}
EQ_FLAGS = {"eq_on", "bypass"}
for _i, (_lo, _hi, _can, _sh, _f, _q) in enumerate(EQ_BANDS, 1):
    if _can:
        EQ[f"b{_i}_shelf"] = (f"EQ_B{_i}_SHELF", 0, 1, _sh)
    EQ[f"b{_i}_gain"] = (f"EQ_B{_i}_GAIN", -12, 12, 0.0)
    EQ[f"b{_i}_freq"] = (f"EQ_B{_i}_FREQ", _lo, _hi, _f)
    EQ[f"b{_i}_q"] = (f"EQ_B{_i}_Q", 0.3, 5, _q)
    EQ[f"b{_i}_kill"] = (f"EQ_B{_i}_KILL", 0, 1, 0)
    EQ[f"b{_i}_byp"] = (f"EQ_B{_i}_BYPASS", 0, 1, 0)
    EQ_FLAGS |= {f"b{_i}_shelf", f"b{_i}_kill", f"b{_i}_byp"}
GEQ_FREQS = (31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000)
EQ["geq_on"] = ("GEQ_ON", 0, 1, 0)
EQ["geq_bypass"] = ("GEQ_BYPASS", 0, 1, 0)
for _i in range(1, len(GEQ_FREQS) + 1):
    EQ[f"geq_{_i}"] = (f"GEQ_{_i}", -12, 12, 0.0)
EQ_FLAGS |= {"geq_on", "geq_bypass"}
# Filtre résonant (plugin « Filtre résonant »), après le 10 bandes : type 0 passe-bas, 1 passe-haut, 2 passe-bande ;
# pente 0 = 12 dB par octave, 1 = 24 ; résonance 0 à 100 % ; bypass par défaut : activer le plugin ne change rien
EQ["flt_on"] = ("FLT_ON", 0, 1, 0)
EQ["flt_bypass"] = ("FLT_BYPASS", 0, 1, 1)
EQ["flt_type"] = ("FLT_TYPE", 0, 2, 0)
EQ["flt_slope"] = ("FLT_SLOPE", 0, 1, 0)
EQ["flt_freq"] = ("FLT_FREQ", 20, 20000, 1000.0)
EQ["flt_res"] = ("FLT_RES", 0, 100, 25.0)
EQ["flt_gain"] = ("FLT_GAIN", -24, 12, 0.0)
EQ["flt_kill"] = ("FLT_KILL", 0, 1, 0)           # kill : bande filtrée retirée net, quels que soient pente et résonance
# Second filtre, à la suite du premier (deux filtres : couper les graves et les aigus à la fois, bande étroite…)
EQ["flt2_bypass"] = ("FLT2_BYPASS", 0, 1, 1)
EQ["flt2_type"] = ("FLT2_TYPE", 0, 2, 1)
EQ["flt2_slope"] = ("FLT2_SLOPE", 0, 1, 0)
EQ["flt2_freq"] = ("FLT2_FREQ", 20, 20000, 150.0)
EQ["flt2_res"] = ("FLT2_RES", 0, 100, 25.0)
EQ["flt2_gain"] = ("FLT2_GAIN", -24, 12, 0.0)
EQ["flt2_kill"] = ("FLT2_KILL", 0, 1, 0)
EQ_FLAGS |= {"flt_on", "flt_bypass", "flt_slope", "flt_kill", "flt2_bypass", "flt2_slope", "flt2_kill"}
# Écho et réverbération (plugin « Écho et réverbération »), après le filtre : niveaux = envois (0 à 100 %) ; écho :
# temps (ms), répétitions (%), tonalité (Hz), ping-pong ; réverbération : taille et amortissement (%), durée RT60 (s),
# pré-délai (ms) ; bypass commun, par défaut
EQ["fx_on"] = ("FX_ON", 0, 1, 0)
EQ["fx_bypass"] = ("FX_BYPASS", 0, 1, 1)
EQ["echo_level"] = ("ECHO_LEVEL", 0, 100, 20.0)
EQ["echo_time"] = ("ECHO_TIME", 10, 2000, 350.0)
EQ["echo_fb"] = ("ECHO_FB", 0, 95, 30.0)
EQ["echo_tone"] = ("ECHO_TONE", 500, 20000, 6000.0)
EQ["echo_ping"] = ("ECHO_PING", 0, 1, 0)
EQ["rev_level"] = ("REV_LEVEL", 0, 100, 25.0)
EQ["rev_size"] = ("REV_SIZE", 0, 100, 60.0)
EQ["rev_time"] = ("REV_TIME", 0.2, 10, 2.0)
EQ["rev_damp"] = ("REV_DAMP", 0, 100, 40.0)
EQ["rev_pre"] = ("REV_PRE", 0, 250, 20.0)
EQ_FLAGS |= {"fx_on", "fx_bypass", "echo_ping"}
# Délai analogique (plugin « Délai analogique »), avant l'écho : mode 0 bande, 1 puces (BBD) ; temps (ms), répétitions
# (%, au-delà de 100 : auto-oscillation), mélange (%), coupures aiguë et grave du retour (Hz), saturation, pleurage (%)
EQ["dly_on"] = ("DLY_ON", 0, 1, 0)
EQ["dly_bypass"] = ("DLY_BYPASS", 0, 1, 1)
EQ["dly_mode"] = ("DLY_MODE", 0, 1, 0)
EQ["dly_time"] = ("DLY_TIME", 10, 2000, 350.0)
EQ["dly_fb"] = ("DLY_FB", 0, 110, 35.0)
EQ["dly_mix"] = ("DLY_MIX", 0, 100, 30.0)
EQ["dly_tone"] = ("DLY_TONE", 500, 20000, 4500.0)
EQ["dly_low"] = ("DLY_LOW", 20, 1000, 80.0)
EQ["dly_drive"] = ("DLY_DRIVE", 0, 100, 20.0)
EQ["dly_mod"] = ("DLY_MOD", 0, 100, 20.0)
# Sirène dub (plugin « Sirène dub ») : oscillateur (0 sinus, 1 triangle, 2 carré, 3 dent de scie), hauteur (Hz), LFO
# (0 sinus, 1 triangle, 2 carré, 3 montée, 4 descente), vitesse (Hz), profondeur et glissé (demi-tons), attaque et
# relâchement (ms), tonalité (Hz), niveau (dBFS) ; déclenchement à part, par /api/siren (jamais enregistré)
EQ["sir_on"] = ("SIR_ON", 0, 1, 0)
EQ["sir_wave"] = ("SIR_WAVE", 0, 3, 2)
EQ["sir_pitch"] = ("SIR_PITCH", 30, 5000, 600.0)
EQ["sir_lfo"] = ("SIR_LFO", 0, 4, 1)
EQ["sir_rate"] = ("SIR_RATE", 0.05, 40, 4.0)
EQ["sir_depth"] = ("SIR_DEPTH", 0, 24, 5.0)
EQ["sir_sweep"] = ("SIR_SWEEP", -36, 36, -12.0)
EQ["sir_attack"] = ("SIR_ATTACK", 1, 2000, 5.0)
EQ["sir_release"] = ("SIR_RELEASE", 5, 8000, 600.0)
EQ["sir_tone"] = ("SIR_TONE", 200, 20000, 6000.0)
EQ["sir_level"] = ("SIR_LEVEL", -60, -3, -18.0)
# Sons 8 bits (même plugin), réglages du son en cours : onde (0, 1, 2 impulsion 12,5, 25, 50 % ; 3 triangle ; 4 bruit ; 5 bruit
# métallique), hauteur de départ (Hz), glissé jusqu'à la fin (demi-tons), motif (0 à 7) et sa vitesse (notes par seconde), durée
# (ms), tenue avant la descente (%) ; niveau (dBFS) commun à tous ; numéro du son choisi (0 : aucun). Joués par /api/siren
EQ["chp_wave"] = ("CHP_WAVE", 0, 5, 2)
EQ["chp_pitch"] = ("CHP_PITCH", 30, 5000, 880.0)
EQ["chp_slide"] = ("CHP_SLIDE", -48, 48, 0.0)
EQ["chp_seq"] = ("CHP_SEQ", 0, 7, 1)
EQ["chp_rate"] = ("CHP_RATE", 1, 40, 14.0)
EQ["chp_len"] = ("CHP_LEN", 20, 3000, 450.0)
EQ["chp_hold"] = ("CHP_HOLD", 0, 100, 15.0)
EQ["chp_level"] = ("CHP_LEVEL", -60, -3, -18.0)
EQ["chp_sel"] = ("CHP_SEL", 0, 8, 1)
CHIP_KEYS = ("chp_wave", "chp_pitch", "chp_slide", "chp_seq", "chp_rate", "chp_len", "chp_hold")   # gardés pour chaque son
# Limiteur : dernier traitement de chaque zone, réglé zone par zone (zoneN_lim, plus haut). Éteint, il protège quand même
# le son traité (-0,1 dBTP) ; allumé, il agit sur tous les sons de la zone, à -1 dBTP (moins de 2 ms de retard). LIM_ON : ancien
# limiteur commun à toutes les zones traitées, gardé pour reprendre les réglages d'avant (read_dsp)
EQ["lim_on"] = ("LIM_ON", 0, 1, 0)
EQ_FLAGS |= {"dly_on", "dly_bypass", "sir_on", "lim_on"}
# Mixage (plugin « Mixage »), à la place des effets en série : quatre voies (a, b, c : les sources de la zone, sir : la
# sirène) avec fader (dB, -40 = fermé), coupure et un départ par effet (%, après le fader, ou avant : pre) ; un retour par
# effet (fader et coupure). Un seul réglage, appliqué à toutes les zones ou à celle choisie, sur ses propres sources.
# Routage : filtre en départ (0), en série sur le son de la zone (1) ou sur la sirène (2) ; retour d'un effet envoyé
# dans un effet suivant, jamais dans un précédent (pas de boucle). En bypass par défaut : activer le plugin ne change rien
MIX_FX = ("flt", "dly", "echo", "rev")      # dans l'ordre de la chaîne
EQ["mix_on"] = ("MIX_ON", 0, 1, 0)          # plugin activé : écrit par la page seule
EQ["mix_bypass"] = ("MIX_BYPASS", 0, 1, 1)
EQ["mix_flt_pos"] = ("MIX_FLT_POS", 0, 2, 0)
EQ["mix_zone"] = ("MIX_ZONE", 0, NZONES, 0)
EQ_FLAGS |= {"mix_on", "mix_bypass"}
for _c, _s in (("a", {}), ("b", {}), ("c", {}), ("sir", {"echo": 50.0, "rev": 30.0})):
    EQ[f"mix_{_c}_level"] = (f"MIX_{_c.upper()}_LEVEL", -40, 6, 0.0)
    for _k in ("mute", "pre"):
        EQ[f"mix_{_c}_{_k}"] = (f"MIX_{_c.upper()}_{_k.upper()}", 0, 1, 0)
        EQ_FLAGS |= {f"mix_{_c}_{_k}"}
    for _k in MIX_FX:
        EQ[f"mix_{_c}_{_k}"] = (f"MIX_{_c.upper()}_{_k.upper()}", 0, 100, _s.get(_k, 0.0))
for _i, _c in enumerate(MIX_FX):
    EQ[f"mix_{_c}_ret"] = (f"MIX_{_c.upper()}_RET", -40, 6, 0.0)
    for _k in ("mute",) + MIX_FX[_i + 1:]:
        EQ[f"mix_{_c}_{_k}"] = (f"MIX_{_c.upper()}_{_k.upper()}", 0, 1, 0)
        EQ_FLAGS |= {f"mix_{_c}_{_k}"}
EQ_INTS = {"flt_type", "flt2_type", "dly_mode", "sir_wave", "sir_lfo", "chp_wave", "chp_seq", "chp_sel", "mix_flt_pos", "mix_zone"}   # valeurs entières (choix)
EQ_SERVER = {"eq_on", "geq_on", "flt_on", "fx_on", "dly_on", "sir_on", "mix_on"}   # d'après les plugins, jamais pris d'une requête
DSP_KEYS = {"peq": ("eq_on", ["bypass", "gain"] + [k for k in EQ if re.match(r"b\d_", k)]),
            "geq10": ("geq_on", [k for k in EQ if k.startswith("geq_") and k != "geq_on"]),
            "filter": ("flt_on", [k for k in EQ if k.startswith(("flt_", "flt2_")) and k != "flt_on"]),
            "echo": ("fx_on", ["fx_bypass"] + [k for k in EQ if k.startswith(("echo_", "rev_"))]),
            "delay": ("dly_on", [k for k in EQ if k.startswith("dly_") and k != "dly_on"]),
            "siren": ("sir_on", [k for k in EQ if k.startswith(("sir_", "chp_")) and k != "sir_on"]),
            "mixer": ("mix_on", [k for k in EQ if k.startswith("mix_") and k != "mix_on"])}
CONSOLE = ("peq", "eq10", "filter", "delay", "echo", "siren", *plugins.INSTRUMENTS, "mixer", "midi")    # plugins qui ont une carte dans la console, ou un bouton (midi)
SVG_CSP = "default-src 'none'; style-src 'unsafe-inline'; sandbox; frame-ancestors 'none'"   # image de plugin : ni script ni lien


# ---------------------------------------------------------------- Fichiers

def page_html():
    """La page : rassemblée par install.sh ; sinon (lancée depuis le dépôt) à partir des morceaux de web/page."""
    return read_file(os.path.join(HERE, "index.html")) or web_page.build()


def read_file(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return None


def read_conf_text(path):
    """Texte d'un fichier de réglages ; vide ou illisible (carte SD abîmée, coupure) : sa copie .bak."""
    txt = read_file(path)
    if txt and txt.strip():
        return txt
    bak = read_file(path + ".bak")
    return bak if bak and bak.strip() else txt


def read_kv(path):
    out = {}
    for line in (read_conf_text(path) or "").splitlines():
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip().strip('"').strip("'")
    return out


def fsync_dir(d):
    try:
        fd = os.open(d or ".", os.O_RDONLY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)
    except OSError:
        pass


def write_atomic(path, txt, mode=0o644, durable=None, bak=None):
    """Remplace le fichier d'un coup (jamais à moitié écrit). Hors mémoire vive (/run, /dev/shm) : forcé sur la carte
    (fsync du fichier puis du dossier) et doublé d'une copie .bak, reprise si le fichier est un jour vide."""
    if durable is None:
        durable = not path.startswith(("/run/", "/dev/shm/", RUN.rstrip("/") + "/"))
    tmp = f"{path}.{os.getpid()}.{threading.get_ident()}.tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_NOFOLLOW", 0), mode)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(txt)
            if durable:
                f.flush()
                os.fsync(f.fileno())
        os.replace(tmp, path)
    except BaseException:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise
    if durable:
        fsync_dir(os.path.dirname(path))
        if bak if bak is not None else txt.strip():
            write_atomic(path + ".bak", txt, mode, durable=True, bak=False)


def restore_conf(*paths):
    """Au démarrage : fichier de réglages vide ou absent alors que sa copie .bak est bonne -> copie remise."""
    for p in paths:
        cur, b = read_file(p), read_file(p + ".bak")
        if (not cur or not cur.strip()) and b and b.strip():
            write_atomic(p, b, 0o600 if p.endswith(("-update", "-wifi")) else 0o644)
            print(f"Réglages {p} vides : copie de secours reprise", flush=True)


_DAC_REBOOT = [False]                   # overlay du DAC changé : lu au prochain démarrage du Pi


def url_install_allowed():
    """Plugins hors catalogue (adresse, archive envoyée) : permis sauf PLUGIN_URL_INSTALL=0 dans /etc/default/audiopirx."""
    return read_kv(CONF).get("PLUGIN_URL_INSTALL", "1") != "0"


def update_kv(path, changes):
    """Change des clés d'un fichier KEY=VALUE en gardant ses commentaires ; clé absente : ajoutée à la fin."""
    lines, seen = (read_conf_text(path) or "").splitlines(), set()
    for i, line in enumerate(lines):
        k = line.split("=", 1)[0].strip()
        if "=" in line and not line.lstrip().startswith("#") and k in changes:
            lines[i] = f"{k}={changes[k]}"
            seen.add(k)
    lines += [f"{k}={v}" for k, v in changes.items() if k not in seen]
    write_atomic(path, "\n".join(lines) + "\n")


def read_json(path, max_age=None):
    try:
        with open(path, encoding="utf-8") as f:
            d = json.load(f)
    except (OSError, ValueError):
        return None
    if max_age and isinstance(d, dict) and time.time() - d.get("t", 0) > max_age:
        return None
    return d


def clean_num(v, lo, hi, d):
    try:
        v = float(v)
    except (TypeError, ValueError, OverflowError):       # OverflowError : entier démesuré
        return d
    return d if not math.isfinite(v) else min(hi, max(lo, v))


class Store:
    """Réglage appliqué tout de suite (tmpfs, lu par le moteur) et enregistré 2 s après le dernier changement."""
    def __init__(self, live, saved, header, table):
        self.live, self.saved, self.header, self.table = live, saved, header, table
        self.lock = threading.RLock()
        self.timer = None

    def text(self, values):
        return self.header + "".join(f"{self.table[k][0]}={values[k]}\n" for k in self.table)

    def set(self, values, save=True):
        with self.lock:
            os.makedirs(os.path.dirname(self.live), exist_ok=True)
            write_atomic(self.live, self.text(values))
            if not save:                    # son 8 bits joué : enregistré seulement avec le prochain vrai réglage
                return
            if self.timer:
                self.timer.cancel()
            self.timer = threading.Timer(2.0, self.flush)
            self.timer.daemon = True
            self.timer.start()

    def flush(self):
        with self.lock:
            if self.timer:
                self.timer.cancel()
                self.timer = None
            txt = read_file(self.live)
            if txt is not None and txt.strip() and read_file(self.saved) != txt:
                write_atomic(self.saved, txt)


# ---------------------------------------------------------------- Sortie (dsp) et égaliseurs

DSP_TABLE = {k: (v[0],) for k, v in DSPDEF.items()}


def dsp_clean(src):
    out = {}
    for k, (_, kind, arg, d) in DSPDEF.items():
        v = src.get(k, d)
        if kind == "num":
            out[k] = round(clean_num(v, arg[0], arg[1], d), 3)
        elif kind == "int":
            out[k] = int(clean_num(v, arg[0], arg[1], d))
        elif kind == "flag":
            out[k] = 1 if str(v) in ("1", "True", "true") or v is True else 0
        elif kind == "choice":
            out[k] = str(v) if str(v) in arg else d
        else:
            out[k] = NAME_RX.sub("", str(v))[:arg].strip()
    return out


def read_dsp():
    for path in (DSP_LIVE, DSP_SAVED):
        if os.path.exists(path) or os.path.exists(path + ".bak"):
            kv = read_kv(path)
            src = {k: kv[t[0]] for k, t in DSP_TABLE.items() if t[0] in kv}
            if any(f"ZONE{z}_LIM" not in kv for z in range(1, NZONES + 1)) and read_eq()["lim_on"]:
                for z in range(1, NZONES + 1):         # réglages d'avant : limiteur commun, dans les zones traitées
                    src.setdefault(f"zone{z}_lim", kv.get(f"ZONE{z}_EQ", "1") != "0")
            return dsp_clean(src)
    return dsp_clean({})


def eq_clean(src):
    out = {}
    for k, (_, lo, hi, d) in EQ.items():
        v = clean_num(src.get(k, d), lo, hi, d)
        out[k] = int(v != 0) if k in EQ_FLAGS else int(round(v)) if k in EQ_INTS else round(v, 3)
    for i in range(1, len(EQ_BANDS) + 1):
        if out.get(f"b{i}_shelf"):
            out[f"b{i}_q"] = min(out[f"b{i}_q"], 2.0)
    return out


def read_eq():
    for path in (EQ_LIVE, EQ_SAVED):
        if os.path.exists(path) or os.path.exists(path + ".bak"):
            kv = read_kv(path)
            return eq_clean({k: kv[f] for k, (f, *_) in EQ.items() if f in kv})
    return eq_clean({})


DSPSTORE = Store(DSP_LIVE, DSP_SAVED, "# Sortie d'AudioPiRx (modifiée par la page web)\n", DSP_TABLE)
EQSTORE = Store(EQ_LIVE, EQ_SAVED, "# Égaliseurs d'AudioPiRx (modifiés par la page web)\n", EQ)
LOCK = threading.Lock()
RATE_LOCK = threading.Lock()                         # changement de fréquence en cours
RATE_WAIT_S = float(os.environ.get("AUDIOPIRX_RATE_WAIT", "8"))   # le DAC doit jouer à la nouvelle fréquence avant


def dsp_sync():
    """Égaliseur paramétrique (« dsp » : peq), 10 bandes (geq10), filtre résonant (filter), écho et réverbération
    (echo), délai analogique (delay), sirène dub (siren) et mixage (mixer) en service tant qu'un plugin qui les déclare
    est activé ; plus aucun plugin installé : leurs réglages repartent par défaut."""
    with LOCK:
        eq = read_eq()
        new = dict(eq)
        for block, (on_key, keys) in DSP_KEYS.items():
            installed, on = plugins.dsp_state(block)
            new[on_key] = int(on)
            if not installed:
                new.update({k: EQ[k][3] for k in keys})
        if new != eq:
            EQSTORE.set(eq_clean(new))
            EQSTORE.flush()
        if not new.get("sir_on"):
            SIREN.quiet()


class Siren:
    """Déclenchement de la sirène dub : fichier RUN/siren lu par le moteur à chaque période, jamais enregistré.
    « hold » (bouton tenu) : elle sonne tant que le client renouvelle sa demande ; sans nouvelle pendant HOLD_S s
    (client disparu, réseau coupé), elle se relâche seule. « latch » (maintenue) : jusqu'à l'arrêt, LATCH_S s au plus."""
    HOLD_S = 2.5
    LATCH_S = 600
    PATH = os.path.join(RUN, "siren")
    CHIP = os.path.join(RUN, "chip")

    def __init__(self):
        self.lock = threading.Lock()
        self.mode, self.until = None, 0.0

    def state(self):
        with self.lock:
            left = self.until - time.monotonic() if self.mode else 0.0
            if left <= 0:
                self.mode = None
            return {"gate": bool(self.mode), "mode": self.mode, "left": round(max(0.0, left), 1), "chip": self.chip_held()}

    def set(self, gate, mode="hold"):
        with self.lock:
            os.makedirs(RUN, exist_ok=True)
            if gate:
                self.mode = "latch" if mode == "latch" else "hold"
                self.until = time.monotonic() + (self.LATCH_S if self.mode == "latch" else self.HOLD_S)
                write_atomic(self.PATH, f"1 {int(self.until * 1e9)}\n")
            else:
                self.mode, self.until = None, 0.0
                write_atomic(self.PATH, "0\n")
        return self.state()

    def toggle(self):
        return self.set(0) if self.state()["gate"] else self.set(1, "latch")

    def quiet(self):
        """Plus rien ne sonne : plugin désactivé, ou page redémarrée."""
        self.set(0)
        if os.path.exists(self.CHIP):
            write_atomic(self.CHIP, "0\n")

    def chip_held(self):
        """Un son 8 bits est-il maintenu ? D'après la dernière demande, écrite pour le moteur."""
        try:
            return int((read_file(self.CHIP) or "").split()[1]) > time.monotonic_ns()
        except (IndexError, ValueError):
            return False

    def chip(self, n, mode="once"):
        """Joue un son 8 bits : n de 1 à 8, son mémorisé par le plugin, qui devient le son en cours ; 0, le son en cours.
        mode : « once », une fois ; « latch », maintenu (rejoué sans fin, LATCH_S s au plus) ; « toggle », maintenu, ou arrêté
        s'il l'était ; « stop », arrêté ; « pad », comme un appui sur une touche de la console : joué une fois, ou, si un son
        est maintenu, mis à sa place (le même : arrêté). Ses réglages sont écrits d'abord : le moteur les relit dès qu'il voit
        la demande (fichier RUN/chip : son instant, et l'échéance d'un son maintenu). Renvoie les réglages du son ; ValueError
        si le plugin ne publie pas ce son."""
        with LOCK:
            eq = read_eq()
            if mode == "toggle":
                mode = "stop" if self.chip_held() else "latch"
            elif mode == "pad":
                mode = "once" if not self.chip_held() else "stop" if n in (0, eq["chp_sel"]) else "latch"
            if mode != "stop" and n:
                eq = eq_clean({**eq, **chip_sound(n), "chp_sel": n})
                EQSTORE.set(eq, save=False)
            now = time.monotonic_ns()
            os.makedirs(RUN, exist_ok=True)
            write_atomic(self.CHIP, "0\n" if mode == "stop" else f"{now} {now + self.LATCH_S * 10**9}\n" if mode == "latch" else f"{now}\n")
        return {k: v for k, v in eq.items() if k.startswith("chp_")}


SIREN = Siren()


def chip_sound(n):
    """Son 8 bits n tel que le plugin « Sirène dub » le publie dans son état : « nom|wave=2,pitch=880,… »."""
    st = (plugins.running("siren") or {}).get("status") or {}
    vals = dict(v.split("=", 1) for v in str((st.get("data") or {}).get(f"s{n}", "")).rpartition("|")[2].split(",") if "=" in v)
    out = {k: vals.get(k[4:]) for k in CHIP_KEYS}
    if None in out.values():
        raise ValueError("son 8 bits indisponible : plugin « Sirène dub » arrêté ou à mettre à jour")
    return out


def siren_gate():
    """La sirène sonne-t-elle ? Lu dans le fichier du moteur : le frontal, un autre processus, le sait aussi."""
    try:
        with open(Siren.PATH, encoding="ascii") as f:
            v = f.read(64).split()
        return len(v) == 2 and v[0] == "1" and int(v[1]) > time.monotonic_ns()
    except (OSError, ValueError):
        return False


def level_reply():
    """Réponse de /api/level, la même par la page et par le frontal : relevé du moteur et état de la sirène."""
    return {**(read_json(LEVEL, max_age=2.5) or {}), "siren": siren_gate()}


_BANDS = {"t": -10.0}


def bands_ask():
    """/api/level?bands=1 : une carte d'égaliseur est ouverte. Le moteur ne mesure le niveau de chaque bande que si ce
    fichier a moins de 3 s : touché deux fois par seconde au plus, même avec plusieurs pages ouvertes."""
    now = time.monotonic()
    if now - _BANDS["t"] < 0.5:
        return
    _BANDS["t"] = now
    try:
        with open(BANDS, "w"):
            pass
        os.utime(BANDS)
    except OSError:                          # pas de bargraphes, les vumètres restent
        pass


# ---------------------------------------------------------------- Mises à jour

_UPD = {"t": 0.0, "v": None}


def update_hint():
    """Mise à jour publiée ? (relevé de statut : relu toutes les 30 s au plus)"""
    if time.monotonic() - _UPD["t"] < 30:
        return _UPD["v"]
    try:
        u = update.summary()
        j = u.get("job") or {}
        v = {"available": u["available"], "name": (u.get("latest") or {}).get("name"),
             "job": j.get("state") if j.get("state") == "running" else None}
    except Exception:
        v = None
    _UPD.update(t=time.monotonic(), v=v)
    return v


def update_loop():
    """Vérification des mises à jour : 2 min après le démarrage, puis au plus une fois par jour."""
    time.sleep(120)
    while True:
        try:
            if update.due():
                update.check()
                _UPD["t"] = 0.0
        except Exception as e:
            print("Mises à jour :", e, flush=True)
        time.sleep(600)


# ---------------------------------------------------------------- État

def status():
    conf = read_kv(CONF)
    lv = read_json(LEVEL, max_age=2.5)
    svc = systemd.show(SERVICES, ["ActiveState", "SubState", "UnitFileState"])
    sources = []
    for sid, (label, flag, units, cmd) in SOURCES.items():
        sources.append({"id": sid, "label": label, "enabled": conf.get(flag) == "1",
                        "installed": os.path.exists(cmd),
                        "services": {u: svc.get(u, {}).get("ActiveState", "inactive") for u in units}})
    out = {"version": VERSION, "release": RELEASE, "update": update_hint(),
           "name": conf.get("RX_NAME", "AudioPiRx"), "host": socket.gethostname(), "model": pi_model(),
           "engine": lv, "vban": read_json(VBAN_STATUS, max_age=5), "vban2": read_json(VBAN2_STATUS, max_age=5),
           "vban3": read_json(VBAN3_STATUS, max_age=5), "sources": sources,
           "sendspin": {sid: read_json(sendspin_status(sid), max_age=5) for sid in SENDSPINS},
           "services": {u: svc.get(u, {}).get("ActiveState", "inactive") for u in SERVICES},
           "dsp": read_dsp(), "rate": conf.get("RX_RATE"), "dac": conf.get("DAC_OVERLAY"),
           "output": conf.get("RX_OUTPUT", "i2s"), **out_channels(conf)}
    out["health"] = health.HEALTH.report(out)
    out["network"] = health.NET.info()
    return out


def out_channels(conf):
    """Voies de la matrice : celles du DAC puis celles des cartes supplémentaires (noms pour la page)."""
    main = int(clean_num(conf.get("RX_CHANNELS"), 1, NOUT, 2))
    extra, first = [], main + 1
    for e in dac.extras_of(conf):
        if first + e["channels"] - 1 > NOUT:
            break
        extra.append({"card": e["card"], "channels": e["channels"], "first": first})
        first += e["channels"]
    return {"channels": first - 1, "main_channels": main, "extra": extra}


def set_source_enabled(sid, on):
    label, flag, units, cmd = SOURCES[sid]
    if on and not os.path.exists(cmd):
        raise RuntimeError(f"{label} : logiciel non installé (relancer sudo ./install.sh)")
    with LOCK:                              # deux réglages à la fois : aucun perdu
        before = read_kv(CONF)
        update_kv(CONF, {flag: "1" if on else "0"})
        after = read_kv(CONF)
    if sid == "bluetooth" and on:
        subprocess.run(["rfkill", "unblock", "bluetooth"], capture_output=True, timeout=10)
    if sid in {"vban", "vban2", "vban3"}:
        active = any(after.get(k) == "1" for k in ("VBAN_ENABLED", "VBAN2_ENABLED", "VBAN3_ENABLED"))
        was_active = any(before.get(k) == "1" for k in ("VBAN_ENABLED", "VBAN2_ENABLED", "VBAN3_ENABLED"))
        actions = ("restart", "enable") if active and was_active else ("start", "enable") if active else ("stop", "disable")
        for action in actions:
            subprocess.run(["systemctl", action, *units], capture_output=True, timeout=30)
            systemd.invalidate()
        return
    # Le service d'abord, le démarrage automatique ensuite : enable et disable relisent toute la configuration de systemd
    # (3,3 s sur un Pi 3), et avec « --now » le son continuait tout ce temps
    for action in ("start", "enable") if on else ("stop", "disable"):
        subprocess.run(["systemctl", action, *units], capture_output=True, timeout=30)
        systemd.invalidate()


# ---------------------------------------------------------------- Système (onglet Système)

ENGINE = "audiopirx-engine"
_CACHE, _STATIC, _CPU = {}, {}, {}


def run(*cmd, timeout=10):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def restart_chain(conf):
    """Fréquence changée : sorties ALSA des sources réécrites, moteur et lecteurs en marche relancés. Les lecteurs d'abord
    arrêtés : une sous-voie du Loopback garde la fréquence de celui qui la tient ouverte."""
    units = [u for s in SOURCES.values() for u in s[2]]
    st = run("systemctl", "is-active", *units).split()
    on = [u for u, x in zip(units, st) if x in ("active", "activating")]
    if on:
        run("systemctl", "stop", *on, timeout=30)
    try:
        write_atomic(dac.ALSA_CONF, dac.alsa_conf(conf), bak=False)
    finally:
        run("systemctl", "restart", ENGINE, timeout=30)
        if on:
            run("systemctl", "start", *on, timeout=40)
        systemd.invalidate()


def set_rate(hz):
    """Fréquence de sortie choisie dans la page. Le moteur ne publie son relevé qu'une fois le DAC ouvert : sans relevé à
    la nouvelle fréquence, la carte l'a refusée, et l'ancienne est remise. RuntimeError dans ce cas."""
    if not RATE_LOCK.acquire(blocking=False):
        raise RuntimeError("un changement de fréquence est déjà en cours")
    try:
        with LOCK:
            old = read_kv(CONF)
            keys = dac.plan_rate(old, hz)
            if dac.current_rate(old) == hz:
                return {}
            update_kv(CONF, keys)
        restart_chain({**old, **keys})
        end = time.monotonic() + RATE_WAIT_S
        while time.monotonic() < end:
            if (read_json(LEVEL, max_age=2.5) or {}).get("rate") == hz:
                return keys
            time.sleep(0.2)
        with LOCK:
            back = {**{k: old.get(k) for k in keys}, "RX_RATE": str(dac.current_rate(old))}   # clé absente : 48000
            update_kv(CONF, back)
        restart_chain({**old, **back})
        raise RuntimeError(f"la carte son n'a pas démarré à {dac.rate_txt(hz)} : retour à {dac.rate_txt(dac.current_rate(old))}")
    finally:
        RATE_LOCK.release()


def cached(key, ttl, fn):
    now = time.monotonic()
    hit = _CACHE.get(key)
    if hit and now - hit[0] < ttl:
        return hit[1]
    v = fn()
    _CACHE[key] = (now, v)
    return v


def pi_model():
    if "model" not in _STATIC:
        _STATIC["model"] = (read_file("/proc/device-tree/model") or "").strip("\x00\n ") or "Raspberry Pi"
    return _STATIC["model"]


def host_info():
    if "os" not in _STATIC:
        osr = dict(re.findall(r'^(\w+)="?([^"\n]*)"?$', read_file("/etc/os-release") or "", re.M))
        _STATIC.update(model=(read_file("/proc/device-tree/model") or "").strip("\x00\n ") or "Raspberry Pi",
                       os=osr.get("PRETTY_NAME", "Linux"), kernel=platform.release(), hostname=socket.gethostname(),
                       cpus=os.cpu_count() or 1)
    mem = dict(re.findall(r"^(\w+):\s+(\d+)", read_file("/proc/meminfo") or "", re.M))
    du = shutil.disk_usage("/")
    thr = re.search(r"0x([0-9a-fA-F]+)", cached("throttled", 10, lambda: run("vcgencmd", "get_throttled", timeout=3)))
    try:
        temp = round(int(read_file("/sys/class/thermal/thermal_zone0/temp") or "0") / 1000, 1)
    except ValueError:
        temp = None
    return dict(_STATIC,
                ip=(cached("ip", 30, lambda: run("hostname", "-I")).split() or [""])[0],
                uptime_s=int(float((read_file("/proc/uptime") or "0").split()[0])),
                mem_total_mb=int(mem.get("MemTotal", 0)) // 1024, mem_avail_mb=int(mem.get("MemAvailable", 0)) // 1024,
                disk_total_gb=round(du.total / 1e9, 1), disk_free_gb=round(du.free / 1e9, 1),
                throttled=int(thr.group(1), 16) if thr else None,
                load=(read_file("/proc/loadavg") or "0 0 0").split()[:3], temp_c=temp)


def cpu_share(pid):
    """Part d'un cœur prise par un programme depuis le relevé précédent (%), ou None au premier relevé."""
    try:
        f = (read_file(f"/proc/{int(pid)}/stat") or "").rsplit(")", 1)[1].split()
        ticks = int(f[11]) + int(f[12])
    except (IndexError, ValueError):
        return None
    now, prev = time.monotonic(), _CPU.get(pid)
    _CPU.clear()
    _CPU[pid] = (now, ticks)
    if not prev or now - prev[0] < 0.5:
        return None
    return round(100.0 * (ticks - prev[1]) / os.sysconf("SC_CLK_TCK") / (now - prev[0]), 1)


def dac_params():
    """Valeurs réelles d'ALSA pour chaque sortie ouverte (hors Loopback, lien interne des sources)."""
    out = []
    for path in sorted(glob.glob("/proc/asound/card*/pcm*p/sub*/hw_params")):
        txt = (read_file(path) or "").strip()
        if not txt or txt == "closed":
            continue
        card = path.split("/")[3]
        ident = (read_file(f"/proc/asound/{card}/id") or card).strip()
        if ident == "Loopback":
            continue
        out.append({"card": ident, "hw_params": txt})
    return out


def system_info(with_log=False):
    units = SERVICES + ["audiopirx-wifi"]
    sv = systemd.show(units, ["ActiveState", "SubState", "UnitFileState", "MainPID", "NRestarts", "ActiveEnterTimestamp"])
    eng = sv.get(ENGINE + ".service", sv.get(ENGINE, {}))
    pid = eng.get("MainPID", "0")
    d = {"host": host_info(), "engine": {**eng, "cpu": cpu_share(pid) if pid not in ("", "0") else None},
         "services": [{"unit": u, **{k: (sv.get(u + ".service") or sv.get(u) or {}).get(k, "") for k in
                       ("ActiveState", "SubState", "UnitFileState", "NRestarts")}} for u in units],
         "dac": dac_params(), "level": read_json(LEVEL, max_age=2.5), "release": RELEASE, "version": VERSION}
    if with_log:
        d["log"] = run("journalctl", "-u", ENGINE, "-u", "audiopirx-vban", "-n", "120", "--no-pager", "-o", "short",
                       timeout=8).strip()
    return d


def power_later(action):
    def go():
        time.sleep(1.0)                     # laisse partir la réponse HTTP
        run("systemctl", action)
    threading.Thread(target=go, daemon=True).start()


# ---------------------------------------------------------------- Serveur

def host_allowed(host):
    """Nom de la requête : adresse IP, nom du Pi (seul ou avec un suffixe de réseau local), localhost ou nom déclaré
    dans AUDIOPIRX_WEB_HOSTS. Protège du « DNS rebinding » : un site extérieur ne peut ni lire ni piloter la page."""
    h = (host or "").strip().lower()
    if not h:
        return True
    if not h.startswith("[") or "]:" in h:
        h = h.rsplit(":", 1)[0]
    h = h.rstrip(".")
    if IP_HOST_RX.match(h) or h == "localhost" or h in EXTRA_HOSTS:
        return True
    me = socket.gethostname().lower()
    return any(h == me + s for s in HOST_SUFFIXES)


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "AudioPiRx"
    # Ce qu'un plugin peut faire avec son jeton (champ « api » de son plugin.json)
    PLUGIN_API = {("GET", "/api/eq"): "eq", ("POST", "/api/eq"): "eq",
                  ("GET", "/api/siren"): "eq", ("POST", "/api/siren"): "eq",
                  ("GET", "/api/zones"): "zones", ("POST", "/api/zones"): "zones",
                  ("GET", "/api/plugins"): "plugins", ("POST", "/api/plugins"): "plugins"}

    def log_message(self, *a):
        pass

    csp = None                              # politique propre à une réponse (images des plugins)

    def end_headers(self):
        for k, v in SEC_HEADERS:
            self.send_header(k, self.csp if self.csp and k == "Content-Security-Policy" else v)
        super().end_headers()

    def send(self, code, body, ctype="application/json", cookie=None):
        data = body if isinstance(body, bytes) else json.dumps(body, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype + "; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        if cookie is not None:              # session : jamais lisible par le script de la page, jamais envoyée par un autre site
            self.send_header("Set-Cookie", f"{auth.COOKIE}={cookie}; Path=/; HttpOnly; SameSite=Strict; "
                             f"Max-Age={auth.SESSION_S if cookie else 0}")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(data)

    # Sans session : la page elle-même et ce qu'il faut pour s'identifier ou choisir un mot de passe
    PUBLIC = {("GET", "/"), ("GET", "/index.html"), ("HEAD", "/"), ("GET", "/api/session"), ("POST", "/api/login"),
              ("POST", "/api/logout"), ("POST", "/api/password")}
    _BASIC = {}                             # empreinte de l'en-tête Basic accepté -> instant (évite scrypt à chaque appel)

    def session_token(self):
        for part in (self.headers.get("Cookie") or "").split(";"):
            k, _, v = part.strip().partition("=")
            if k == auth.COOKIE:
                return v.strip()
        return ""

    def client_key(self):
        """Adresse comptée pour la limite des essais de mot de passe. Les pages des plugins le vérifient par 127.0.0.1, en donnant
        l'adresse de leur visiteur : sans cela, un visiteur qui se trompe bloquait ces pages pour tous. Venu du réseau, cet
        en-tête est ignoré."""
        addr = self.client_address[0]
        via = self.headers.get("X-AudioPiRx-Client")
        if via and addr in ("127.0.0.1", "::1", "::ffff:127.0.0.1"):
            try:
                return auth.VIA_PLUGIN + str(ipaddress.ip_address(via.strip()))
            except ValueError:
                pass
        return addr

    def auth_ok(self):
        m = auth.mode()
        if m == "open":
            return True
        if m != "password":                 # aucun choix encore fait : la page demande d'abord un mot de passe
            return False
        if auth.session_ok(self.session_token()):
            return True
        h = self.headers.get("Authorization", "")
        if not h.startswith("Basic "):      # scripts (Home Assistant…) : même mot de passe, mêmes limites
            return False
        key, now = hashlib.sha256((auth.stamp() + h).encode()).hexdigest(), time.monotonic()
        if now - self._BASIC.get(key, -1e9) < 60:
            return True
        ip = self.client_key()
        if auth.wait_for(ip):
            return False
        try:
            pw = base64.b64decode(h[6:], validate=True).decode().split(":", 1)[1]
        except (ValueError, IndexError, UnicodeDecodeError):
            pw = None
        if pw is not None and auth.check_password(pw):
            auth.succeeded(ip)
            if len(self._BASIC) > 50:
                self._BASIC.clear()
            self._BASIC[key] = now
            return True
        auth.failed(ip)
        return False

    BEHIND = False                          # derrière le frontal (socket local) : main() le met si AUDIOPIRX_WEB_SOCKET

    def parse_request(self):
        """Derrière le frontal : corps lu en entier avant toute réponse (taille déjà bornée par lui). Un refus qui
        fermerait la connexion avec des octets non lus ferait perdre la réponse au frontal (RST)."""
        ok = super().parse_request()
        if ok and self.BEHIND:
            try:
                n = int(self.headers.get("Content-Length") or 0)
            except ValueError:
                n = -1
            if not 0 <= n <= plugins.MAX_ZIP + (1 << 20):
                self.send_error(400)
                return False
            self.rfile = io.BytesIO(self.rfile.read(n) if n else b"")
            self.close_connection = True    # une requête par connexion : celle du frontal
        return ok

    def guard(self):
        self.plugin_api = None
        if self.BEHIND:                     # le socket n'est ouvert qu'au frontal ; l'en-tête, il le met toujours
            if self.headers.get("X-AudioPiRx-Front") != "1":
                self.close_connection = True
                self.send(403, {"error": "requête venue d'ailleurs que du frontal de la page"})
                return False
            self.client_address = (self.headers.get("X-AudioPiRx-Client") or "?", 0)
        elif not host_allowed(self.headers.get("Host")):
            self.close_connection = True
            self.send(421, {"error": "nom d'hôte non reconnu : ouvrir la page par l'adresse IP ou le nom du Pi"})
            return False
        tok = self.headers.get("X-AudioPiRx-Token")
        if tok:
            return self.check_token(tok)
        if self.BEHIND:                     # nom d'hôte, session ou mot de passe : vérifiés par le frontal
            return True
        if (self.command, self.path.split("?", 1)[0]) in self.PUBLIC or self.auth_ok():
            return True
        m = auth.mode()
        self.send(401, {"error": "choisissez d'abord un mot de passe pour la page" if m == "unset" else "mot de passe requis",
                        "auth": m, "wait": auth.wait_for(self.client_address[0])})
        return False

    def check_token(self, tok):
        """Jeton d'un plugin (en-tête X-AudioPiRx-Token) : seulement les droits déclarés dans son plugin.json."""
        who = plugins.token_lookup(tok)
        need = self.PLUGIN_API.get((self.command, self.path.split("?", 1)[0]))
        if who and need in who[1]:
            self.plugin_api = who
            return True
        self.close_connection = True
        self.send(403, {"error": "jeton de plugin invalide, ou droit non déclaré dans son plugin.json (« api »)"})
        return False

    def body(self, limit=1 << 16):
        try:
            n = int(self.headers.get("Content-Length", 0) or 0)
        except ValueError:
            n = -1
        if not 0 <= n <= limit:
            raise ValueError("requête trop grande")
        try:
            b = json.loads(self.rfile.read(n) or b"{}")
        except RecursionError:              # imbrication sans fin
            raise ValueError("JSON illisible") from None
        if not isinstance(b, dict):
            raise ValueError("objet JSON attendu")
        return b

    def captive(self):
        """Point d'accès de secours ouvert : toute adresse inconnue (test de connexion des téléphones, site
        quelconque) est renvoyée vers la page, qui s'ouvre alors seule (portail captif)."""
        host = (self.headers.get("Host") or "").rsplit(":", 1)[0].strip("[]").lower()
        if self.BEHIND or not host or host_allowed(self.headers.get("Host")):      # derrière : fait par le frontal
            return False
        if cached("apmode", 3, lambda: wifi.read_state().get("mode")) != "ap":
            return False
        self.send_response(302)
        self.send_header("Location", f"http://{wifi.AP_ADDR}/")
        self.send_header("Content-Length", "0")
        self.end_headers()
        return True

    def do_GET(self):
        if self.captive() or not self.guard():
            return
        path, _, qs = self.path.partition("?")
        query = dict(p.split("=", 1) for p in qs.split("&") if "=" in p)
        try:
            if path in ("/", "/index.html"):
                return self.send(200, page_html().encode(), "text/html")
            if path == "/api/status":
                return self.send(200, status())
            if path == "/api/dac":            # carte son : réglage, cartes présentes, cartes courantes
                return self.send(200, {**dac.summary(read_kv(CONF)), "reboot": _DAC_REBOOT[0]})
            if path == "/api/session":
                return self.send(200, {**auth.summary(self.session_token()), "min": auth.MIN_LEN})
            if path == "/api/auth":            # pages des plugins (web_guard) : mêmes noms, même session ou mot de passe
                if not host_allowed(self.headers.get("X-AudioPiRx-Host")):
                    return self.send(421, {"error": "nom d'hôte non reconnu"})
                return self.send(200, {"ok": True, "password": auth.mode() == "password"})
            if path == "/api/dsp":
                return self.send(200, read_dsp())
            if path == "/api/eq":
                return self.send(200, read_eq())
            if path == "/api/update":
                return self.send(200, update.summary())
            if path == "/api/level":          # vumètres de la console (Mixage) : relevé du moteur seul, léger
                if query.get("bands") == "1":
                    bands_ask()
                return self.send(200, level_reply())
            if path == "/api/zones":
                d = read_dsp()
                return self.send(200, {k: v for k, v in d.items() if k in ZONE_KEYS or k == "zones"})
            if path == "/api/plugins":
                if self.plugin_api:
                    return self.send(200, plugins.listing_for_plugins())
                return self.send(200, {**plugins.listing(), "url_install": url_install_allowed()})
            if path == "/api/console":
                return self.send(200, {k: plugins.running(k) for k in CONSOLE})
            if path == "/api/siren":
                return self.send(200, SIREN.state())
            if path in plugins.INSTRUMENT_API:  # carte d'un instrument (plugin) : son état, tel qu'il le publie
                pid = plugins.INSTRUMENT_API[path]
                st = plugins.instrument_state(pid)
                return self.send(200 if st else 409, st or {"error": f"plugin « {plugins.INSTRUMENTS[pid]} » non activé"})
            if path == "/api/plugins/image":
                try:
                    svg = read_file(plugins.image_path(query.get("id", "")))
                except KeyError:
                    svg = None
                if not svg:
                    return self.send(404, {"error": "plugin inconnu ou sans illustration"})
                self.csp = SVG_CSP
                try:
                    return self.send(200, svg.encode(), "image/svg+xml")
                finally:
                    self.csp = None
            if path == "/api/plugins/log":
                return self.send(200, {"log": plugins.log(query.get("id", ""))})
            if path == "/api/system":
                return self.send(200, system_info(query.get("log") == "1"))
            if path == "/api/wifi":
                return self.send(200, wifi.status())
            if path == "/api/wifi/scan":
                try:
                    return self.send(200, {"networks": wifi.scan()})
                except (ValueError, RuntimeError) as e:
                    return self.send(409, {"error": str(e)})
            if path == "/api/backup":
                with backup._LOCK:
                    return self.send(200, dict(backup.JOB) or {})
            if path == "/api/diagnostic":      # rapport à joindre à une demande d'aide (rien de privé)
                data = diag.report(sys.modules[__name__]).encode()
                self.send_response(200)
                self.send_header("Content-Type", "text/plain; charset=utf-8")
                self.send_header("Content-Length", str(len(data)))
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Disposition", 'attachment; filename="audiopirx-diagnostic-'
                                 + time.strftime("%Y%m%d-%H%M") + '.txt"')
                self.end_headers()
                self.wfile.write(data)
                return None
            if path == "/api/backup/export":
                data = backup.export(sys.modules[__name__], query.get("secrets") == "1")
                name = f"audiopirx-{socket.gethostname()}-{time.strftime('%Y%m%d-%H%M')}.json"
                raw = json.dumps(data, ensure_ascii=False, indent=1).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json; charset=utf-8")
                self.send_header("Content-Disposition", f'attachment; filename="{name}"')
                self.send_header("Content-Length", str(len(raw)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                self.wfile.write(raw)
                return
        except KeyError:
            return self.send(404, {"error": "inconnu"})
        except Exception as e:
            return self.send(500, {"error": str(e)})
        self.send(404, {"error": "inconnu"})

    def do_POST(self):
        if not self.guard():
            return
        if not self.plugin_api and self.headers.get("X-AudioPiRx") != "1":   # bloque les requêtes venues d'un autre site
            self.close_connection = True
            return self.send(403, {"error": "en-tête X-AudioPiRx manquant"})
        if self.path == "/api/plugins/upload":
            return self.plugin_upload()
        try:
            body = self.body(1 << 19 if self.path == "/api/backup/import" else 1 << 16)   # sauvegarde : 512 Ko
        except ValueError as e:
            self.close_connection = True
            return self.send(400, {"error": str(e)})
        if self.path in ("/api/login", "/api/logout", "/api/password"):
            return self.access(body)
        try:
            if self.path == "/api/dsp":
                with LOCK:
                    v = read_dsp()
                    v.update({k: x for k, x in body.items() if k in DSP_TABLE})
                    v = dsp_clean(v)
                    DSPSTORE.set(v)
                return self.send(200, v)
            if self.path == "/api/zones":       # page Mixage, plugins (MIDI) : réglages des zones seulement
                with LOCK:
                    v = read_dsp()
                    v.update({k: x for k, x in body.items() if k in ZONE_KEYS})
                    v = dsp_clean(v)
                    DSPSTORE.set(v)
                return self.send(200, {k: x for k, x in v.items() if k in ZONE_KEYS or k == "zones"})
            if self.path == "/api/siren":      # sirène dub : tenue (renouvelée par le client), maintenue ou arrêtée
                # {"chip": 1 à 8} : son 8 bits mémorisé, {"chip": 0} : celui des réglages en cours ; avec "mode" : "once" (par
                # défaut), "latch" (maintenu), "toggle", "stop" ou "pad" (appui sur une touche : voir Siren.chip)
                if not read_eq()["sir_on"]:
                    SIREN.quiet()
                    return self.send(409, {"error": "plugin « Sirène dub » non activé"})
                if "chip" in body:
                    n, mode = body["chip"], body.get("mode", "once")
                    if type(n) is not int or not 0 <= n <= EQ["chp_sel"][2]:
                        return self.send(400, {"error": "chip : 0 à 8"})
                    if mode not in ("once", "latch", "toggle", "stop", "pad"):
                        return self.send(400, {"error": "mode : once, latch, toggle, stop ou pad"})
                    try:
                        return self.send(200, SIREN.chip(n, mode))
                    except ValueError as e:
                        return self.send(409, {"error": str(e)})
                if body.get("toggle"):
                    return self.send(200, SIREN.toggle())
                if body.get("gate") not in (0, 1):                      # True == 1, False == 0
                    return self.send(400, {"error": "gate : 0 ou 1"})
                return self.send(200, SIREN.set(int(body["gate"]), body.get("mode", "hold")))
            if self.path in plugins.INSTRUMENT_API:      # réglages, touches, motifs : voir command() dans plugins/ID/main.py
                pid = plugins.INSTRUMENT_API[self.path]
                if len(json.dumps(body)) > 3000:                        # un datagramme par commande
                    return self.send(400, {"error": "commande trop longue"})
                try:
                    plugins.instrument_send(pid, body)
                except OSError:
                    return self.send(409, {"error": f"plugin « {plugins.INSTRUMENTS[pid]} » non activé"})
                return self.send(200, {"ok": True})
            if self.path == "/api/sendspin":
                cmd, sid = body.get("cmd"), body.get("id", "sendspin")
                if cmd not in SENDSPIN_CMDS or sid not in SENDSPINS:
                    return self.send(400, {"error": "cmd : " + ", ".join(SENDSPIN_CMDS) + " ; id : " + ", ".join(SENDSPINS)})
                write_atomic(sendspin_cmd(sid), cmd + "\n")    # fichier nouveau à chaque demande (autre inode)
                return self.send(200, {"ok": True})
            if self.path == "/api/update":
                action = body.get("action")
                if action == "check":
                    update.check()
                elif action == "settings":
                    update.set_enabled(bool(body.get("enabled")))
                elif action in ("install", "rollback"):
                    DSPSTORE.flush()           # réglages en cours enregistrés : install.sh les garde
                    EQSTORE.flush()
                    update.start(action)
                else:
                    return self.send(400, {"error": "action inconnue"})
                _UPD["t"] = 0.0
                return self.send(200, update.summary())
            if self.path == "/api/eq":
                with LOCK:                     # page et plugins à la fois : aucun changement perdu
                    eq = read_eq()
                    eq.update({k: v for k, v in body.items() if k in EQ and k not in EQ_SERVER})
                    eq = eq_clean(eq)
                    EQSTORE.set(eq)
                return self.send(200, eq)
            if self.path == "/api/source":
                sid = body.get("id")
                if sid not in SOURCES or body.get("enabled") not in (0, 1, True, False):
                    return self.send(400, {"error": "id (source) et enabled (0 ou 1) attendus"})
                set_source_enabled(sid, bool(body["enabled"]))
                return self.send(200, {"ok": True})
            if self.path == "/api/plugins":
                return self.plugin_cmd(body)
            if self.path == "/api/dac" and body.get("action") == "scan":    # carte I2S : bus I2C allumé, recherche
                ok = dac.i2c_enable()
                dac.scan_i2c(force=True)
                return self.send(200, {**dac.summary(read_kv(CONF)), "reboot": _DAC_REBOOT[0], "i2c_on": ok})
            if self.path == "/api/dac" and body.get("action") == "outputs":  # sorties séparées (analogique, optique)
                with LOCK:
                    conf = read_kv(CONF)
                    split = dac.BY_ID.get(conf.get("DAC_PROFILE", ""), {}).get("split", [])
                    want = body.get("outputs")
                    if not split:
                        return self.send(400, {"error": "cette carte n'a pas de sorties séparables"})
                    if not isinstance(want, list) or not want or any(o not in split for o in want):
                        return self.send(400, {"error": "au moins une sortie, parmi : " + ", ".join(dac.OUT_TXT.get(o, o) for o in split)})
                    val = "" if set(want) == set(split) else ",".join(o for o in split if o in want)
                    update_kv(CONF, {"DAC_OUTPUTS": val})
                    err = dac.set_outputs({**conf, "DAC_OUTPUTS": val})
                if err:
                    return self.send(500, {"error": " ; ".join(err)})
                return self.send(200, {**dac.summary(read_kv(CONF)), "reboot": _DAC_REBOOT[0]})
            if self.path == "/api/dac" and body.get("action") == "rate":     # fréquence de sortie (moteur, DAC, sources)
                try:
                    keys = set_rate(body.get("rate"))
                except RuntimeError as e:
                    return self.send(409, {"error": str(e)})
                return self.send(200, {**dac.summary(read_kv(CONF)), "reboot": _DAC_REBOOT[0], "conf": keys})
            if self.path == "/api/dac":                # carte son choisie : réglages, config.txt, moteur relancé
                with LOCK:
                    conf = read_kv(CONF)
                    if body.get("action") == "extra":    # cartes supplémentaires, en même temps que le DAC
                        ex = body.get("extras")
                        if not isinstance(ex, list) or not all(isinstance(e, dict) for e in ex):
                            return self.send(400, {"error": "extras : liste de {card, channels}"})
                        keys, reboot = dac.plan_extras(conf, ex), False
                    else:
                        keys, reboot = dac.plan(conf, body.get("profile"), body.get("card") or None, body.get("channels"))
                    update_kv(CONF, keys)
                    new = {**conf, **keys}
                    cfg = hardware.config_path()
                    if cfg:                              # overlays gardés pour le prochain démarrage (cartes déjà là)
                        dac.write_boot_block(cfg, [new.get("DAC_OVERLAY", ""), new.get("DAC_EXTRA_OVERLAY", "")],
                                             new.get("DAC_JACK") == "1")
                    dac.set_outputs(new)
                if reboot:
                    _DAC_REBOOT[0] = True
                if "RX_RATE" in keys:                    # la nouvelle carte ne joue pas à l'ancienne fréquence
                    restart_chain(new)
                else:
                    run("systemctl", "restart", ENGINE, timeout=30)
                    systemd.invalidate()
                return self.send(200, {"ok": True, "reboot": _DAC_REBOOT[0], "conf": keys})
            if self.path == "/api/service":            # moteur audio : marche, arrêt, redémarrage
                action = body.get("action")
                if action not in ("start", "stop", "restart"):
                    return self.send(400, {"error": "action inconnue"})
                run("systemctl", action, ENGINE, timeout=30)
                systemd.invalidate()
                return self.send(200, {"ok": True})
            if self.path == "/api/power":
                action = body.get("action")
                if action not in ("poweroff", "reboot"):
                    return self.send(400, {"error": "action inconnue"})
                DSPSTORE.flush()
                EQSTORE.flush()
                self.send(200, {"ok": True})
                return power_later(action)
            if self.path == "/api/wifi":
                return self.wifi_cmd(body)
            if self.path == "/api/backup/import":
                return self.send(200, {"ok": True, "report": backup.restore(sys.modules[__name__], body)})
            if self.path == "/api/backup/factory":     # réglages d'usine : confirmés, et mot de passe redonné
                if body.get("confirm") != "usine":
                    return self.send(400, {"error": "confirmation attendue (« confirm » : « usine »)"})
                if not self.password_again(body.get("current")):
                    return None
                return self.send(200, {"ok": True, "report": backup.factory(sys.modules[__name__])})
        except RuntimeError as e:
            return self.send(409, {"error": str(e)})
        except (ValueError, OSError) as e:
            return self.send(400, {"error": str(e)})
        except Exception as e:              # imprévu : dit à la page, au lieu d'une connexion coupée sans réponse
            print(f"{self.path} : {e!r}", flush=True)
            return self.send(500, {"error": f"erreur : {e}"})
        self.send(404, {"error": "inconnu"})

    def access(self, body):
        """Connexion, déconnexion, choix ou changement du mot de passe, page laissée ouverte."""
        if self.BEHIND:                     # tenus par le frontal, seul à écrire le fichier du mot de passe
            return self.send(404, {"error": "inconnu"})
        ip, tok, m = self.client_address[0], self.session_token(), auth.mode()
        ua = self.headers.get("User-Agent", "")
        if self.path == "/api/logout":
            auth.end_session(tok)
            return self.send(200, {"ok": True}, cookie="")

        def password_ok(pw):                # essais limités, comme la connexion
            w = auth.wait_for(ip)
            if w:
                self.send(429, {"error": f"trop d'essais : réessayez dans {w} s", "wait": w})
                return False
            if auth.check_password(pw):
                auth.succeeded(ip)
                return True
            auth.failed(ip)
            self.send(403, {"error": "mot de passe incorrect", "wait": auth.wait_for(ip)})
            return False

        if self.path == "/api/login":
            if m != "password":
                return self.send(409, {"error": "la page n'a pas de mot de passe", "auth": m})
            if not password_ok(body.get("password")):
                return None
            return self.send(200, {"ok": True}, cookie=auth.new_session(ua))
        action = body.get("action")
        if action == "logout_others":
            if m != "password" or not auth.session_ok(tok):
                return self.send(401, {"error": "mot de passe requis", "auth": m})
            return self.send(200, {"ok": True, "closed": auth.end_others(tok)})
        if action not in ("set", "open"):
            return self.send(400, {"error": "action inconnue"})
        if m == "password":                 # changement : session ouverte et mot de passe actuel redonné
            if not auth.session_ok(tok):
                return self.send(401, {"error": "mot de passe requis", "auth": m})
            if not password_ok(body.get("current")):
                return None
        try:
            if action == "set":
                return self.send(200, {"ok": True, "auth": "password"}, cookie=auth.set_password(body.get("password"), ua))
            auth.set_open()
            return self.send(200, {"ok": True, "auth": "open"}, cookie="")
        except ValueError as e:
            return self.send(400, {"error": str(e)})

    def password_again(self, given):
        """Action sensible : mot de passe de la page redonné (s'il y en a un). True si accepté, sinon réponse envoyée.
        Derrière le frontal, c'est lui qui l'a vérifié (en-tête X-AudioPiRx-Password, jamais venu du réseau)."""
        if auth.mode() != "password":
            return True
        if self.BEHIND:
            if self.headers.get("X-AudioPiRx-Password") == "ok":
                return True
            self.send(403, {"error": "mot de passe incorrect"})
            return False
        ip = self.client_address[0]
        if auth.wait_for(ip):
            self.send(429, {"error": "trop d'essais, réessayez plus tard"})
            return False
        if not auth.check_password(given):
            auth.failed(ip)
            self.send(403, {"error": "mot de passe incorrect"})
            return False
        auth.succeeded(ip)
        return True

    def wifi_cmd(self, body):
        """Wi-Fi : marche et arrêt, réseaux connus, connexion, pays, point d'accès de secours."""
        action = body.get("action")
        try:
            if not wifi.wifi_device():
                return self.send(409, {"error": "ce Pi n'a pas de Wi-Fi"})
            if action == "save":
                return self.send(200, wifi.save_network(body.get("ssid"), body.get("psk"), bool(body.get("hidden")),
                                                        bool(body.get("connect"))))
            if action == "connect":
                wifi.connect(str(body.get("uuid", "")))
                return self.send(202, {"ok": True})
            if action == "forget":
                return self.send(200, {"ok": True, "ssid": wifi.forget(str(body.get("uuid", "")))})
            if action == "country":
                wifi.set_country(body.get("country"))
                return self.send(200, {"ok": True})
            if action == "ap":
                wifi.save_ap(body)
                return self.send(200, {"ok": True})
            if action == "radio":                  # Wi-Fi allumé ou coupé (minutes : coupé pour un temps)
                on = body.get("on")
                if on not in (0, 1):
                    return self.send(400, {"error": "on : 0 ou 1"})
                try:
                    minutes = int(body.get("minutes") or 0)
                except (TypeError, ValueError, OverflowError):
                    return self.send(400, {"error": "minutes : nombre entier attendu"})
                wifi.set_radio(bool(on), minutes)
                return self.send(202, {"ok": True})
            if action in ("ap_up", "ap_down", "retry"):
                wifi.request(action)
                return self.send(202, {"ok": True})
        except KeyError:
            return self.send(404, {"error": "réseau inconnu"})
        except ValueError as e:
            return self.send(400, {"error": str(e)})
        except RuntimeError as e:
            return self.send(409, {"error": str(e)})
        return self.send(400, {"error": "action inconnue"})

    def plugin_upload(self):
        try:
            length = int(self.headers.get("Content-Length", 0) or 0)
        except ValueError:
            length = -1
        if not 0 < length <= plugins.MAX_ZIP:
            self.close_connection = True
            return self.send(413, {"error": f"archive vide ou trop grande ({plugins.MAX_ZIP >> 20} Mo max)"})
        data, left = [], length
        while left > 0:
            buf = self.rfile.read(min(left, 1 << 16))
            if not buf:
                break
            data.append(buf)
            left -= len(buf)
        if left:
            self.close_connection = True
            return self.send(400, {"error": "envoi interrompu"})
        if not url_install_allowed():
            return self.send(403, {"error": "installation hors catalogue interdite (onglet Plugins)"})
        try:                                # examinée seulement : installée après confirmation (empreinte)
            return self.send(200, {"ok": True, "inspect": plugins.inspect("zip", b"".join(data))})
        except ValueError as e:
            return self.send(400, {"error": str(e)})

    def plugin_cmd(self, body):
        """Plugins : installation (catalogue, adresse), activation, réglages, actions, désinstallation."""
        action, pid = body.get("action"), body.get("id")
        if self.plugin_api and action != "command":
            return self.send(403, {"error": "un plugin peut seulement déclencher les actions des autres plugins"})
        try:
            if action in ("inspect", "install") and (body.get("url") or body.get("sha256")):
                if not url_install_allowed():
                    return self.send(403, {"error": "installation hors catalogue interdite (onglet Plugins)"})
                if action == "inspect":     # 1. examinée : nom, droits, paquets, empreinte, montrés avant confirmation
                    return self.send(200, {"ok": True, "inspect": plugins.inspect("url", str(body.get("url")).strip())})
                if not body.get("sha256"):
                    return self.send(400, {"error": "examinez d'abord l'archive (action « inspect »)"})
                plugins.start_install("pending", str(body["sha256"]))     # 2. confirmée : ces octets-là
                return self.send(202, {"ok": True})
            if action == "install":
                plugins.start_install("catalog", pid, downgrade=body.get("downgrade") is True)
                return self.send(202, {"ok": True})
            if action == "url_policy":      # installation hors catalogue : permise ou non
                on = body.get("allow") is True
                if on and not self.password_again(body.get("current")):   # mot de passe, pas seulement une session
                    return None
                with LOCK:
                    update_kv(CONF, {"PLUGIN_URL_INSTALL": "1" if on else "0"})
                return self.send(200, {"ok": True, "url_install": on})
            if action in ("enable", "disable"):
                plugins.set_enabled(pid, action == "enable")
                return self.send(200, {"ok": True})
            if action == "restart":
                plugins.restart(pid)
                return self.send(200, {"ok": True})
            if action == "settings":
                return self.send(200, {"ok": True, "restarted": plugins.save_settings(pid, body.get("values"))})
            if action == "command":
                plugins.send_action(pid, body.get("command"))
                return self.send(200, {"ok": True})
            if action == "uninstall":
                return self.send(200, {"ok": True, "name": plugins.uninstall(pid)})
        except KeyError:
            return self.send(404, {"error": "plugin inconnu"})
        except RuntimeError as e:
            return self.send(409, {"error": str(e)})
        except (ValueError, OSError) as e:
            return self.send(400, {"error": str(e)})
        return self.send(400, {"error": "action inconnue"})


def sd_notify(msg):
    """Message à systemd (Type=notify, WatchdogSec) ; sans systemd : rien."""
    addr = os.environ.get("NOTIFY_SOCKET")
    if not addr:
        return
    if addr.startswith("@"):
        addr = "\0" + addr[1:]
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
            s.sendto(msg.encode(), addr)
    except OSError:
        pass


def watchdog(sock_path=""):
    """Chien de garde : la page se demande son propre état (par son socket local derrière le frontal) ; systemd la
    relance si elle ne répond plus."""
    sd_notify("READY=1")
    usec = int(os.environ.get("WATCHDOG_USEC", "0") or 0)
    every = max(2.0, usec / 3e6) if usec else 10.0
    while True:
        try:
            if sock_path:
                c = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                c.settimeout(5)
                c.connect(sock_path)
            else:
                c = socket.create_connection(("127.0.0.1", PORT), timeout=5)
            with c:
                c.sendall(b"GET /api/session HTTP/1.1\r\nHost: localhost\r\nX-AudioPiRx-Front: 1\r\n"
                          b"Connection: close\r\n\r\n")
                resp = b""
                while len(resp) < 4096:         # réponse lue jusqu'au bout : pas de connexion coupée côté serveur
                    b = c.recv(4096)
                    if not b:
                        break
                    resp += b
            if resp.startswith(b"HTTP/1.1 200"):
                sd_notify("WATCHDOG=1")
        except OSError:
            pass
        time.sleep(every)


if hasattr(socketserver, "UnixStreamServer"):        # pas sous Windows (essais) : page sur son port seulement
    class UnixHTTPServer(socketserver.ThreadingMixIn, socketserver.UnixStreamServer):
        daemon_threads = True

        def get_request(self):
            conn, _ = super().get_request()
            return conn, ("front", 0)


def unix_server(path):
    """Socket local de la page, ouvert au groupe du frontal seul (0660)."""
    try:
        os.unlink(path)
    except FileNotFoundError:
        pass
    old = os.umask(0o117)
    try:
        srv = UnixHTTPServer(path, H)
    finally:
        os.umask(old)
    try:
        import grp
        os.chown(path, -1, grp.getgrnam(FRONT_GROUP).gr_gid)
    except (ImportError, KeyError, PermissionError):
        pass                                # essais : même utilisateur que le frontal
    os.chmod(path, 0o660)
    return srv


def main():
    print(f"AudioPiRx, page web {VERSION} " + (f"derrière le frontal ({SOCK})" if SOCK else f"sur le port {PORT}"),
          flush=True)
    signal.signal(signal.SIGTERM, lambda *a: sys.exit(0))      # arrêt : réglages en cours enregistrés
    os.makedirs(RUN, mode=0o755, exist_ok=True)
    SIREN.quiet()                                               # sirène ou son maintenus avant un redémarrage de la page : relâchés
    restore_conf(CONF, DSP_SAVED, EQ_SAVED)
    try:
        if auth.migrate_env():
            print("Mot de passe de la page repris de AUDIOPIRX_WEB_PASSWORD", flush=True)
    except OSError as e:
        print("Accès :", e, flush=True)
    threading.stack_size(4 << 20)
    try:
        plugins.refresh_units()
    except Exception as e:                  # la page doit démarrer même si un plugin est abîmé
        print("Plugins :", e, flush=True)
    plugins.ON_CHANGE = dsp_sync
    try:
        dsp_sync()
    except Exception as e:
        print("Égaliseurs :", e, flush=True)
    threading.Thread(target=update_loop, daemon=True).start()
    try:
        wifi.ensure_conf()                  # point d'accès de secours : nom et mot de passe propres à ce Pi
    except Exception as e:
        print("Wi-Fi :", e, flush=True)
    if SOCK:
        H.BEHIND = True
        srv = unix_server(SOCK)
    else:
        ThreadingHTTPServer.daemon_threads = True
        srv = ThreadingHTTPServer((os.environ.get("AUDIOPIRX_WEB_BIND", "0.0.0.0"), PORT), H)
    threading.Thread(target=watchdog, args=(SOCK,), daemon=True).start()
    # Plugins qui ont changé d'identifiant : page ouverte, mise à jour finie (elle peut encore être annulée)
    threading.Thread(target=plugins.rename_later, args=(lambda: (update.job() or {}).get("state") == "running",), daemon=True).start()
    try:
        srv.serve_forever()
    finally:
        DSPSTORE.flush()
        EQSTORE.flush()


if __name__ == "__main__":
    main()
