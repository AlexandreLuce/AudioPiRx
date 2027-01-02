"""AudioPiRx : carte son (DAC) — cartes courantes, détection, choix depuis la page web (root).

- PROFILES : cartes I2S courantes (overlay du noyau), carte USB, sortie S/PDIF (optique, coaxiale), HDMI, prise
  casque du Pi ; pour chacune ses sorties (analogique, optique, coaxiale, HDMI) et son nombre de voies.
- detect() : cartes réellement présentes (/proc/asound), avec pour une carte USB ses formats, voies et fréquences
  (/proc/asound/cardN/stream0), son identifiant USB, et la présence d'une sortie numérique (commandes « IEC958 »
  du mélangeur, ou puce connue : PCM2704/2706… dont la sortie optique recopie la sortie analogique).
- scan_i2c() : carte I2S posée sur le connecteur mais pas encore déclarée (aucun overlay) : puces repérées sur le bus
  I2C (PCM512x en 0x4c / 0x4d, WM8804 en 0x3a / 0x3b, lecture seule), EEPROM d'une carte HAT ; suggest() en déduit
  la carte courante qui convient.
- plan() : /etc/default/audiopirx (RX_OUTPUT, DAC_OVERLAY, DAC_DEVICE, RX_CHANNELS, tampon d'une carte USB) et
  bloc du DAC dans config.txt (le même que celui d'install.sh) ; moteur relancé, ou redémarrage du Pi demandé si
  l'overlay a changé (il n'est lu qu'au démarrage).
- Carte à deux puces PCM5122 (0x4c) + WM8804 : overlay du WM8804 (hifiberry-digi, il fournit les horloges) et
  PCM5122 réveillé au démarrage du moteur (wake_pcm512x : sortie de veille, PLL sur BCK) : sorties analogique et
  optique ensemble. Ligne de commande (root, ExecStartPre du moteur) : audiopirx_dac.py --wake
- Sorties séparées (set_outputs, DAC_OUTPUTS) sur une carte qui le permet : PCM5122 en sourdine douce (registre 3),
  WM8804 dont l'émetteur S/PDIF lit son récepteur vide au lieu du flux I2S (« Tx Source ») ; les horloges I2S ne
  changent pas, le moteur continue. Carte USB PCM2704… : les deux sorties sont câblées ensemble, pas de séparation.
- Détection gardée en mémoire tant que la liste des cartes ne change pas ; bus I2C relu seulement sur demande.
- Cartes supplémentaires jouant en même temps que le DAC (plan_extras, DAC_EXTRA « dev:voies … », 3 au plus) : elles
  reçoivent les voies de la matrice qui suivent celles du DAC ; le moteur rattrape leur horloge et aligne leur latence.
  Une seule carte I2S en tout (un seul bus I2S sur le Pi) ; son overlay reste dans config.txt (DAC_EXTRA_OVERLAY).

Bibliothèque standard uniquement.
"""
import os, re, subprocess, sys, time

ASOUND = os.environ.get("AUDIOPIRX_ASOUND", "/proc/asound")
BEGIN = "# AudioPiRx : DAC (bloc géré par install.sh, ne pas modifier)"
END = "# AudioPiRx : fin du DAC"
BUILTIN = {"Loopback"}                           # jamais une sortie
I2C_DEV = os.environ.get("AUDIOPIRX_I2C", "/dev/i2c-1")
I2C_SYS = os.environ.get("AUDIOPIRX_I2C_SYS", "/sys/bus/i2c/devices")
HAT = os.environ.get("AUDIOPIRX_HAT", "/proc/device-tree/hat")
CONF = os.environ.get("AUDIOPIRX_CONF", "/etc/default/audiopirx")
ALSA_CONF = os.environ.get("AUDIOPIRX_ALSA_CONF", "/etc/alsa/conf.d/60-audiopirx.conf")
RATES = (44100, 48000, 96000)                    # fréquences de sortie proposées par la page (RX_RATE)
# Sous-voies du Loopback, une par source : le même ordre que dans audiopirx_engine.c
ALSA_SOURCES = ("vban", "snapcast", "airplay", "dlna", "bluetooth", "spotify", "sendspin", "test")
I2C_ADDRS = {0x4c: "pcm512x", 0x4d: "pcm512x", 0x3a: "wm8804", 0x3b: "wm8804"}
MAX_CH, MAX_EXTRA = 8, 3                         # voies de la matrice en tout ; cartes supplémentaires
OUT_TXT = {"analog": "analogique", "optical": "optique", "coaxial": "coaxiale", "hdmi": "HDMI"}

