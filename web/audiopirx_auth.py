"""AudioPiRx : accès à la page web (mot de passe, sessions, essais limités), bibliothèque standard uniquement.

- Trois états : « unset » (premier démarrage : la page demande de choisir un mot de passe, ou de la laisser ouverte),
  « open » (page ouverte à tout le réseau local, choix fait explicitement) et « password ».
- Mot de passe jamais gardé en clair : haché par scrypt (sel tiré au hasard) dans AUTH_FILE
  (/var/lib/audiopirx-page/web-auth.json), lisible par le frontal de la page (audiopirx_front.py) et root seuls.
- Sessions : jeton aléatoire dans un cookie HttpOnly, SameSite=Strict ; seule son empreinte SHA-256 est enregistrée
  (survit au redémarrage de la page et aux mises à jour). Valable 30 jours après la dernière visite.
- Essais limités : après 5 échecs depuis une adresse, attente de 30 s, doublée à chaque nouvel échec (15 min au plus) ;
  au-delà de 30 échecs par minute toutes adresses confondues, attente de 60 s pour tous.
- Les scripts (Home Assistant…) peuvent encore s'identifier par l'en-tête HTTP « Basic » (même mot de passe, mêmes
  limites).

Ligne de commande (root) :
  audiopirx_auth.py --migrate     mot de passe AUDIOPIRX_WEB_PASSWORD de l'ancienne unité systemd repris s'il n'y en
                                  a pas encore (install.sh, avant de remplacer l'unité)
  audiopirx_auth.py --reset       retour à l'état « unset » : la page redemande un mot de passe (mot de passe oublié)
"""
import hashlib, hmac, json, os, secrets, sys, threading, time

AUTH_FILE = os.environ.get("AUDIOPIRX_AUTH", "/var/lib/audiopirx-page/web-auth.json")
COOKIE = "apx_session"
SESSION_S = 30 * 86400
MIN_LEN, MAX_LEN = 8, 128
SCRYPT = {"n": 1 << 14, "r": 8, "p": 1}            # ≈ 0,1 s sur un Pi 3 ; 16 Mo de mémoire
FAIL_FREE, FAIL_WAIT, FAIL_MAX = 5, 30, 900
GLOBAL_PER_MIN, GLOBAL_WAIT = 30, 60

VIA_PLUGIN = "plugin "                              # devant l'adresse donnée par la page d'un plugin : comptée à part

_LOCK = threading.RLock()
_ST = None
_MT = None                                          # date du fichier lu : relu s'il change sous la page
_FAILS = {}                                         # adresse -> [échecs, bloquée jusqu'à]
_GLOBAL = []                                        # instants des derniers échecs, toutes adresses
_GLOBAL_UNTIL = [0.0]


def _durable_write(path, txt, mode=0o600):
    d = os.path.dirname(path)
    os.makedirs(d, mode=0o700, exist_ok=True)
    tmp = f"{path}.{os.getpid()}.tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | getattr(os, "O_NOFOLLOW", 0), mode)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write(txt)
        f.flush()
        os.fsync(f.fileno())
    st = os.stat(d)
    if hasattr(os, "geteuid") and os.geteuid() == 0 and st.st_uid != 0:
        os.chown(tmp, st.st_uid, st.st_gid)         # root (--reset, --migrate) chez le frontal : le fichier reste à lui
    os.replace(tmp, path)
    try:
        dfd = os.open(d, os.O_RDONLY)
        try:
            os.fsync(dfd)
        finally:
            os.close(dfd)
    except OSError:
        pass


def _mtime():
    try:
        return os.stat(AUTH_FILE).st_mtime_ns
    except OSError:
        return None


