#!/usr/bin/env python3
"""Mises à jour d'AudioPiRx (repris d'AudioPiTx) : vérification de la dernière version publiée sur GitHub,
installation d'un clic et retour à la version d'avant.

La version du projet (RELEASE) peut être republiée sous le même numéro : la comparaison se fait donc composant par
composant (page web, moteur audio, VBAN, Sendspin, SDK et plugins fournis), d'après le manifeste release.json publié
avec chaque version et celui de l'installation (écrit par install.sh dans /opt/audiopirx-web).

Vérification : au plus une fois par jour (et sur demande), si UPDATE_CHECK=1 (/etc/default/audiopirx-update) ; seule
la requête vers GitHub part du Pi, sans rien d'autre que l'en-tête « User-Agent: AudioPiRx ». Dépôt privé : jeton GitHub
en lecture seule (UPDATE_TOKEN, même fichier, lisible par root seul), envoyé à GitHub seulement.
Installation : service systemd à part (audiopirx-update), qui survit au redémarrage de la page par install.sh ;
install.sh garde les sources installées (/var/lib/audiopirx/src/current) et les précédentes (…/previous).
Intégrité : chaque version publie son archive (audiopirx-TAG.tar.gz, faite par tools/release-assets.sh) et son
empreinte SHA-256 (SHA256SUMS), vérifiée avant install.sh ; avec une clé publique dans /etc/audiopirx/release-signers
(conf/release-signers du dépôt), SHA256SUMS doit aussi être signé (SHA256SUMS.sig, ssh-keygen -Y sign) : une version
non signée ou modifiée est refusée. Une version publiée avant les empreintes (archive de GitHub seule) s'installe
encore, sans vérification, tant qu'aucune clé n'est installée.

Ligne de commande :
  audiopirx_update.py --manifest DOSSIER [FICHIER]  manifeste des sources de DOSSIER (JSON)
  audiopirx_update.py --check-manifest       release.json du dépôt à jour ? (à lancer avant de publier)
  audiopirx_update.py --check                vérification immédiate (root)
  audiopirx_update.py --install | --rollback travail du service audiopirx-update (root)
Bibliothèque standard uniquement.
"""
import glob, hashlib, json, os, re, shutil, subprocess, sys, tarfile, tempfile, threading, time, urllib.error, urllib.parse
import urllib.request

REPO = os.environ.get("AUDIOPIRX_UPDATE_REPO", "AlexandreLuce/AudioPiRx")
API = os.environ.get("AUDIOPIRX_UPDATE_API", "https://api.github.com")
RAW = os.environ.get("AUDIOPIRX_UPDATE_RAW", "https://raw.githubusercontent.com")
HERE = os.path.dirname(os.path.abspath(__file__))
LOCAL = os.path.join(HERE, "release.json")            # manifeste de l'installation (install.sh)
CONF = os.environ.get("AUDIOPIRX_UPDATE_CONF", "/etc/default/audiopirx-update")
LIB = os.environ.get("AUDIOPIRX_UPDATE_LIB", "/var/lib/audiopirx")
STATE = os.path.join(LIB, "update.json")              # dernière vérification (gardée au redémarrage, 1 écriture / jour)
WORK = os.path.join(LIB, "update")                    # téléchargement et journal de l'installation
SRC = os.path.join(LIB, "src")                        # sources installées (current) et précédentes (previous)
JOB = os.path.join(os.environ.get("AUDIOPIRX_UPDATE_RUN", "/run/audiopirx-web"), "update-job.json")   # avancement
UNIT = "audiopirx-update"
PERIOD_S = 24 * 3600
UA = {"User-Agent": "AudioPiRx", "Accept": "application/vnd.github+json"}
MAX_TAR = 200 << 20
SIGNERS = os.environ.get("AUDIOPIRX_UPDATE_SIGNERS", "/etc/audiopirx/release-signers")   # clés publiques (ssh)
SIG_NS, SIG_ID = "audiopirx-release", "audiopirx"      # espace de noms et nom du signataire (ssh-keygen -Y)
SUMS = "SHA256SUMS"
WEB_PORT = int(os.environ.get("AUDIOPIRX_WEB_PORT", "80"))
HEALTH_S = 90                                          # après install.sh : la page et le moteur doivent tenir
HEALTH_STABLE_S = 15                                   #   tant de secondes d'affilée, avant HEALTH_S

