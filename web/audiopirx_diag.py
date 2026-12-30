"""Rapport de diagnostic (onglet Système, « Télécharger le diagnostic ») : un fichier texte à joindre à une demande
d'aide. Versions, matériel, réglages, cartes son, services, journaux d'AudioPiRx et relevé du moteur.

Rien de privé : mots de passe, jetons, clés et noms de réseau Wi-Fi sont retirés des réglages ; adresses IP et MAC sont
masquées partout (journaux compris). Le fichier des accès à la page, celui du Wi-Fi et les réglages des plugins ne sont
pas lus. Bibliothèque standard seulement.
"""
import glob, json, os, re, subprocess, time

SECRET_KEY = re.compile(r"(PASS|TOKEN|SECRET|KEY|PSK|SSID|AUTH|COOKIE)", re.I)
REDACT = [
    (re.compile(r"\b(github_pat_|ghp_|gho_|ghs_)[A-Za-z0-9_]{10,}"), r"\1***"),
    (re.compile(r"(?i)\b(bearer|token|password|passwd|psk)([\"'=: ]+)[^\s\"',;]{4,}"), r"\1\2***"),
    (re.compile(r"\b(?:[0-9a-fA-F]{2}[:-]){5}[0-9a-fA-F]{2}\b"), "xx:xx:xx:xx:xx:xx"),
    (re.compile(r"\b(?!127\.0\.0\.1\b)(?:\d{1,3}\.){3}\d{1,3}\b"), "x.x.x.x"),
    (re.compile(r"(?i)\b(?:[0-9a-f]{1,4}:){7}[0-9a-f]{1,4}\b|(?<![\w:])(?:[0-9a-f]{1,4}:){1,6}:(?:[0-9a-f]{1,4}"
                r"(?::[0-9a-f]{1,4})*)?(?![\w:])"), "x::x"),         # IPv6 (pas les heures 01:35:41)
]
PLAIN_HOSTS = {"audiopirx", "raspberrypi", "localhost"}       # noms par défaut, gardés
UNITS = ["audiopirx-engine", "audiopirx-web", "audiopirx-vban", "audiopirx-sendspin", "audiopirx-sendspin2",
         "audiopirx-sendspin3", "audiopirx-snapcast",
         "audiopirx-airplay", "audiopirx-dlna", "audiopirx-bluetooth", "audiopirx-btagent", "audiopirx-wifi",
         "audiopirx-update"]


def redact(text, hostname=""):
    """Secrets, adresses IP et MAC masqués ; nom du Pi remplacé par « pi » s'il n'est pas un nom par défaut."""
    for rx, sub in REDACT:
        text = rx.sub(sub, text)
    if hostname and hostname.lower() not in PLAIN_HOSTS and len(hostname) >= 3:
        text = re.sub(r"(?i)\b" + re.escape(hostname) + r"\b", "pi", text)
    return text


def _run(*cmd, timeout=8):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=timeout)
        return (r.stdout + (("\n" + r.stderr) if r.returncode and r.stderr else "")).strip()
    except (OSError, subprocess.SubprocessError) as e:
        return f"({cmd[0]} : {e.__class__.__name__})"


def _read(path, limit=1 << 16):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read(limit)
    except OSError:
        return ""


def conf_clean(text):
    """Fichier KEY=VALEUR sans commentaires, valeurs secrètes remplacées par ***."""
    out = []
    for ln in text.splitlines():
        s = ln.strip()
        if not s or s.startswith("#"):
            continue
        k, eq, v = s.partition("=")
        out.append(f"{k}=***" if eq and SECRET_KEY.search(k) and v.strip('"\' ') else s)
    return "\n".join(out)


def _boot_block(path):
    txt = _read(path) if path else ""
    lines = [ln for ln in txt.splitlines() if re.match(r"\s*(dtoverlay|dtparam|\[)", ln) or "AudioPiRx" in ln]
    return "\n".join(lines)