def _load():
    """État de l'accès ; relu si le fichier a changé sous la page (audiopirx_auth.py --reset, --migrate)."""
    global _ST, _MT
    mt = _mtime()
    if _ST is None or (mt is not None and mt != _MT):
        _ST, _MT = None, mt
        st = None
        for p in (AUTH_FILE, AUTH_FILE + ".bak"):
            try:
                with open(p, encoding="utf-8") as f:
                    st = json.load(f)
                if isinstance(st, dict) and st.get("mode") in ("unset", "open", "password"):
                    break
            except (OSError, ValueError):
                pass
            st = None
        _ST = st or {"mode": "unset"}
        _ST.setdefault("sessions", {})
    return _ST


def _save():
    global _MT
    txt = json.dumps(_ST, indent=1)
    _durable_write(AUTH_FILE, txt)
    _durable_write(AUTH_FILE + ".bak", txt)
    _MT = _mtime()


def _digest(pw, salt, p=SCRYPT):
    return hashlib.scrypt(pw.encode(), salt=bytes.fromhex(salt), n=p["n"], r=p["r"], p=p["p"],
                          maxmem=64 << 20, dklen=32).hex()


def _tok_id(token):
    return hashlib.sha256(token.encode()).hexdigest()


def mode():
    with _LOCK:
        return _load()["mode"]


def check_password(pw):
    with _LOCK:
        st = _load()
        if st["mode"] != "password" or not isinstance(pw, str) or len(pw) > MAX_LEN:
            return False
        salt, ref, params = st.get("salt", ""), st.get("hash", ""), st.get("scrypt", SCRYPT)
    try:
        return hmac.compare_digest(_digest(pw, salt, params), ref)
    except (ValueError, TypeError):
        return False


def stamp():
    """Change avec le mot de passe : une identification gardée en mémoire ne lui survit pas."""
    with _LOCK:
        return str(_load().get("hash", ""))


def valid_new(pw):
    if not isinstance(pw, str) or not MIN_LEN <= len(pw) <= MAX_LEN:
        raise ValueError(f"mot de passe de {MIN_LEN} à {MAX_LEN} caractères")
    if pw.strip() != pw:
        raise ValueError("pas d'espace au début ni à la fin du mot de passe")
    return pw


def set_password(pw, ua=""):
    """Nouveau mot de passe : toutes les sessions sont fermées ; renvoie une session pour l'appareil qui l'a choisi."""
    valid_new(pw)
    salt = secrets.token_hex(16)
    h = _digest(pw, salt)
    with _LOCK:
        st = _load()
        st.update(mode="password", salt=salt, hash=h, scrypt=dict(SCRYPT), changed=int(time.time()), sessions={})
        tok = _new_session_locked(ua)
        _save()
    return tok


def set_open():
    with _LOCK:
        st = _load()
        for k in ("salt", "hash", "scrypt"):
            st.pop(k, None)
        st.update(mode="open", changed=int(time.time()), sessions={})
        _save()


def reset():
    with _LOCK:
        _load()
        _ST.clear()
        _ST.update(mode="unset", sessions={})
        _save()


def _new_session_locked(ua):
    tok = secrets.token_urlsafe(32)
    now = int(time.time())
    ss = _ST["sessions"]
    for k in [k for k, v in ss.items() if now - v.get("seen", 0) > SESSION_S]:
        del ss[k]
    while len(ss) >= 50:                                # au plus 50 appareils : la plus ancienne part
        del ss[min(ss, key=lambda k: ss[k].get("seen", 0))]
    ss[_tok_id(tok)] = {"t": now, "seen": now, "ua": str(ua)[:120]}
    return tok


def new_session(ua=""):
    with _LOCK:
        tok = _new_session_locked(ua)
        _save()
    return tok


def session_ok(token):
    if not token or len(token) > 100:
        return False
    with _LOCK:
        st = _load()
        if st["mode"] != "password":
            return False
        s = st["sessions"].get(_tok_id(token))
        now = int(time.time())
        if not s or now - s.get("seen", 0) > SESSION_S:
            return False
        if now - s.get("seen", 0) > 86400:              # dernière visite enregistrée au plus une fois par jour
            s["seen"] = now
            _save()
        return True