# kind : i2s (overlay), spdif (overlay, sortie numérique), usb, hdmi, jack ; card : nom ALSA attendu (indicatif :
# le nom réel est pris dans la détection quand la carte est là) ; channels : voies au plus
WM = [0x3a, 0x3b]                                # WM8804 (S/PDIF) : l'une des deux adresses
# i2c : puces que le modèle a sur le bus I2C, chacune par ses adresses possibles (comparé à la détection : un modèle
# qui attend d'autres puces que celles de la carte branchée est refusé, son overlay ne trouverait pas sa puce)
PROFILES = [
    {"id": "usb", "name": "Carte son USB", "kind": "usb", "overlay": "", "card": "", "outputs": ["analog"],
     "channels": 8, "note": "Voies, formats et sortie optique éventuelle lus sur la carte branchée"},
    {"id": "pcm5102", "name": "DAC I2S simple : PCM5102A, ES9023, HiFiBerry DAC, Pimoroni pHAT DAC…", "kind": "i2s",
     "overlay": "hifiberry-dac", "card": "sndrpihifiberry", "outputs": ["analog"], "channels": 2},
    {"id": "dacplus", "i2c": [[0x4d]], "name": "HiFiBerry DAC+ / DAC+ Pro / DAC2 Pro / Amp2, InnoMaker HiFi DAC (PCM5122)",
     "kind": "i2s", "overlay": "hifiberry-dacplus", "card": "sndrpihifiberry", "outputs": ["analog"], "channels": 2},
    {"id": "dacplushd", "name": "HiFiBerry DAC2 HD", "kind": "i2s", "overlay": "hifiberry-dacplushd",
     "card": "sndrpihifiberry", "outputs": ["analog"], "channels": 2},
    {"id": "dac8x", "name": "HiFiBerry DAC8x (8 voies, Raspberry Pi 5)", "kind": "i2s", "overlay": "hifiberry-dac8x",
     "card": "sndrpihifiberry", "outputs": ["analog"], "channels": 8, "pi5": True},
    {"id": "rpi-dacplus", "i2c": [[0x4c]], "name": "Raspberry Pi DAC+ / DAC Pro / DigiAMP+ (ex-IQaudio)", "kind": "i2s",
     "overlay": "iqaudio-dacplus", "card": "IQaudIODAC", "outputs": ["analog"], "channels": 2},
    {"id": "justboom-dac", "i2c": [[0x4d]], "name": "JustBoom DAC / Amp", "kind": "i2s", "overlay": "justboom-dac",
     "card": "sndrpijustboomd", "outputs": ["analog"], "channels": 2},
    {"id": "allo-boss", "i2c": [[0x4d]], "name": "Allo Boss / Mini Boss DAC", "kind": "i2s", "overlay": "allo-boss-dac-pcm512x-audio",
     "card": "BossDAC", "outputs": ["analog"], "channels": 2},
    {"id": "pcm5122-wm8804", "i2c": [[0x4c], WM], "name": "Carte I2S analogique + optique : PCM5122 (0x4c) et WM8804, les deux sorties ensemble",
     "kind": "spdif", "overlay": "hifiberry-digi", "card": "sndrpihifiberry", "outputs": ["analog", "optical"],
     "channels": 2, "pcm512x": "0x4c", "split": ["analog", "optical"],
     "note": "Le WM8804 (optique) fournit les horloges ; le PCM5122 (analogique) est réveillé à chaque démarrage du moteur"},
    {"id": "justboom-both", "i2c": [[0x4d], WM], "name": "JustBoom DAC + Digi : PCM5122 (0x4d) et WM8804, les deux sorties ensemble",
     "kind": "spdif", "overlay": "justboom-both", "card": "sndrpijustboomb", "outputs": ["analog", "optical", "coaxial"],
     "channels": 2},
    {"id": "hifiberry-digi", "i2c": [WM], "name": "HiFiBerry Digi / Digi+ (S/PDIF optique et coaxial)", "kind": "spdif",
     "overlay": "hifiberry-digi", "card": "sndrpihifiberry", "outputs": ["optical", "coaxial"], "channels": 2},
    {"id": "hifiberry-digi-pro", "i2c": [WM], "name": "HiFiBerry Digi+ Pro (S/PDIF optique et coaxial)", "kind": "spdif",
     "overlay": "hifiberry-digi-pro", "card": "sndrpihifiberry", "outputs": ["optical", "coaxial"], "channels": 2},
    {"id": "justboom-digi", "i2c": [WM], "name": "JustBoom Digi (S/PDIF optique et coaxial)", "kind": "spdif",
     "overlay": "justboom-digi", "card": "sndrpijustboomd", "outputs": ["optical", "coaxial"], "channels": 2},
    {"id": "allo-digione", "name": "Allo DigiOne (S/PDIF coaxial)", "kind": "spdif", "overlay": "allo-digione",
     "card": "sndallodigione", "outputs": ["coaxial"], "channels": 2},
    {"id": "hdmi", "name": "Sortie HDMI du Pi (ampli home-cinéma)", "kind": "hdmi", "overlay": "", "card": "vc4hdmi",
     "outputs": ["hdmi"], "channels": 8},
    {"id": "jack", "name": "Prise casque du Pi (qualité modeste, pour essayer)", "kind": "jack", "overlay": "",
     "card": "Headphones", "outputs": ["analog"], "channels": 2},
]
BY_ID = {p["id"]: p for p in PROFILES}
# Puces USB dont la sortie S/PDIF (souvent optique) recopie la sortie analogique : même son, 16 bits
USB_SPDIF = {"08bb:2704": "PCM2704", "08bb:2705": "PCM2705", "08bb:2706": "PCM2706", "08bb:2707": "PCM2707",
             "08bb:2906": "PCM2906", "08bb:29c6": "PCM2906C"}


