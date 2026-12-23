"""AudioPiRx : carte son (DAC) — cartes courantes, détection, choix depuis la page web (root).

- PROFILES : cartes I2S courantes (overlay du noyau), carte USB, sortie S/PDIF (optique, coaxiale), HDMI, prise
  casque du Pi ; pour chacune ses sorties (analogique, optique, coaxiale, HDMI) et son nombre de voies.
- detect() : cartes réellement présentes (/proc/asound), avec pour une carte USB ses formats, voies et fréquences
  (/proc/asound/cardN/stream0), son identifiant USB, et la présence d'une sortie numérique (commandes « IEC958 »
  du mélangeur, ou puce connue : PCM2704/2706… dont la sortie optique recopie la sortie analogique).
- apply() : /etc/default/audiopirx (RX_OUTPUT, DAC_OVERLAY, DAC_DEVICE, RX_CHANNELS, tampon d'une carte USB) et
  bloc du DAC dans config.txt (le même que celui d'install.sh) ; moteur relancé, ou redémarrage du Pi demandé si
  l'overlay a changé (il n'est lu qu'au démarrage).

Bibliothèque standard uniquement.
"""
import os, re, subprocess

ASOUND = os.environ.get("AUDIOPIRX_ASOUND", "/proc/asound")
BEGIN = "# AudioPiRx : DAC (bloc géré par install.sh, ne pas modifier)"
END = "# AudioPiRx : fin du DAC"
BUILTIN = {"Loopback"}                           # jamais une sortie
OUT_TXT = {"analog": "analogique", "optical": "optique", "coaxial": "coaxiale", "hdmi": "HDMI"}

