"""AudioPiRx : page web (port 80) et API, bibliothèque standard uniquement.

- Sources : état (moteur audio, source VBAN, services), marche / arrêt de chaque source, source imposée ou auto.
- Sortie : zones (sources jouées en même temps, chacune son volume) et matrice de sortie de 2 à 8 voies
  (entrée, bande, gain, retard, polarité de chaque voie du DAC), avec des modèles (stéréo, 2.1, 2 × 4 voies…).
- Égaliseurs : mêmes réglages et même API (/api/eq) qu'AudioPiTx ; en service tant que leur plugin est activé.
- Plugins : gestion reprise d'AudioPiTx (audiopirx_plugins.py), mêmes manifestes, même bibliothèque pour les
  plugins (audiopirx_plugin.py), mêmes droits (« api » : eq, plugins).

Réglages en cours dans /run/audiopirx-web (lus par le moteur en moins de 100 ms) ; enregistrés dans /etc/default
2 s après le dernier changement : tourner un bouton n'use pas la carte SD.
"""
import base64, hmac, json, math, os, re, signal, subprocess, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import audiopirx_plugins as plugins              # noqa: E402
import audiopirx_systemd as systemd              # noqa: E402
import audiopirx_update as update                # noqa: E402

VERSION = "0.2.0"
RELEASE = "0.2.0"                                # version du projet (étiquette GitHub), dans release.json
PORT = int(os.environ.get("AUDIOPIRX_WEB_PORT", "80"))
PASSWORD = os.environ.get("AUDIOPIRX_WEB_PASSWORD", "")
HERE = os.path.dirname(os.path.abspath(__file__))
RUN = os.environ.get("AUDIOPIRX_WEB_RUN", "/run/audiopirx-web")
CONF = os.environ.get("AUDIOPIRX_CONF", "/etc/default/audiopirx")
DSP_LIVE, DSP_SAVED = os.path.join(RUN, "dsp"), os.environ.get("AUDIOPIRX_DSP_SAVED", "/etc/default/audiopirx-dsp")
EQ_LIVE, EQ_SAVED = os.path.join(RUN, "eq"), os.environ.get("AUDIOPIRX_EQ_SAVED", "/etc/default/audiopirx-eq")
LEVEL = os.environ.get("AUDIOPIRX_LEVEL", "/dev/shm/audiopirx-level")
VBAN_STATUS = "/run/audiopirx-vban/status.json"
SENDSPIN_STATUS = "/dev/shm/audiopirx-sendspin.json"
SENDSPIN_CMD = os.path.join(RUN, "sendspin-cmd")     # appairage : lu par audiopirx-sendspin (sans droits)

EXTRA_HOSTS = {h.strip().lower().rstrip(".") for h in os.environ.get("AUDIOPIRX_WEB_HOSTS", "").split(",") if h.strip()}
HOST_SUFFIXES = ("", ".local", ".lan", ".home", ".home.arpa", ".internal", ".localdomain", ".box", ".fritz.box")
IP_HOST_RX = re.compile(r"^(\d{1,3}(\.\d{1,3}){3}|\[[0-9a-f:.]+(%[\w.-]+)?\])$")
SEC_HEADERS = (("X-Frame-Options", "DENY"), ("Content-Security-Policy", "frame-ancestors 'none'"),
               ("X-Content-Type-Options", "nosniff"), ("Referrer-Policy", "same-origin"))

# Sources : (nom affiché, drapeau de /etc/default/audiopirx, services, commande qui doit exister)
SOURCES = {
    "vban": ("VBAN", "VBAN_ENABLED", ["audiopirx-vban"], "/usr/local/bin/audiopirx-vban"),
    "snapcast": ("Snapcast", "SNAPCAST_ENABLED", ["audiopirx-snapcast"], "/usr/bin/snapclient"),
    "airplay": ("AirPlay", "AIRPLAY_ENABLED", ["audiopirx-airplay"], "/usr/bin/shairport-sync"),
    "dlna": ("DLNA / UPnP", "DLNA_ENABLED", ["audiopirx-dlna"], "/usr/bin/gmediarender"),
    "sendspin": ("Sendspin (Music Assistant)", "SENDSPIN_ENABLED", ["audiopirx-sendspin"],
                 "/opt/audiopirx-sendspin/venv/bin/python"),
    "bluetooth": ("Bluetooth", "BLUETOOTH_ENABLED", ["audiopirx-btagent", "audiopirx-bluetooth"], "/usr/bin/bluealsa-aplay"),
}
SERVICES = ["audiopirx-engine", "audiopirx-web"] + [u for s in SOURCES.values() for u in s[2]]