def _read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def _usb_streams(n):
    """Formats, voies et fréquences de lecture d'une carte USB (stream0)."""
    txt = _read(f"{ASOUND}/card{n}/stream0")
    play = txt.split("Capture:")[0]
    fmts = sorted(set(re.findall(r"Format:\s*(\S+)", play)))
    chans = [int(c) for c in re.findall(r"Channels:\s*(\d+)", play)]
    rates = set()
    for r in re.findall(r"Rates:\s*([^\n]+)", play):
        rates.update(int(x) for x in re.findall(r"\d+", r) if int(x) >= 8000)
    return {"formats": fmts, "channels": max(chans) if chans else 2, "rates": sorted(rates),
            "span": "continuous" in play}         # « 8000 - 48000 (continuous) » : toutes celles entre les deux


_IEC = {}                                        # (index, id, nom long) -> commandes IEC958 présentes
_DET = {"key": None, "cards": None}
_I2C = {"chips": None, "done": False, "full": False}   # full : bus lu en entier (pas seulement les puces tenues)


def _has_iec958(n, key=None):
    if key is not None and key in _IEC:
        return _IEC[key]
    try:
        r = subprocess.run(["amixer", "-c", str(n), "scontrols"], capture_output=True, text=True, timeout=5)
        ok = "IEC958" in r.stdout
    except (OSError, subprocess.SubprocessError):
        return False
    if key is not None:
        _IEC[key] = ok
    return ok


def _usb_port(longname):
    """Port USB d'une carte (« usb-3f980000.usb-1.4 » -> « 1.4 ») : deux cartes identiques restent distinctes."""
    m = re.search(r" at usb-[^,]*?-(\d+(?:\.\d+)*),", longname + ",")
    return m.group(1) if m else ""


def detect(conf=None):
    """Cartes de lecture présentes : [{index, id, name, kind, outputs, channels, formats, rates, usbid, chip, port,
    fits}] ; gardées en mémoire tant que /proc/asound/cards et la carte choisie ne changent pas."""
    conf = conf or {}
    txt = _read(f"{ASOUND}/cards")
    key = (txt, conf.get("DAC_PROFILE", ""), ASOUND)
    if _DET["key"] != key:
        _DET["cards"], _DET["key"] = _detect(txt, conf), key
    return [dict(c) for c in _DET["cards"]]


def _detect(txt, conf):
    chosen = BY_ID.get(conf.get("DAC_PROFILE", ""))
    out = []
    for m in re.finditer(r"^\s*(\d+)\s+\[(\S+)\s*\]:\s*(\S+)\s+-\s+(.*)\n\s*(.*)$", txt, re.M):
        n, cid, drv, name, longname = int(m.group(1)), m.group(2), m.group(3), m.group(4).strip(), m.group(5).strip()
        if cid in BUILTIN or not os.path.exists(f"{ASOUND}/card{n}/pcm0p"):
            continue
        c = {"index": n, "id": cid, "name": name, "long": longname, "driver": drv, "outputs": ["analog"],
             "channels": 2, "formats": [], "rates": [], "usbid": "", "chip": "", "port": ""}
        ikey = (n, cid, longname)
        if drv == "USB-Audio":
            c["kind"] = "usb"
            c.update(_usb_streams(n))
            c["usbid"] = _read(f"{ASOUND}/card{n}/usbid").strip()
            c["chip"] = USB_SPDIF.get(c["usbid"], "")
            c["port"] = _usb_port(longname)
            if c["chip"] or _has_iec958(n, ikey):
                c["outputs"] = ["analog", "optical"]
        elif cid.startswith("vc4hdmi") or "hdmi" in drv.lower():
            c.update(kind="hdmi", outputs=["hdmi"], channels=8)
        elif cid == "Headphones" or drv.startswith("bcm2835"):
            c["kind"] = "jack"
        else:                                   # carte I2S : sorties d'après le modèle choisi, sinon d'après le pilote
            c["kind"] = "i2s"
            if chosen and chosen["card"] == cid and chosen["kind"] in ("i2s", "spdif"):
                c["kind"], c["outputs"] = chosen["kind"], list(chosen["outputs"])
            elif "wm8804" in (drv + name).lower() or "digi" in name.lower():
                c["kind"], c["outputs"] = "spdif", ["optical", "coaxial"]
            elif _has_iec958(n, ikey):
                c["outputs"] = ["analog", "optical"]
        c["fits"] = [p["id"] for p in PROFILES if p["kind"] == c["kind"] and (p["card"] == cid or p["kind"] == "usb")]
        out.append(c)
    return out


def i2c_mismatch(profile, chips):
    """Pourquoi ce modèle ne convient pas aux puces repérées sur le bus I2C (texte), ou None s'il convient ou qu'on ne
    peut pas le savoir : bus éteint ou pas lu en entier (sans /dev/i2c-1, seules les puces tenues par un pilote sont
    vues), aucune puce audio vue (carte sans I2C comme un PCM5102A)."""
    req = (BY_ID.get(profile) or {}).get("i2c")
    if not req or not chips or not _I2C.get("full"):
        return None
    seen = {c["addr"] for c in chips}
    missing = [r for r in req if not seen & set(r)]
    if not missing:
        return None
    def name(addrs):
        return "WM8804" if set(addrs) <= set(WM) else "PCM512x en " + " ou ".join(f"0x{a:02x}" for a in addrs)
    have = ", ".join(("WM8804" if c["addr"] in WM else f"PCM512x en 0x{c['addr']:02x}") for c in chips)
    sid, _ = suggest(chips)
    tip = f" : choisir « {BY_ID[sid]['name']} »" if sid and sid != profile else ""
    return (f"ce modèle attend {', '.join(name(r) for r in missing)} ; la carte branchée a {have}{tip}")