LABELS = {"page": "page web", "engine": "moteur audio", "vban": "source VBAN", "sendspin": "lecteur Sendspin",
          "sdk": "SDK des plugins"}


# ---------------------------------------------------------------- manifeste

def _grep(path, rx):
    try:
        with open(path, encoding="utf-8") as f:
            m = re.search(rx, f.read(), re.M)
        return m.group(1) if m else None
    except OSError:
        return None


def manifest(root):
    """Versions des composants des sources de root : {"release", "repo", "components", "names"}."""
    j = lambda *p: os.path.join(root, *p)
    comps = {
        "page": _grep(j("web", "audiopirx_web.py"), r'^VERSION = "([^"]+)"'),
        "engine": _grep(j("engine", "audiopirx_engine.c"), r'^#define VERSION\s+"([^"]+)"'),
        "vban": _grep(j("vban", "audiopirx_vban.c"), r'^#define VERSION\s+"([^"]+)"'),
        "sendspin": _grep(j("sendspin", "audiopirx_sendspin.py"), r'^VERSION = "([^"]+)"'),
        "sdk": _grep(j("plugins", "sdk", "audiopirx_plugin.py"), r'^__version__ = "([^"]+)"'),
    }
    names = {k: LABELS[k] for k in comps}
    for pj in sorted(glob.glob(j("plugins", "*", "plugin.json"))):
        try:
            with open(pj, encoding="utf-8") as f:
                d = json.load(f)
            key = "plugin:" + d["id"]
            comps[key], names[key] = str(d["version"]), "plugin " + str(d.get("name") or d["id"])
        except (OSError, ValueError, KeyError):
            pass
    comps = {k: v for k, v in comps.items() if v}
    return {"format": 1, "release": _grep(j("web", "audiopirx_web.py"), r'^RELEASE = "([^"]+)"'), "repo": REPO,
            "components": comps, "names": {k: names[k] for k in comps}}


def vkey(v):
    """Version comparable : « 2.4.1 » -> (2, 4, 1, 0, …) ; les parties non numériques sont ignorées."""
    n = [int(x) for x in re.findall(r"\d+", str(v or ""))][:6]
    return tuple(n + [0] * (6 - len(n)))


def compare(local, remote):
    """Changements de local vers remote : [{"id", "name", "local", "remote", "kind": up|down|new}]."""
    lc, rc = (local or {}).get("components") or {}, (remote or {}).get("components") or {}
    names = {**((local or {}).get("names") or {}), **((remote or {}).get("names") or {})}
    out = []
    for k, rv in rc.items():
        lv = lc.get(k)
        kind = "new" if lv is None else "up" if vkey(rv) > vkey(lv) else "down" if vkey(rv) < vkey(lv) else None
        if kind:
            out.append({"id": k, "name": names.get(k, k), "local": lv, "remote": rv, "kind": kind})
    order = {"page": 0, "engine": 1}
    out.sort(key=lambda c: (c["id"].startswith("plugin:"), order.get(c["id"], 2), c["name"]))
    return out


def local_manifest():
    try:
        with open(LOCAL, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):                      # installation d'avant le manifeste : la page seule
        web = os.path.join(HERE, "audiopirx_web.py")
        return {"format": 1, "release": _grep(web, r'^RELEASE = "([^"]+)"'), "repo": REPO,
                "components": {"page": _grep(web, r'^VERSION = "([^"]+)"')}, "names": {"page": LABELS["page"]}}


# ---------------------------------------------------------------- réglage et état