# Sortie : zones et matrice (mêmes clés que le moteur, engine/dsp.h). Clé JSON -> (clé du fichier, sorte, bornes ou
# choix, défaut) ; sortes : num, int, choice, flag, text
NZONES, NOUT = 4, 8
DSPDEF = {"zones": ("ZONES", "int", (1, NZONES), 1), "xo_slope": ("XO_SLOPE", "choice", ["12", "24", "48"], "24"),
          "preset": ("PRESET", "text", 24, "stereo")}
for _z in range(1, NZONES + 1):
    DSPDEF[f"zone{_z}_source"] = (f"ZONE{_z}_SOURCE", "choice", ["auto"] + list(SOURCES), "auto")
    DSPDEF[f"zone{_z}_volume_db"] = (f"ZONE{_z}_VOLUME_DB", "num", (-80, 0), 0.0)
    DSPDEF[f"zone{_z}_mix_source"] = (f"ZONE{_z}_MIX_SOURCE", "choice", ["none"] + list(SOURCES), "none")
    DSPDEF[f"zone{_z}_mix_a_db"] = (f"ZONE{_z}_MIX_A_DB", "num", (-80, 0), 0.0)
    DSPDEF[f"zone{_z}_mix_b_db"] = (f"ZONE{_z}_MIX_B_DB", "num", (-80, 0), 0.0)
    DSPDEF[f"zone{_z}_eq"] = (f"ZONE{_z}_EQ", "flag", None, 1)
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
EQ_FLAGS |= {"flt_on", "flt_bypass", "flt_slope"}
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
EQ_INTS = {"flt_type"}                           # valeurs entières (choix)
EQ_SERVER = {"eq_on", "geq_on", "flt_on", "fx_on"}   # écrits d'après les plugins, jamais pris d'une requête
DSP_KEYS = {"peq": ("eq_on", ["bypass", "gain"] + [k for k in EQ if re.match(r"b\d_", k)]),
            "geq10": ("geq_on", [k for k in EQ if k.startswith("geq_") and k != "geq_on"]),
            "filter": ("flt_on", [k for k in EQ if k.startswith("flt_") and k != "flt_on"]),
            "echo": ("fx_on", ["fx_bypass"] + [k for k in EQ if k.startswith(("echo_", "rev_"))])}


# ---------------------------------------------------------------- Fichiers

def read_file(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return None


def read_kv(path):
    out = {}
    for line in (read_file(path) or "").splitlines():
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip().strip('"').strip("'")
    return out


def write_atomic(path, txt, mode=0o644):
    tmp = f"{path}.{os.getpid()}.tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_NOFOLLOW", 0), mode)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write(txt)
    os.replace(tmp, path)


def update_kv(path, changes):
    """Change des clés d'un fichier KEY=VALUE en gardant ses commentaires ; clé absente : ajoutée à la fin."""
    lines, seen = (read_file(path) or "").splitlines(), set()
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
    except (TypeError, ValueError):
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

    def set(self, values):
        with self.lock:
            os.makedirs(os.path.dirname(self.live), exist_ok=True)
            write_atomic(self.live, self.text(values))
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
            if txt is not None and read_file(self.saved) != txt:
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
        if os.path.exists(path):
            kv = read_kv(path)
            return dsp_clean({k: kv[t[0]] for k, t in DSP_TABLE.items() if t[0] in kv})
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
        if os.path.exists(path):
            kv = read_kv(path)
            return eq_clean({k: kv[f] for k, (f, *_) in EQ.items() if f in kv})
    return eq_clean({})


DSPSTORE = Store(DSP_LIVE, DSP_SAVED, "# Sortie d'AudioPiRx (modifiée par la page web)\n", DSP_TABLE)
EQSTORE = Store(EQ_LIVE, EQ_SAVED, "# Égaliseurs d'AudioPiRx (modifiés par la page web)\n", EQ)
LOCK = threading.Lock()