def card_of(device):
    m = re.search(r"CARD=([^,]+)", device or "")
    return m.group(1) if m else ""


# ---------------------------------------------------------------- carte I2S non déclarée : bus I2C, EEPROM

def _i2c_open():
    import fcntl
    fd = os.open(I2C_DEV, os.O_RDWR)
    return fd, fcntl


def _i2c_read(fd, fcntl, addr, reg):
    fcntl.ioctl(fd, 0x0703, addr)                   # I2C_SLAVE : refusé si un pilote du noyau tient l'adresse
    os.write(fd, bytes([reg]))
    return os.read(fd, 1)[0]


def scan_i2c(force=False):
    """Puces repérées, gardées en mémoire (une carte I2S ne se branche pas à chaud) ; force : bus relu."""
    if force or not _I2C["done"]:
        _I2C["chips"], _I2C["done"] = _scan_i2c(), True
        _I2C["full"] = os.path.exists(I2C_DEV) and _I2C["chips"] is not None
    return None if _I2C["chips"] is None else [dict(c) for c in _I2C["chips"]]


def _scan_i2c():
    """Puces audio sur le bus I2C du connecteur : [{addr, chip, bound}] ; None si le bus est éteint. Une puce déjà
    tenue par un pilote (overlay chargé) est lue dans /sys ; les autres sont seulement lues (jamais écrites)."""
    found = []
    for addr, chip in sorted(I2C_ADDRS.items()):
        d = f"{I2C_SYS}/1-{addr:04x}"
        if os.path.exists(f"{d}/driver"):
            name = _read(f"{d}/name").strip()
            found.append({"addr": addr, "chip": "wm8804" if "8804" in name else "pcm512x" if "pcm51" in name else name,
                          "bound": True})
    if not os.path.exists(I2C_DEV):
        return found or None
    try:
        fd, fcntl = _i2c_open()
    except (OSError, ImportError):
        return found or None
    try:
        for addr, chip in sorted(I2C_ADDRS.items()):
            if any(f["addr"] == addr for f in found):
                continue
            try:
                ids = (_i2c_read(fd, fcntl, addr, 0), _i2c_read(fd, fcntl, addr, 1))
            except OSError:
                continue
            if chip == "wm8804" and ids != (0x05, 0x88):
                continue                            # autre puce à cette adresse
            found.append({"addr": addr, "chip": chip, "bound": False})
    finally:
        os.close(fd)
    return found


def hat_eeprom():
    """Carte HAT avec EEPROM : {product, vendor} (le firmware charge alors souvent l'overlay seul)."""
    p = {k: _read(f"{HAT}/{k}").strip("\0 \n") for k in ("product", "vendor")}
    return p if p["product"] else None


def suggest(chips):
    """Carte courante qui convient aux puces repérées : (id du profil, explication) ou (None, explication)."""
    if not chips:
        return None, ""
    a = {f["addr"] for f in chips}
    wm, pcm4c, pcm4d = bool(a & {0x3a, 0x3b}), 0x4c in a, 0x4d in a
    if wm and pcm4c:
        return "pcm5122-wm8804", "PCM5122 en 0x4c et WM8804 : sorties analogique et optique ensemble"
    if wm and pcm4d:
        return "justboom-both", "PCM5122 en 0x4d et WM8804 (JustBoom DAC + Digi)"
    if wm:
        return "hifiberry-digi", "WM8804 seul : sortie numérique S/PDIF (HiFiBerry Digi, JustBoom Digi…)"
    if pcm4c:
        return "rpi-dacplus", "PCM512x en 0x4c (Raspberry Pi DAC+ / DAC Pro, IQaudio DAC+, InnoMaker…)"
    if pcm4d:
        return "dacplus", "PCM512x en 0x4d (HiFiBerry DAC+, JustBoom DAC, Allo Boss…)"
    return None, ""


def i2c_enable():
    """Bus I2C du connecteur allumé tout de suite (dtparam), pilote /dev/i2c-* chargé."""
    subprocess.run(["modprobe", "i2c-dev"], capture_output=True, timeout=20)
    if not os.path.exists(I2C_DEV):
        subprocess.run(["dtparam", "i2c_arm=on"], capture_output=True, timeout=20)
        time.sleep(0.5)
    return os.path.exists(I2C_DEV)


def wake_pcm512x(addr):
    """PCM512x d'une carte où il n'a pas de pilote (WM8804 maître des horloges) : sortie de veille, PLL sur BCK,
    absence de SCK ignorée ; il joue alors le flux I2S du bus. Renvoie son état (5 : lecture)."""
    i2c_enable()
    fd, fcntl = _i2c_open()
    try:
        fcntl.ioctl(fd, 0x0703, addr)
        for reg, val in ((0, 0x00), (2, 0x00), (13, 0x10), (37, 0x18)):   # page 0 ; marche ; PLL <- BCK ; SCK ignoré
            os.write(fd, bytes([reg, val]))
        time.sleep(0.3)
        return _i2c_read(fd, fcntl, addr, 118) & 0x0F
    finally:
        os.close(fd)