def _conf():
    try:
        with open(CONF, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return ""


def enabled():
    m = re.search(r'^UPDATE_CHECK="?([01])"?', _conf(), re.M)
    return m is None or m.group(1) == "1"              # réglage par défaut : vérification activée


def token():
    """Jeton GitHub (dépôt privé), ou "" : jamais renvoyé à la page."""
    m = re.search(r'^UPDATE_TOKEN="?([A-Za-z0-9_]{0,255})"?[ \t]*$', _conf(), re.M)
    return m.group(1) if m else ""


def set_enabled(on):
    os.makedirs(os.path.dirname(CONF), exist_ok=True)
    _write(CONF, "# Mises à jour d'AudioPiRx (modifié par la page web) : vérification quotidienne sur GitHub\n"
                 f'UPDATE_CHECK="{1 if on else 0}"\n'
                 "# Dépôt privé : jeton GitHub en lecture seule (contenu du dépôt), envoyé à GitHub seulement\n"
                 f'UPDATE_TOKEN="{token()}"\n', mode=0o600)


def _write(path, text, mode=None):
    tmp = f"{path}.{os.getpid()}.{threading.get_ident()}.tmp"     # vérification du jour et bouton « Vérifier » à la fois
    with open(tmp, "w", encoding="utf-8") as f:
        if mode is not None and hasattr(os, "fchmod"):
            os.fchmod(f.fileno(), mode)
        f.write(text)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)
    _fsync_dir(os.path.dirname(path))


def _fsync_dir(d):
    """Le renommage lui-même est forcé sur la carte SD (sinon une coupure peut laisser l'ancien fichier, ou aucun)."""
    try:
        fd = os.open(d or ".", os.O_RDONLY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)
    except OSError:
        pass


def _headers(url):
    """En-têtes d'une demande : le jeton ne part que vers GitHub (ou le faux GitHub des essais)."""
    h = dict(UA)
    tok = token()
    if tok and url.startswith((API + "/", RAW + "/", "https://api.github.com/", "https://raw.githubusercontent.com/",
                               "https://codeload.github.com/")):
        h["Authorization"] = "Bearer " + tok
    return h