def dsp_sync():
    """Égaliseur paramétrique (« dsp » : peq), 10 bandes (geq10), filtre résonant (filter), écho et réverbération
    (echo) en service tant qu'un plugin qui les déclare est activé ; plus aucun plugin installé : leurs réglages
    repartent par défaut."""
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
    return {"version": VERSION, "release": RELEASE, "update": update_hint(),
            "name": conf.get("RX_NAME", "AudioPiRx"), "host": os.uname().nodename,
            "engine": lv, "vban": read_json(VBAN_STATUS, max_age=5), "sources": sources,
            "sendspin": read_json(SENDSPIN_STATUS, max_age=5),
            "services": {u: svc.get(u, {}).get("ActiveState", "inactive") for u in SERVICES},
            "dsp": read_dsp(), "rate": conf.get("RX_RATE"), "dac": conf.get("DAC_OVERLAY"),
            "output": conf.get("RX_OUTPUT", "i2s"), "channels": int(clean_num(conf.get("RX_CHANNELS"), 1, NOUT, 2))}


def set_source_enabled(sid, on):
    label, flag, units, cmd = SOURCES[sid]
    if on and not os.path.exists(cmd):
        raise RuntimeError(f"{label} : logiciel non installé (relancer sudo ./install.sh)")
    update_kv(CONF, {flag: "1" if on else "0"})
    if sid == "bluetooth" and on:
        subprocess.run(["rfkill", "unblock", "bluetooth"], capture_output=True, timeout=10)
    subprocess.run(["systemctl", "enable" if on else "disable", "--now", *units], capture_output=True, timeout=30)
    systemd.invalidate()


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
    me = os.uname().nodename.lower()
    return any(h == me + s for s in HOST_SUFFIXES)


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "AudioPiRx"
    # Ce qu'un plugin peut faire avec son jeton (champ « api » de son plugin.json)
    PLUGIN_API = {("GET", "/api/eq"): "eq", ("POST", "/api/eq"): "eq",
                  ("GET", "/api/zones"): "zones", ("POST", "/api/zones"): "zones",
                  ("GET", "/api/plugins"): "plugins", ("POST", "/api/plugins"): "plugins"}

    def log_message(self, *a):
        pass

    def end_headers(self):
        for k, v in SEC_HEADERS:
            self.send_header(k, v)
        super().end_headers()

    def send(self, code, body, ctype="application/json"):
        data = body if isinstance(body, bytes) else json.dumps(body, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype + "; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(data)

    def auth_ok(self):
        if not PASSWORD:
            return True
        h = self.headers.get("Authorization", "")
        try:
            return h.startswith("Basic ") and hmac.compare_digest(
                base64.b64decode(h[6:]).decode().split(":", 1)[1].encode(), PASSWORD.encode())
        except Exception:
            return False

    def guard(self):
        self.plugin_api = None
        if not host_allowed(self.headers.get("Host")):
            self.close_connection = True
            self.send(421, {"error": "nom d'hôte non reconnu : ouvrir la page par l'adresse IP ou le nom du Pi"})
            return False
        tok = self.headers.get("X-AudioPiRx-Token")
        if tok:
            who = plugins.token_lookup(tok)
            need = self.PLUGIN_API.get((self.command, self.path.split("?", 1)[0]))
            if who and need in who[1]:
                self.plugin_api = who
                return True
            self.close_connection = True
            self.send(403, {"error": "jeton de plugin invalide, ou droit non déclaré dans son plugin.json (« api »)"})
            return False
        if self.auth_ok():
            return True
        self.send_response(401)
        self.send_header("WWW-Authenticate", 'Basic realm="AudioPiRx"')
        self.send_header("Content-Length", "0")
        self.end_headers()
        return False

    def body(self):
        try:
            n = int(self.headers.get("Content-Length", 0) or 0)
        except ValueError:
            n = -1
        if not 0 <= n <= 1 << 16:
            raise ValueError("requête trop grande")
        b = json.loads(self.rfile.read(n) or b"{}")
        if not isinstance(b, dict):
            raise ValueError("objet JSON attendu")
        return b

    def do_GET(self):
        if not self.guard():
            return
        path, _, qs = self.path.partition("?")
        query = dict(p.split("=", 1) for p in qs.split("&") if "=" in p)
        try:
            if path in ("/", "/index.html"):
                return self.send(200, read_file(os.path.join(HERE, "index.html")).encode(), "text/html")
            if path == "/api/status":
                return self.send(200, status())
            if path == "/api/auth":            # pages des plugins (web_guard) : mêmes noms et mot de passe
                if not host_allowed(self.headers.get("X-AudioPiRx-Host")):
                    return self.send(421, {"error": "nom d'hôte non reconnu"})
                return self.send(200, {"ok": True, "password": bool(PASSWORD)})
            if path == "/api/dsp":
                return self.send(200, read_dsp())
            if path == "/api/eq":
                return self.send(200, read_eq())
            if path == "/api/update":
                return self.send(200, update.summary())
            if path == "/api/level":          # vumètres de la console (Mixage) : relevé du moteur seul, léger
                return self.send(200, read_json(LEVEL, max_age=2.5) or {})
            if path == "/api/zones":
                d = read_dsp()
                return self.send(200, {k: v for k, v in d.items() if k in ZONE_KEYS or k == "zones"})
            if path == "/api/plugins":
                return self.send(200, plugins.listing_for_plugins() if self.plugin_api else plugins.listing())
            if path == "/api/console":
                return self.send(200, {k: plugins.running(k) for k in ("peq", "eq10", "filter", "echo")})
            if path == "/api/plugins/log":
                return self.send(200, {"log": plugins.log(query.get("id", ""))})
        except KeyError:
            return self.send(404, {"error": "inconnu"})
        except Exception as e:
            return self.send(500, {"error": str(e)})
        self.send(404, {"error": "inconnu"})

    def do_POST(self):
        if not self.guard():
            return
        if self.path == "/api/plugins/upload":
            return self.plugin_upload()
        try:
            body = self.body()
        except ValueError as e:
            self.close_connection = True
            return self.send(400, {"error": str(e)})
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
            if self.path == "/api/sendspin":
                cmd = body.get("cmd")
                if cmd not in ("pair", "cancel"):
                    return self.send(400, {"error": "cmd : pair ou cancel"})
                tmp = SENDSPIN_CMD + ".tmp"            # fichier nouveau à chaque demande (autre inode)
                with open(tmp, "w") as f:
                    f.write(cmd + "\n")
                os.chmod(tmp, 0o644)
                os.replace(tmp, SENDSPIN_CMD)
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
        except RuntimeError as e:
            return self.send(409, {"error": str(e)})
        except (ValueError, OSError) as e:
            return self.send(400, {"error": str(e)})
        self.send(404, {"error": "inconnu"})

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
        try:
            plugins.start_install("zip", b"".join(data))
        except (ValueError, RuntimeError) as e:
            return self.send(409 if isinstance(e, RuntimeError) else 400, {"error": str(e)})
        self.send(202, {"ok": True})

    def plugin_cmd(self, body):
        """Plugins : installation (catalogue, adresse), activation, réglages, actions, désinstallation."""
        action, pid = body.get("action"), body.get("id")
        if self.plugin_api and action != "command":
            return self.send(403, {"error": "un plugin peut seulement déclencher les actions des autres plugins"})
        try:
            if action == "install":
                if body.get("url"):
                    plugins.start_install("url", str(body["url"]).strip())
                else:
                    plugins.start_install("catalog", pid, downgrade=body.get("downgrade") is True)
                return self.send(202, {"ok": True})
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


def main():
    print(f"AudioPiRx, page web {VERSION} sur le port {PORT}", flush=True)
    signal.signal(signal.SIGTERM, lambda *a: sys.exit(0))      # arrêt : réglages en cours enregistrés
    os.makedirs(RUN, mode=0o755, exist_ok=True)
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
    ThreadingHTTPServer.daemon_threads = True
    srv = ThreadingHTTPServer(("0.0.0.0", PORT), H)
    try:
        srv.serve_forever()
    finally:
        DSPSTORE.flush()
        EQSTORE.flush()


if __name__ == "__main__":
    main()