def pcm512x_state(addr):
    """État du PCM512x (registre 118 : 5 lecture, 8 veille faute d'horloges…) et sourdine ; None si illisible."""
    try:
        fd, fcntl = _i2c_open()
    except (OSError, ImportError):
        return None
    try:
        fcntl.ioctl(fd, 0x0703, addr)
        os.write(fd, bytes([0, 0]))
        return {"state": _i2c_read(fd, fcntl, addr, 118) & 0x0F, "muted": _i2c_read(fd, fcntl, addr, 3) & 0x11 == 0x11}
    except OSError:
        return None
    finally:
        os.close(fd)


def outputs_on(conf):
    """Sorties en service de la carte choisie (DAC_OUTPUTS vide : toutes)."""
    p = BY_ID.get(conf.get("DAC_PROFILE", ""), {})
    split = p.get("split", [])
    on = [o for o in (conf.get("DAC_OUTPUTS") or "").split(",") if o in split]
    return on or list(split)


def rate_txt(hz):
    return f"{hz / 1000:g} kHz".replace(".", ",")


def _tier(hz):
    """Tampon et période en trames : doublés au-dessus de 48 kHz, encore au-dessus de 96, pour garder la même durée."""
    return 1 if hz <= 48000 else 2 if hz <= 96000 else 4


def current_rate(conf):
    try:
        return int(conf.get("RX_RATE") or 48000)
    except ValueError:
        return 48000


def rate_refusal(conf, hz, extra=True):
    """Pourquoi cette fréquence ne convient pas aux cartes choisies, d'après ce qu'elles annoncent ; vide : elle convient
    (une carte I2S n'annonce rien : le moteur le dira en l'ouvrant)."""
    if conf.get("RX_OUTPUT") == "ac3" and hz > 48000:
        return "le Dolby Digital 5.1 s'arrête à 48 kHz"
    cards = {c["id"]: c for c in detect(conf)}
    ids = [(card_of(conf.get("DAC_DEVICE", "")), "la carte")]
    if extra:
        ids += [(e["card"], "la carte supplémentaire") for e in extras_of(conf)]
    for cid, what in ids:
        c = cards.get(cid)
        r = c["rates"] if c else []
        if r and hz not in r and not (c.get("span") and r[0] <= hz <= r[-1]):
            return (f"{what} « {c['name']} » ne joue pas à {rate_txt(hz)}"
                    + (" ; retirez-la d'abord" if what != "la carte" else ""))
    return ""


def rate_state(conf):
    """Fréquence réglée et choix possibles, chacun avec la raison d'un refus éventuel."""
    now = current_rate(conf)
    return {"now": now, "choices": [{"hz": hz, "why": rate_refusal(conf, hz)} for hz in sorted({*RATES, now})]}


def plan_rate(conf, hz):
    """Clés pour jouer à cette fréquence ; tampon et période gardent leur durée, sans descendre sous 384 et 128 à 48 kHz
    (en dessous, un Pi 3 ne tient pas sous charge). ValueError si une carte ne la joue pas."""
    if isinstance(hz, bool) or hz not in RATES:
        raise ValueError("fréquence au choix : " + ", ".join(rate_txt(r) for r in RATES))
    why = rate_refusal(conf, hz)
    if why:
        raise ValueError(why)
    keys, a, b = {"RX_RATE": str(hz)}, _tier(current_rate(conf)), _tier(hz)
    for k, low in (("RX_BUFSIZE", 384), ("RX_PERIOD", 128)):
        if a != b and (conf.get(k) or "").isdigit():
            n = int(conf[k]) * b // a
            keys[k] = str(max(low * b, n) if b < a else n)    # en montant : la durée choisie, même courte
    return keys


def alsa_conf(conf, cores=None):
    """/etc/alsa/conf.d/60-audiopirx.conf : sources converties à la fréquence du moteur par le Loopback.
    Convertisseur : libsamplerate (résidu 35 à 55 dB plus bas que speexrate, aigus gardés jusqu'à 18 kHz) sur un Pi à
    quatre cœurs, où il prend 18 % d'un cœur de Pi 3 vers 48 kHz, 33 % vers 96 ; speexrate sur un Pi à un cœur, ou s'il
    manque. VBAN 2/3 utilisent le sens inverse du Loopback. En AC-3, sortie optique encodée sur le Pi (plugin a52)."""
    hz, many = current_rate(conf), (cores or os.cpu_count() or 1) >= 4
    conv = '[ "samplerate_medium" "speexrate_medium" ]' if many else '"speexrate_medium"'
    out = [f"# Généré par AudioPiRx (RX_RATE={hz}) : ne pas modifier, réécrit par install.sh et par la page (onglet Sortie)"]
    for i, s in enumerate(ALSA_SOURCES):
        out.append(f"""pcm.audiopirx_{s} {{
    type plug
    slave {{ pcm "hw:Loopback,0,{i}"; rate {hz}; format S32_LE; channels 2 }}
    rate_converter {conv}
    hint {{ show on; description "AudioPiRx : source {s}" }}
}}""")
    for i, s in enumerate(("vban2", "vban3")):
        out.append(f"""pcm.audiopirx_{s} {{
    type plug
    slave {{ pcm "hw:Loopback,1,{i}"; rate {hz}; format S32_LE; channels 2 }}
    rate_converter {conv}
    hint {{ show on; description "AudioPiRx : source {s}" }}
}}""")
    if conf.get("RX_OUTPUT") == "ac3":            # voies : AvG AvD ArG ArD Centre Sub (LFE)
        out.append(f"""pcm.audiopirx_ac3 {{
    type a52
    card "{conf.get("SPDIF_CARD", "")}"
    rate {hz}
    channels 6
    bitrate 640
    hint {{ show on; description "AudioPiRx : S/PDIF en Dolby Digital 5.1" }}
}}""")
    return "\n".join(out) + "\n"