def read_state():
    try:
        with open(STATE, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def job():
    try:
        with open(JOB, encoding="utf-8") as f:
            j = json.load(f)
    except (OSError, ValueError):
        return None
    if j.get("state") == "running" and _unit_state() not in ("active", "activating"):
        j["state"], j["error"] = "error", j.get("error") or "installation interrompue"
    return j


def _unit_state():
    try:
        return subprocess.run(["systemctl", "is-active", UNIT], capture_output=True, text=True,
                              timeout=10).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return ""


def summary():
    """Ce que la page affiche : installation, dernière vérification, travail en cours, retour possible."""
    st, loc = read_state(), local_manifest()
    rem = st.get("remote")
    changes = compare(loc, rem) if rem else []
    newer = [c for c in changes if c["kind"] in ("up", "new")]
    release_up = bool(st.get("latest")) and vkey(st["latest"].get("release")) > vkey(loc.get("release"))
    prev = os.path.join(SRC, "previous")
    return {"enabled": enabled(), "token": bool(token()), "installed": loc, "checked": st.get("checked"), "error": st.get("error"),
            "latest": st.get("latest"), "changes": changes, "available": bool(newer) or release_up,
            "job": job(), "previous": manifest(prev) if os.path.isdir(prev) else None,
            "integrity": integrity((st.get("latest") or {}).get("assets") or {}), "signers": bool(signers()),
            "next_check": (st.get("checked") or 0) + PERIOD_S if enabled() else None}


# ---------------------------------------------------------------- vérification

def integrity(assets):
    """Vérification possible de la dernière version : signed (empreinte signée, clé installée), sha256, none ;
    refused : clé installée mais version sans empreinte signée (son installation sera refusée)."""
    if not (assets.get("archive") and assets.get("sums")):
        return "refused" if signers() else "none"
    if signers():
        return "signed" if assets.get("sig") else "refused"
    return "sha256"


def _get(url, timeout=20, limit=1 << 20):
    req = urllib.request.Request(url, headers=_headers(url))
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read(limit)


def check():
    """Interroge GitHub, enregistre et renvoie l'état. Ne lève pas d'exception."""
    st = {"checked": time.time()}
    try:
        try:
            rels = json.loads(_get(f"{API}/repos/{REPO}/releases?per_page=10"))
        except urllib.error.HTTPError as e:
            if e.code == 404:                          # dépôt privé : sans jeton, GitHub répond comme s'il n'existait pas
                raise RuntimeError("dépôt introuvable : dépôt privé, jeton GitHub à donner (UPDATE_TOKEN)" if not token()
                                   else "dépôt introuvable avec ce jeton (droit « Contents » en lecture ?)")
            raise
        rel = next((r for r in rels if not r.get("draft")), None)
        if not rel:
            raise RuntimeError("aucune version publiée")
        tag = rel["tag_name"]
        if not re.match(r"^[\w.+-]{1,40}$", tag):
            raise RuntimeError("nom de version inattendu")
        try:
            remote = json.loads(_get(f"{RAW}/{REPO}/{tag}/release.json"))
        except urllib.error.HTTPError as e:
            if e.code != 404:
                raise
            remote = None                              # version publiée avant le manifeste
        st["latest"] = {"tag": tag, "name": rel.get("name") or tag, "url": rel.get("html_url"),
                        "published": rel.get("published_at"), "prerelease": bool(rel.get("prerelease")),
                        "body": (rel.get("body") or "")[:6000], "tarball": rel.get("tarball_url"),
                        "assets": _assets(rel, tag),
                        "release": (remote or {}).get("release") or tag.lstrip("v")}
        st["remote"] = remote
    except (OSError, ValueError, KeyError, RuntimeError, urllib.error.URLError) as e:
        old = read_state()                             # on garde la dernière réponse connue
        st.update({k: old[k] for k in ("latest", "remote") if k in old})
        st["error"] = _err(e)
    os.makedirs(LIB, exist_ok=True)
    _write(STATE, json.dumps(st, ensure_ascii=False))
    return st


def _assets(rel, tag):
    """Fichiers joints utiles à la vérification : archive, empreintes, signature ({rôle: {name, url, size}})."""
    want = {"archive": f"audiopirx-{tag}.tar.gz", "sums": SUMS, "sig": SUMS + ".sig"}
    out = {}
    for a in rel.get("assets") or []:
        for role, name in want.items():
            if a.get("name") == name and str(a.get("url") or "").startswith(("https://", API)):
                out[role] = {"name": name, "url": a["url"], "size": a.get("size")}
    return out


class _Redirect(urllib.request.HTTPRedirectHandler):
    """Fichier joint : GitHub renvoie vers un stockage signé ; le jeton ne suit pas hors de l'hôte demandé."""
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        new = super().redirect_request(req, fp, code, msg, headers, newurl)
        if new is not None and urllib.parse.urlsplit(newurl).netloc != urllib.parse.urlsplit(req.full_url).netloc:
            for h in ("Authorization", "Accept"):
                new.headers.pop(h, None)
                new.unredirected_hdrs.pop(h, None)
        return new


_OPENER = urllib.request.build_opener(_Redirect)


def _fetch(url, out=None, limit=1 << 20, asset=False, timeout=60):
    """Télécharge url (fichier joint de la version si asset) : octets renvoyés, ou écrits dans out ; SHA-256."""
    h = _headers(url)
    if asset:
        h["Accept"] = "application/octet-stream"
    size, sha, chunks = 0, hashlib.sha256(), []
    with _OPENER.open(urllib.request.Request(url, headers=h), timeout=timeout) as r:
        while True:
            b = r.read(1 << 16)
            if not b:
                break
            size += len(b)
            if size > limit:
                raise RuntimeError("fichier trop grand")
            sha.update(b)
            if out:
                out.write(b)
            else:
                chunks.append(b)
    return b"".join(chunks), size, sha.hexdigest()


def signers():
    """Clés publiques des signataires des versions (format allowed_signers de ssh), "" si aucune."""
    try:
        with open(SIGNERS, encoding="utf-8", errors="replace") as f:
            txt = f.read()
    except OSError:
        return ""
    return txt if any(ln.strip() and not ln.lstrip().startswith("#") for ln in txt.splitlines()) else ""


def verify_sig(data, sig):
    """Signature ssh (ssh-keygen -Y sign -n audiopirx-release) de data par une clé de SIGNERS : RuntimeError sinon."""
    with tempfile.TemporaryDirectory() as d:
        sp = os.path.join(d, "sums.sig")
        with open(sp, "wb") as f:
            f.write(sig)
        try:
            r = subprocess.run(["ssh-keygen", "-Y", "verify", "-f", SIGNERS, "-I", SIG_ID, "-n", SIG_NS, "-s", sp],
                               input=data, capture_output=True, timeout=30)
        except (OSError, subprocess.TimeoutExpired) as e:
            raise RuntimeError(f"signature non vérifiable (ssh-keygen : {e})") from None
    if r.returncode:
        raise RuntimeError("signature refusée : " + (r.stderr or r.stdout).decode(errors="replace").strip()[:200])


def sums_for(text, name):
    """Empreinte de name dans un fichier SHA256SUMS (« hex  nom »), None si absent."""
    for ln in text.splitlines():
        m = re.match(r"^([0-9a-f]{64}) [ *]?(\S+)$", ln.strip())
        if m and m.group(2) == name:
            return m.group(1)
    return None


def _err(e):
    if isinstance(e, urllib.error.HTTPError):
        return f"GitHub a répondu {e.code}" + (" (trop de demandes : réessayer dans une heure)" if e.code in (403, 429)
                                               else "")
    if isinstance(e, urllib.error.URLError):
        return f"GitHub injoignable ({e.reason})"
    return str(e) or e.__class__.__name__


def due():
    return enabled() and time.time() - (read_state().get("checked") or 0) >= PERIOD_S


# ---------------------------------------------------------------- installation (service audiopirx-update)

def start(action):
    """Lance l'installation (« install ») ou le retour en arrière (« rollback ») dans un service à part."""
    if _unit_state() in ("active", "activating"):
        raise RuntimeError("une installation est déjà en cours")
    if action == "install":
        latest = read_state().get("latest") or {}
        if not latest.get("tarball") and not (latest.get("assets") or {}).get("archive"):
            raise RuntimeError("aucune version à installer : vérifier d'abord")
    elif not os.path.isfile(os.path.join(SRC, "previous", "install.sh")):
        raise RuntimeError("pas de version précédente gardée sur ce Pi")
    os.makedirs(os.path.dirname(JOB), exist_ok=True)
    _write(JOB, json.dumps({"state": "running", "action": action, "step": "démarrage", "started": time.time()}))
    subprocess.run(["systemctl", "reset-failed", UNIT], capture_output=True, timeout=10)
    env = [f"--setenv={k}={os.environ[k]}" for k in ("AUDIOPIRX_UPDATE_API", "AUDIOPIRX_UPDATE_RAW",
                                                     "AUDIOPIRX_UPDATE_SIGNERS") if k in os.environ]
    r = subprocess.run(["systemd-run", "--unit=" + UNIT, "--collect", "--quiet", "--description",
                        "AudioPiRx : mise à jour", *env, "/usr/bin/python3", os.path.abspath(__file__), "--" + action],
                       capture_output=True, text=True, timeout=20)
    if r.returncode:
        _write(JOB, json.dumps({"state": "error", "action": action, "error": r.stderr.strip()[:300]}))
        raise RuntimeError("lancement impossible : " + (r.stderr.strip() or "systemd-run"))


class Job:
    def __init__(self, action):
        self.j = {"state": "running", "action": action, "step": "", "started": time.time()}
        os.makedirs(WORK, exist_ok=True)
        self.log = open(os.path.join(WORK, "install.log"), "w", encoding="utf-8")

    def step(self, msg):
        self.j["step"] = msg
        self.say(msg)
        self._save()

    def say(self, line):
        self.log.write(line.rstrip("\n") + "\n")
        self.log.flush()

    def _save(self):
        try:
            with open(self.log.name, encoding="utf-8", errors="replace") as f:
                self.j["log"] = f.read()[-4000:]
        except OSError:
            pass
        _write(JOB, json.dumps(self.j, ensure_ascii=False))

    def end(self, error=None, **extra):
        self.j.update(state="error" if error else "ok", error=error, finished=time.time(), **extra)
        if error:
            self.say("ERREUR : " + error)
        self._save()


def _safe_extract(tar_path, dest):
    with tarfile.open(tar_path) as t:
        try:
            t.extractall(dest, filter="data")         # pas de chemin absolu, de remontée ni de lien sortant
        except TypeError:                             # Python sans filtre (< 3.12) : vérification à la main
            for m in t.getmembers():
                p = os.path.realpath(os.path.join(dest, m.name))
                if not p.startswith(os.path.realpath(dest) + os.sep) or m.isdev() or m.issym() or m.islnk():
                    raise RuntimeError("archive refusée : " + m.name)
            t.extractall(dest)


def _run_install(jb, root):
    jb.step("installation (install.sh) : compilation du moteur, services, page web…")
    p = subprocess.Popen(["/bin/bash", "install.sh"], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, errors="replace", env={**os.environ, "DEBIAN_FRONTEND": "noninteractive"})
    n = 0
    for line in p.stdout:
        jb.say(line)
        n += 1
        if n % 10 == 0:
            jb._save()
    return p.wait()


def do_install():
    jb = Job("install")
    latest = read_state().get("latest") or {}
    try:
        shutil.rmtree(os.path.join(WORK, "new"), ignore_errors=True)
        tgz = os.path.join(WORK, "release.tar.gz")
        jb.step(f"téléchargement de {latest.get('name') or latest.get('tag')}")
        size, digest = fetch_verified(latest, tgz, jb.say)
        jb.say(f"{size / 1e6:.1f} Mo reçus" + (f", SHA-256 {digest}" if digest else ""))
        jb.step("décompression")
        new = os.path.join(WORK, "new")
        os.makedirs(new)
        _safe_extract(tgz, new)
        os.unlink(tgz)
        tops = [d for d in glob.glob(os.path.join(new, "*", "install.sh"))] or glob.glob(os.path.join(new, "install.sh"))
        if len(tops) != 1:
            raise RuntimeError("archive inattendue : install.sh introuvable")
        root = os.path.dirname(tops[0])
        got = manifest(root)
        jb.say("version reçue : " + ", ".join(f"{k} {v}" for k, v in got["components"].items()
                                              if not k.startswith("plugin:")))
        cur = os.path.join(SRC, "current")
        before = manifest(cur) if os.path.isfile(os.path.join(cur, "install.sh")) else None
        rc = _run_install(jb, root)
        shutil.rmtree(new, ignore_errors=True)          # install.sh en a gardé une copie (src/current)
        if rc:                                          # arrêt en cours de route : la version d'avant est encore
            if before and manifest(cur) == before:      # dans current, réinstallée telle quelle
                jb.step("install.sh a échoué : réinstallation de la version d'avant")
                rc2 = _run_install(jb, cur)
                why = "" if rc2 == 0 and healthy(jb.say) else " (son retour a échoué aussi : voir le journal)"
                return jb.end(f"install.sh a échoué (code {rc}) : version d'avant réinstallée{why}", rolled_back=True)
            return jb.end(f"install.sh a échoué (code {rc}) : voir le journal ; « Réinstaller la version "
                          f"précédente » revient à la version d'avant")
        jb.step("vérification : la page et le moteur démarrent")
        if not healthy(jb.say):
            prev = os.path.join(SRC, "previous")
            if not (before and os.path.isfile(os.path.join(prev, "install.sh"))):
                return jb.end("la nouvelle version ne démarre pas (voir le journal) ; pas de version d'avant gardée")
            jb.step("la nouvelle version ne démarre pas : réinstallation de la version d'avant")
            rc2 = _run_install(jb, prev)
            why = "" if rc2 == 0 and healthy(jb.say) else " (son retour a échoué aussi : voir le journal)"
            return jb.end(f"la nouvelle version ne démarre pas : version d'avant réinstallée{why}", rolled_back=True)
        jb.end(None, installed=got)
    except Exception as e:                              # tout est rapporté à la page
        jb.end(_err(e))


def _active(unit):
    try:
        return subprocess.run(["systemctl", "is-active", unit], capture_output=True, text=True,
                              timeout=10).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return ""


def _restarts(unit):
    try:
        return subprocess.run(["systemctl", "show", "-p", "NRestarts", "--value", unit], capture_output=True,
                              text=True, timeout=10).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return ""


def _page_answers():
    try:
        with urllib.request.urlopen(f"http://127.0.0.1:{WEB_PORT}/api/session", timeout=5) as r:
            return r.status == 200
    except (OSError, ValueError):
        return False


def healthy(say=print, limit=None):
    """La page répond et le moteur tourne sans être relancé, HEALTH_STABLE_S d'affilée, avant HEALTH_S secondes. Un moteur sans
    DAC est en marche (il attend la carte) : seul un moteur qui s'arrête ou se relance en boucle compte."""
    end, ok_since, n0 = time.monotonic() + (limit or HEALTH_S), None, _restarts("audiopirx-engine.service")
    why = "page et moteur pas encore prêts"
    while time.monotonic() < end:
        eng, web = _active("audiopirx-engine"), _active("audiopirx-web")
        n = _restarts("audiopirx-engine.service")
        if eng == "active" and web == "active" and n == n0 and _page_answers():
            ok_since = ok_since or time.monotonic()
            if time.monotonic() - ok_since >= HEALTH_STABLE_S:
                say("page et moteur en marche")
                return True
        else:
            why = (f"moteur : {eng or '?'}" + (f", relancé (NRestarts {n})" if n != n0 else "")
                   + f" ; page : {web or '?'}" + ("" if web != "active" or _page_answers() else ", ne répond pas"))
            ok_since, n0 = None, n
        time.sleep(1)
    say("ÉCHEC du démarrage : " + why)
    return False


def fetch_verified(latest, path, say=print):
    """Archive de la version dans path, vérifiée : (taille, empreinte) ; RuntimeError si elle ne l'est pas.
    Empreinte publiée : obligatoire si elle existe (et signée si des clés sont installées). Version d'avant les
    empreintes : archive de GitHub, acceptée seulement sans clé installée."""
    assets, keys = latest.get("assets") or {}, signers()
    arc, sums = assets.get("archive"), assets.get("sums")
    if not (arc and sums):
        if keys:
            raise RuntimeError("version sans empreinte signée : installation refusée (clé de signature installée)")
        url = latest.get("tarball") or ""
        if not url.startswith(("https://", API)):
            raise RuntimeError("adresse de téléchargement refusée")
        say("archive de GitHub sans empreinte publiée (version ancienne) : intégrité non vérifiée")
        with open(path, "wb") as f:
            _, size, _ = _fetch(url, f, MAX_TAR)
        return size, None
    text = _fetch(sums["url"], limit=1 << 16, asset=True)[0]
    if keys:
        if not assets.get("sig"):
            raise RuntimeError(f"{SUMS} non signé : installation refusée (clé de signature installée)")
        verify_sig(text, _fetch(assets["sig"]["url"], limit=1 << 16, asset=True)[0])
        say(f"signature de {SUMS} vérifiée")
    want = sums_for(text.decode("utf-8", "replace"), arc["name"])
    if not want:
        raise RuntimeError(f"{arc['name']} absent de {SUMS}")
    with open(path, "wb") as f:
        _, size, got = _fetch(arc["url"], f, MAX_TAR, asset=True)
    if got != want:
        os.unlink(path)
        raise RuntimeError(f"archive refusée : empreinte SHA-256 {got[:16]}… au lieu de {want[:16]}… (téléchargement "
                           "abîmé ou archive modifiée)")
    say(f"empreinte SHA-256 vérifiée ({arc['name']})")
    return size, got


def do_rollback():
    jb = Job("rollback")
    try:
        prev = os.path.join(SRC, "previous")
        got = manifest(prev)
        jb.step("réinstallation de la version précédente : " + ", ".join(
            f"{LABELS.get(k, k)} {v}" for k, v in got["components"].items() if not k.startswith("plugin:")))
        rc = _run_install(jb, prev)
        if rc:
            return jb.end(f"install.sh a échoué (code {rc}) : voir le journal")
        jb.end(None, installed=got)
    except Exception as e:
        jb.end(_err(e))


def main():
    a = sys.argv[1:]
    if a[:1] == ["--manifest"] and len(a) in (2, 3):
        text = json.dumps(manifest(a[1]), ensure_ascii=False, indent=1) + "\n"
        if len(a) == 3:
            with open(a[2], "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
        else:
            sys.stdout.buffer.write(text.encode())
    elif a == ["--check-manifest"]:
        root = os.path.dirname(HERE)
        want = manifest(root)
        try:
            with open(os.path.join(root, "release.json"), encoding="utf-8") as f:
                have = json.load(f)
        except (OSError, ValueError):
            have = None
        if have != want:
            sys.exit("release.json n'est pas à jour : python3 web/audiopirx_update.py --manifest . release.json")
        print("release.json à jour")
    elif a == ["--check"]:
        print(json.dumps(check(), ensure_ascii=False, indent=1))
    elif a == ["--install"]:
        do_install()
    elif a == ["--rollback"]:
        do_rollback()
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