def end_session(token):
    with _LOCK:
        if _load()["sessions"].pop(_tok_id(token or ""), None) is not None:
            _save()


def end_others(token):
    with _LOCK:
        ss = _load()["sessions"]
        keep = _tok_id(token or "")
        n = len(ss) - (keep in ss)
        for k in [k for k in ss if k != keep]:
            del ss[k]
        _save()
        return n


def summary(token=None):
    with _LOCK:
        st = _load()
        return {"mode": st["mode"], "sessions": len(st["sessions"]) if st["mode"] == "password" else 0,
                "changed": st.get("changed"), "logged": st["mode"] == "open" or session_ok(token)}


# ---------------------------------------------------------------- essais limités

def wait_for(ip):
    """Secondes à attendre avant un nouvel essai depuis cette adresse (0 : essai permis)."""
    now = time.monotonic()
    with _LOCK:
        w = max(0.0, _GLOBAL_UNTIL[0] - now)
        f = _FAILS.get(ip)
        if f and f[1] > now:
            w = max(w, f[1] - now)
        return int(w + 0.999)


def failed(ip):
    now = time.monotonic()
    with _LOCK:
        f = _FAILS.setdefault(ip, [0, 0.0])
        f[0] += 1
        if f[0] >= FAIL_FREE:
            f[1] = now + min(FAIL_MAX, FAIL_WAIT * 2 ** (f[0] - FAIL_FREE))
        _GLOBAL.append(now)
        while _GLOBAL and now - _GLOBAL[0] > 60:
            _GLOBAL.pop(0)
        if len(_GLOBAL) > GLOBAL_PER_MIN:
            _GLOBAL_UNTIL[0] = now + GLOBAL_WAIT
        if len(_FAILS) > 1000:
            _FAILS.clear()


def succeeded(ip):
    with _LOCK:
        _FAILS.pop(ip, None)


def _unit_password(unit="/etc/systemd/system/audiopirx-web.service"):
    """AUDIOPIRX_WEB_PASSWORD d'une ancienne unité systemd (fichier ou complément .d/*.conf), la dernière l'emporte."""
    import glob, shlex
    pw = ""
    for f in [unit] + sorted(glob.glob(unit + ".d/*.conf")):
        try:
            lines = open(f, encoding="utf-8").read().splitlines()
        except OSError:
            continue
        for line in lines:
            line = line.strip()
            if not line.startswith("Environment="):
                continue
            try:
                words = shlex.split(line[len("Environment="):])
            except ValueError:
                continue
            for w in words:
                if w.startswith("AUDIOPIRX_WEB_PASSWORD="):
                    pw = w.split("=", 1)[1]
    return pw


def migrate_env(from_unit=False):
    """Mot de passe d'une ancienne installation (variable AUDIOPIRX_WEB_PASSWORD, ou ancienne unité systemd) repris
    tant qu'aucun choix n'est fait ; renvoie True s'il a été repris."""
    pw = os.environ.get("AUDIOPIRX_WEB_PASSWORD", "") or (_unit_password() if from_unit else "")
    if not pw or mode() != "unset":
        return False
    try:
        set_password(pw, "migration")
    except ValueError:                                  # ancien mot de passe trop court : gardé quand même
        salt = secrets.token_hex(16)
        with _LOCK:
            _load().update(mode="password", salt=salt, hash=_digest(pw, salt), scrypt=dict(SCRYPT),
                           changed=int(time.time()), sessions={})
            _save()
    return True


if __name__ == "__main__":
    if sys.argv[1:] == ["--migrate"]:
        print("Mot de passe de la page repris de l'ancienne installation" if migrate_env(True) else "Accès à la page : inchangé")
    elif sys.argv[1:] == ["--reset"]:
        reset()
        print("Mot de passe de la page effacé : la page en demandera un nouveau à sa prochaine ouverture")
    else:
        print(__doc__)
        sys.exit(2)