def set_outputs(conf):
    """Sorties séparées appliquées à la carte (root) : PCM5122 en sourdine douce ou non, émetteur S/PDIF du WM8804
    sur le flux I2S (AIF) ou sur son récepteur vide. Renvoie la liste des erreurs."""
    p = BY_ID.get(conf.get("DAC_PROFILE", ""), {})
    if not p.get("split"):                          # en carte supplémentaire : toutes ses sorties en service
        p = BY_ID.get(conf.get("DAC_EXTRA_PROFILE", ""), {})
        if not p.get("split"):
            return []
        conf = {**conf, "DAC_PROFILE": p["id"], "DAC_OUTPUTS": "", "SPDIF_CARD": p["card"],
                "DAC_PCM512X": conf.get("DAC_PCM512X") or p.get("pcm512x", "")}
    on, err = outputs_on(conf), []
    a = conf.get("DAC_PCM512X") or p.get("pcm512x", "")
    if a and "analog" in p["split"]:
        try:
            fd, fcntl = _i2c_open()
            try:
                fcntl.ioctl(fd, 0x0703, int(a, 16))
                os.write(fd, bytes([0, 0]))
                os.write(fd, bytes([3, 0x00 if "analog" in on else 0x11]))
            finally:
                os.close(fd)
        except (OSError, ImportError, ValueError) as e:
            err.append(f"analogique : {e}")
    card = conf.get("SPDIF_CARD") or p.get("card", "")
    if card and "optical" in p["split"]:
        try:
            r = subprocess.run(["amixer", "-q", "-c", card, "sset", "Tx Source", "AIF" if "optical" in on else "S/PDIF RX"],
                               capture_output=True, text=True, timeout=10)
            if r.returncode:
                err.append(f"optique : {(r.stderr or r.stdout).strip()[:120]}")
        except (OSError, subprocess.SubprocessError) as e:
            err.append(f"optique : {e}")
    return err


def summary(conf):
    """Réglage actuel, cartes présentes, cartes courantes, carte I2S repérée sur le bus I2C."""
    cards, chips = detect(conf), scan_i2c()
    cur = card_of(conf.get("DAC_DEVICE", ""))
    present = next((c for c in cards if c["id"] == cur), None)
    prof = conf.get("DAC_PROFILE") or _guess_profile(conf, present)
    p = BY_ID.get(prof, {})
    split = {}
    if p.get("split") and present:
        split = {"outputs": p["split"], "on": outputs_on(conf)}
        a = conf.get("DAC_PCM512X") or p.get("pcm512x", "")
        if a:
            split["analog"] = pcm512x_state(int(a, 16))
    ex, byid, first = [], {c["id"]: c for c in cards}, int(conf.get("RX_CHANNELS") or 2) + 1
    for e in extras_of(conf):
        c = byid.get(e["card"])
        ex.append({**e, "first": first, "present": bool(c), "name": c["name"] if c else e["card"],
                   "kind": c["kind"] if c else ""})
        first += e["channels"]
    return {"extras": ex, "total_channels": first - 1, "max_channels": MAX_CH,
            "split": split, "profile": prof, "output": conf.get("RX_OUTPUT", "i2s"), "device": conf.get("DAC_DEVICE", ""),
            "overlay": conf.get("DAC_OVERLAY", ""), "channels": conf.get("RX_CHANNELS", "2"), "card": cur,
            "present": bool(present), "current": present, "cards": cards, "rate": rate_state(conf),
            "profiles": [{**p, "unfit": i2c_mismatch(p["id"], chips)} for p in PROFILES], "out_txt": OUT_TXT,
            **_i2s_hint(cards)}


def _i2s_hint(cards):
    chips = scan_i2c()
    sid, why = suggest(chips)
    return {"i2c": None if chips is None else [{**c, "addr": f"0x{c['addr']:02x}"} for c in chips],
            "hat": hat_eeprom(), "suggest": sid, "suggest_why": why}


def _guess_profile(conf, present):
    ov = conf.get("DAC_OVERLAY", "")
    if ov:
        return next((p["id"] for p in PROFILES if p["overlay"] == ov), "")
    if present:
        return {"usb": "usb", "hdmi": "hdmi", "jack": "jack"}.get(present["kind"], "")
    return ""