# kind : i2s (overlay), spdif (overlay, sortie numérique), usb, hdmi, jack ; card : nom ALSA attendu (indicatif :
# le nom réel est pris dans la détection quand la carte est là) ; channels : voies au plus
PROFILES = [
    {"id": "usb", "name": "Carte son USB", "kind": "usb", "overlay": "", "card": "", "outputs": ["analog"],
     "channels": 8, "note": "voies, formats et sortie optique éventuelle lus sur la carte branchée"},
    {"id": "pcm5102", "name": "DAC I2S simple : PCM5102A, ES9023, HiFiBerry DAC, Pimoroni pHAT DAC…", "kind": "i2s",
     "overlay": "hifiberry-dac", "card": "sndrpihifiberry", "outputs": ["analog"], "channels": 2},
    {"id": "dacplus", "name": "HiFiBerry DAC+ / DAC+ Pro / DAC2 Pro / Amp2, InnoMaker HiFi DAC (PCM5122)",
     "kind": "i2s", "overlay": "hifiberry-dacplus", "card": "sndrpihifiberry", "outputs": ["analog"], "channels": 2},
    {"id": "dacplushd", "name": "HiFiBerry DAC2 HD", "kind": "i2s", "overlay": "hifiberry-dacplushd",
     "card": "sndrpihifiberry", "outputs": ["analog"], "channels": 2},
    {"id": "dac8x", "name": "HiFiBerry DAC8x (8 voies, Raspberry Pi 5)", "kind": "i2s", "overlay": "hifiberry-dac8x",
     "card": "sndrpihifiberry", "outputs": ["analog"], "channels": 8, "pi5": True},
    {"id": "rpi-dacplus", "name": "Raspberry Pi DAC+ / DAC Pro / DigiAMP+ (ex-IQaudio)", "kind": "i2s",
     "overlay": "iqaudio-dacplus", "card": "IQaudIODAC", "outputs": ["analog"], "channels": 2},
    {"id": "justboom-dac", "name": "JustBoom DAC / Amp", "kind": "i2s", "overlay": "justboom-dac",
     "card": "sndrpijustboomd", "outputs": ["analog"], "channels": 2},
    {"id": "allo-boss", "name": "Allo Boss / Mini Boss DAC", "kind": "i2s", "overlay": "allo-boss-dac-pcm512x-audio",
     "card": "BossDAC", "outputs": ["analog"], "channels": 2},
    {"id": "hifiberry-digi", "name": "HiFiBerry Digi / Digi+ (S/PDIF optique et coaxial)", "kind": "spdif",
     "overlay": "hifiberry-digi", "card": "sndrpihifiberry", "outputs": ["optical", "coaxial"], "channels": 2},
    {"id": "hifiberry-digi-pro", "name": "HiFiBerry Digi+ Pro (S/PDIF optique et coaxial)", "kind": "spdif",
     "overlay": "hifiberry-digi-pro", "card": "sndrpihifiberry", "outputs": ["optical", "coaxial"], "channels": 2},
    {"id": "justboom-digi", "name": "JustBoom Digi (S/PDIF optique et coaxial)", "kind": "spdif",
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
    return {"formats": fmts, "channels": max(chans) if chans else 2, "rates": sorted(rates)}


def _has_iec958(n):
    try:
        r = subprocess.run(["amixer", "-c", str(n), "scontrols"], capture_output=True, text=True, timeout=5)
        return "IEC958" in r.stdout
    except (OSError, subprocess.SubprocessError):
        return False


def detect():
    """Cartes de lecture présentes : [{index, id, name, kind, outputs, channels, formats, rates, usbid, chip}]."""
    out = []
    for m in re.finditer(r"^\s*(\d+)\s+\[(\S+)\s*\]:\s*(\S+)\s+-\s+(.*)\n\s*(.*)$", _read(f"{ASOUND}/cards"), re.M):
        n, cid, drv, name, longname = int(m.group(1)), m.group(2), m.group(3), m.group(4).strip(), m.group(5).strip()
        if cid in BUILTIN or not os.path.exists(f"{ASOUND}/card{n}/pcm0p"):
            continue
        c = {"index": n, "id": cid, "name": name, "long": longname, "driver": drv, "outputs": ["analog"],
             "channels": 2, "formats": [], "rates": [], "usbid": "", "chip": ""}
        if drv == "USB-Audio":
            c["kind"] = "usb"
            c.update(_usb_streams(n))
            c["usbid"] = _read(f"{ASOUND}/card{n}/usbid").strip()
            c["chip"] = USB_SPDIF.get(c["usbid"], "")
            if c["chip"] or _has_iec958(n):
                c["outputs"] = ["analog", "optical"]
        elif cid.startswith("vc4hdmi") or "hdmi" in drv.lower():
            c.update(kind="hdmi", outputs=["hdmi"], channels=8)
        elif cid == "Headphones" or drv.startswith("bcm2835"):
            c["kind"] = "jack"
        else:
            c["kind"] = "i2s"
            for p in PROFILES:
                if p["card"] == cid and p["kind"] in ("i2s", "spdif"):
                    c["outputs"] = p["outputs"] if p["kind"] == "spdif" else ["analog"]
                    if p["kind"] == "spdif" or _has_iec958(n):
                        c["kind"] = "spdif" if p["kind"] == "spdif" else "i2s"
                    break
        out.append(c)
    return out


def card_of(device):
    m = re.search(r"CARD=([^,]+)", device or "")
    return m.group(1) if m else ""


def summary(conf):
    """Réglage actuel, cartes présentes, cartes courantes."""
    cards = detect()
    cur = card_of(conf.get("DAC_DEVICE", ""))
    present = next((c for c in cards if c["id"] == cur), None)
    prof = conf.get("DAC_PROFILE") or _guess_profile(conf, present)
    return {"profile": prof, "output": conf.get("RX_OUTPUT", "i2s"), "device": conf.get("DAC_DEVICE", ""),
            "overlay": conf.get("DAC_OVERLAY", ""), "channels": conf.get("RX_CHANNELS", "2"), "card": cur,
            "present": bool(present), "current": present, "cards": cards,
            "profiles": [{k: v for k, v in p.items()} for p in PROFILES], "out_txt": OUT_TXT}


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
    cards = {c["id"]: c for c in detect()}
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
    if p["kind"] in ("usb", "hdmi") and conf.get("RX_BUFSIZE") == "384" and conf.get("RX_PERIOD") == "128":
        keys.update(RX_BUFSIZE="1024", RX_PERIOD="256")     # USB, HDMI : 21 ms, sans craquement
    reboot = p["overlay"] != conf.get("DAC_OVERLAY", "") or (p["kind"] == "jack") != (conf.get("DAC_JACK") == "1")
    keys["DAC_JACK"] = "1" if p["kind"] == "jack" else "0"
    return keys, reboot


def write_boot_block(config_path, overlay, jack):
    """Bloc du DAC dans config.txt, comme install.sh ; renvoie True s'il a changé."""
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
    lines = ([f"dtoverlay={overlay}"] if overlay else []) + (["dtparam=audio=on"] if jack else [])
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