def report(web):
    """Texte du rapport ; web : le module de la page (réglages, état, cartes son)."""
    t0 = time.time()
    parts = []

    def sec(title, body):
        body = body if isinstance(body, str) else json.dumps(body, ensure_ascii=False, indent=1, default=str)
        parts.append(f"===== {title} =====\n{(body or '(rien)').rstrip()}\n")

    def safe(title, fn):
        try:
            sec(title, fn())
        except Exception as e:                       # un morceau manquant ne doit pas priver du reste
            sec(title, f"(indisponible : {e.__class__.__name__} : {e})")

    conf = {}
    try:
        conf = web.read_kv(web.CONF)
    except Exception:
        pass
    sec("AudioPiRx", f"rapport du {time.strftime('%Y-%m-%d %H:%M:%S %z')}\npage {web.VERSION}, version {web.RELEASE}")
    safe("Versions installées (release.json)", lambda: _read(os.path.join(web.HERE, "release.json")) or "(absent)")

    def host():
        h = dict(web.host_info())
        h.pop("ip", None)
        h.pop("hostname", None)
        thr = h.get("throttled")
        if thr:
            h["throttled_txt"] = ", ".join(n for b, n in ((0, "sous-tension"), (1, "fréquence bridée"), (2, "bridé"),
                                                          (3, "température"), (16, "sous-tension depuis le démarrage"),
                                                          (18, "bridé depuis le démarrage"),
                                                          (19, "température depuis le démarrage")) if thr >> b & 1)
        return h
    safe("Raspberry Pi", host)
    safe("Réglages (/etc/default/audiopirx, secrets retirés)", lambda: conf_clean(_read(web.CONF)))
    safe("config.txt (overlays et paramètres)", lambda: _boot_block(web.hardware.config_path()))
    safe("Cartes son (/proc/asound/cards)", lambda: _read("/proc/asound/cards"))
    safe("aplay -l", lambda: _run("aplay", "-l"))

    def dac():
        d = web.dac.summary(conf)
        d.pop("profiles", None)
        d.pop("out_txt", None)
        return d
    safe("Carte son choisie et détection", dac)
    safe("Sorties ouvertes (hw_params)", web.dac_params)
    safe("Relevé du moteur", lambda: web.read_json(web.LEVEL, max_age=10) or "(pas de relevé récent : moteur arrêté ?)")

    def services():
        sv = web.systemd.show(UNITS, ["ActiveState", "SubState", "UnitFileState", "NRestarts", "Result",
                                      "ActiveEnterTimestamp"])
        return "\n".join(f"{u:22} " + " ".join(f"{k}={(sv.get(u + '.service') or sv.get(u) or {}).get(k, '')}"
                                               for k in ("ActiveState", "SubState", "UnitFileState", "NRestarts",
                                                         "Result")) for u in UNITS)
    safe("Services", services)

    def plugins():                                    # ni réglages (mots de passe possibles) ni jeton
        return [{"id": p.get("id"), "version": p.get("version"), "error": p.get("error"),
                 "service": {k: (p.get("service") or {}).get(k) for k in ("ActiveState", "SubState", "NRestarts")}}
                for p in web.plugins.listing().get("plugins") or []]
    safe("Plugins installés", plugins)
    for u in ("audiopirx-engine", "audiopirx-web", "audiopirx-vban", "audiopirx-sendspin", "audiopirx-sendspin2",
              "audiopirx-sendspin3", "audiopirx-update"):
        safe(f"Journal {u} (150 dernières lignes)",
             lambda u=u: _run("journalctl", "-u", u, "-n", "150", "--no-pager", "-o", "short-iso"))
    safe("Noyau : son, I2C, USB audio, alimentation",
         lambda: "\n".join(ln for ln in _run("dmesg", "--ctime").splitlines()
                           if re.search(r"snd|audio|i2c|pcm51|wm88|hifiberry|voltage|throttl|xrun", ln, re.I))[-6000:])
    safe("Mémoire et disque", lambda: _run("free", "-m") + "\n\n" + _run("df", "-h", "/", "/run", "/dev/shm"))
    safe("Tâches de mise à jour", lambda: "\n".join(f"{os.path.basename(p)} : {_read(p, 4000)}"
                                                     for p in sorted(glob.glob("/run/audiopirx-web/update-job.json"))))
    parts.append(f"(rapport fait en {time.time() - t0:.1f} s)\n")
    try:
        host = web.host_info().get("hostname") or ""
    except Exception:
        host = ""
    return redact("\n".join(parts), host)