def plan(conf, profile, card=None, channels=None):
    """Clés de /etc/default/audiopirx pour ce choix, et ce qu'il faut pour l'appliquer (moteur relancé ou
    redémarrage). ValueError si le choix n'est pas possible."""
    p = BY_ID.get(profile)
    if not p:
        raise ValueError("carte inconnue")
    if p["kind"] in ("i2s", "spdif"):
        if not _I2C.get("full") and os.path.exists(f"{I2C_SYS}/i2c-1") and not os.path.exists(I2C_DEV):
            try:                                          # bus déjà allumé (overlay) : son accès, pour lire les puces
                subprocess.run(["modprobe", "i2c-dev"], capture_output=True, timeout=20)
            except (OSError, subprocess.SubprocessError):
                pass
            scan_i2c(force=True)
        why = i2c_mismatch(profile, scan_i2c())
        if why:
            raise ValueError(why)
    cards = {c["id"]: c for c in detect(conf)}
    if p["kind"] in ("usb", "hdmi", "jack"):
        if card is None:
            cand = [c for c in cards.values() if c["kind"] == p["kind"]]
            if not cand:
                raise ValueError({"usb": "aucune carte USB branchée", "hdmi": "sortie HDMI introuvable",
                                  "jack": "prise casque introuvable (dtparam=audio=on)"}[p["kind"]])
            card = cand[0]["id"]
        if card not in cards or cards[card]["kind"] != p["kind"]:
            raise ValueError(f"carte « {card} » absente")
        c = cards[card]
    else:
        c = cards.get(card) if card else None
        card = c["id"] if c else p["card"]
    maxch = c["channels"] if c else p["channels"]
    maxch = max(1, min(8, maxch, p["channels"]))
    try:
        ch = int(channels) if channels is not None else min(maxch, int(conf.get("RX_CHANNELS", "2") or 2))
    except ValueError:
        raise ValueError("nombre de voies invalide") from None
    if not 1 <= ch <= maxch:
        raise ValueError(f"cette carte a {maxch} voie(s) au plus")
    # RX_OUTPUT : noms des voies dans la page (HDMI et prise casque : ordre ALSA, comme une carte USB)
    out = {"usb": "usb", "hdmi": "usb", "jack": "usb", "i2s": "i2s", "spdif": "spdif"}[p["kind"]]
    keys = {"DAC_PROFILE": p["id"], "RX_OUTPUT": out, "DAC_OVERLAY": p["overlay"],
            "DAC_DEVICE": f"hw:CARD={card},DEV=0", "RX_CHANNELS": str(ch)}
    if p["kind"] == "spdif":
        keys["SPDIF_CARD"] = card
    if rate_refusal({**conf, **keys}, current_rate(conf), extra=False):   # 96 kHz réglé, nouvelle carte à 48 kHz au plus
        keys.update(plan_rate({**conf, **keys, "DAC_EXTRA": ""}, 48000))
    new = {**conf, **keys}
    t = _tier(current_rate(new))
    if p["kind"] in ("usb", "hdmi") and (new.get("RX_BUFSIZE"), new.get("RX_PERIOD")) == (str(384 * t), str(128 * t)):
        keys.update(RX_BUFSIZE=str(1024 * t), RX_PERIOD=str(256 * t))     # USB, HDMI : 21 ms, sans craquement
    elif (p["kind"] in ("i2s", "spdif") and conf.get("RX_OUTPUT") == "usb"
          and (new.get("RX_BUFSIZE"), new.get("RX_PERIOD")) == (str(1024 * t), str(256 * t))):
        keys.update(RX_BUFSIZE=str(384 * t), RX_PERIOD=str(128 * t))      # retour à une carte I2S : 8 ms, latence minimale
    # redémarrage : seulement si la carte I2S choisie n'est pas encore chargée (overlay lu au démarrage) ; un overlay
    # retiré attend le prochain démarrage sans gêner (sa carte reste inutilisée)
    reboot = p["kind"] in ("i2s", "spdif") and p["card"] not in cards
    keys["DAC_JACK"] = "1" if p["kind"] == "jack" else "0"
    keys["DAC_PCM512X"] = p.get("pcm512x", "")
    if conf.get("DAC_PROFILE") != p["id"]:
        keys["DAC_OUTPUTS"] = ""                              # autre carte : toutes ses sorties
    rest = [e for e in extras_of(conf) if e["card"] != card]  # la nouvelle carte principale n'est plus en plus
    keys.update(plan_extras({**conf, **keys}, rest))
    return keys, reboot


def extras_of(conf):
    """Cartes supplémentaires réglées : [{device, card, channels}] (DAC_EXTRA « dev:voies dev:voies »)."""
    out = []
    for tok in (conf.get("DAC_EXTRA") or "").split():
        dev, _, ch = tok.rpartition(":")
        if dev and ch.isdigit():
            out.append({"device": dev, "card": card_of(dev) or dev, "channels": int(ch)})
    return out


def plan_extras(conf, extras):
    """Clés pour jouer aussi sur d'autres cartes : [{card, channels}] (cartes présentes). ValueError si impossible."""
    if len(extras) > MAX_EXTRA:
        raise ValueError(f"{MAX_EXTRA} cartes supplémentaires au plus")
    cards = {c["id"]: c for c in detect(conf)}
    main = card_of(conf.get("DAC_DEVICE", ""))
    mp = BY_ID.get(conf.get("DAC_PROFILE", ""), {})
    mkind = cards[main]["kind"] if main in cards else mp.get("kind", "")
    total = int(conf.get("RX_CHANNELS") or 2)
    spec, seen, xprof = [], set(), ""
    for e in extras:
        cid = str(e.get("card") or "")
        c = cards.get(cid)
        if not c:
            raise ValueError(f"carte « {cid} » absente")
        if cid == main or cid in seen:
            raise ValueError(f"« {c['name']} » est déjà utilisée")
        try:
            ch = int(e.get("channels") or min(2, c["channels"]))
        except (TypeError, ValueError):
            raise ValueError("nombre de voies invalide") from None
        if not 1 <= ch <= max(1, min(8, c["channels"])):
            raise ValueError(f"« {c['name']} » a {c['channels']} voie(s) au plus")
        why = rate_refusal({**conf, "DAC_DEVICE": f"hw:CARD={cid},DEV=0"}, current_rate(conf), extra=False)
        if why:
            raise ValueError(f"{why} : choisissez d'abord une fréquence de sortie qu'elle accepte")
        if c["kind"] in ("i2s", "spdif"):
            if mkind in ("i2s", "spdif") or xprof:
                raise ValueError("une seule carte I2S à la fois : le Pi n'a qu'un bus I2S")
            chips = scan_i2c()
            sug = suggest(chips)[0]
            fits = sorted((f for f in c.get("fits") or [] if not i2c_mismatch(f, chips)),
                          key=lambda f: bool(BY_ID[f].get("pcm512x")))   # sans puce à réveiller d'abord
            xprof = (conf.get("DAC_EXTRA_PROFILE") if conf.get("DAC_EXTRA_PROFILE") in fits else
                     sug if sug in fits else fits[0] if fits else "")
        total += ch
        if total > MAX_CH:
            raise ValueError(f"{MAX_CH} voies au plus en tout (matrice de sortie)")
        seen.add(cid)
        spec.append(f"hw:CARD={cid},DEV=0:{ch}")
    xp = BY_ID.get(xprof, {})
    return {"DAC_EXTRA": " ".join(spec), "DAC_EXTRA_PROFILE": xprof, "DAC_EXTRA_OVERLAY": xp.get("overlay", ""),
            "DAC_PCM512X": mp.get("pcm512x") or xp.get("pcm512x", ""),
            "DAC_JACK": "1" if mkind == "jack" or any(cards[x]["kind"] == "jack" for x in seen) else "0"}


def write_boot_block(config_path, overlay, jack):
    """Bloc du DAC dans config.txt, comme install.sh ; overlay : un nom ou une liste (DAC et carte supplémentaire
    I2S) ; renvoie True s'il a changé."""
    ovs = [o for i, o in enumerate([overlay] if isinstance(overlay, str) else overlay or []) if o and o not in
           ([overlay] if isinstance(overlay, str) else overlay)[:i]]
    with open(config_path, encoding="utf-8", errors="surrogateescape") as f:
        old = f.read()
    keep, inside = [], False
    for line in old.splitlines(keepends=True):
        s = line.strip()
        if s == BEGIN:
            inside = True
        elif inside:
            inside = s != END
        else:
            keep.append(line)
    new = "".join(keep).rstrip("\n") + "\n"
    lines = [f"dtoverlay={o}" for o in ovs] + (["dtparam=audio=on"] if jack else [])
    if lines:
        new += f"{BEGIN}\n[all]\n" + "".join(x + "\n" for x in lines) + f"{END}\n"
    if new == old:
        return False
    tmp = config_path + ".audiopirx-tmp"
    with open(tmp, "w", encoding="utf-8", errors="surrogateescape") as f:
        f.write(new)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, config_path)
    return True


def _conf_value(key):
    for line in _read(CONF).splitlines():
        if line.startswith(key + "="):
            return line.split("=", 1)[1].strip().strip('"')
    return ""


if __name__ == "__main__":
    if sys.argv[1:] == ["--wake"]:          # ExecStartPre du moteur (root) : PCM512x à réveiller selon la carte choisie
        a = _conf_value("DAC_PCM512X")
        if a:
            try:
                st = wake_pcm512x(int(a, 16))
                print(f"PCM512x {a} réveillé (sortie analogique) : " + ("en lecture" if st == 5 else
                      "il jouera dès que les horloges I2S démarrent" if st == 8 else f"état {st}"))
            except (OSError, ValueError) as e:
                print(f"PCM512x {a} : {e}")
        conf = {}
        for line in _read(CONF).splitlines():
            if "=" in line and not line.startswith("#"):
                k, v = line.split("=", 1)
                conf[k.strip()] = v.strip().strip('"')
        for e in set_outputs(conf):
            print(f"Sorties séparées : {e}")
        if BY_ID.get(conf.get("DAC_PROFILE", ""), {}).get("split"):
            print("Sorties en service : " + ", ".join(OUT_TXT[o] for o in outputs_on(conf)))
    elif sys.argv[1:] == ["--scan"]:
        i2c_enable()
        ch = scan_i2c(force=True)
        print(ch, hat_eeprom(), suggest(ch))
    elif sys.argv[1:] == ["--alsa"]:        # install.sh : sorties ALSA des sources, sur la sortie standard
        sys.stdout.write(alsa_conf({k: _conf_value(k) for k in ("RX_RATE", "RX_OUTPUT", "SPDIF_CARD")}))
    else:
        print(__doc__)
        sys.exit(2)
