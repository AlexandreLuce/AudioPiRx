#!/usr/bin/env python3
"""Lecteur Sendspin : AudioPiRx devient un haut-parleur de Music Assistant.

Trois lecteurs au plus tournent en même temps, un service chacun (SENDSPIN_INDEX = 1, 2 ou 3) : Music Assistant voit
trois lecteurs distincts (identité, nom et port propres), et le moteur trois sources (sendspin, sendspin2, sendspin3)
qu'une zone mélange sur ses sources A, B et C. Le lecteur 1 garde les chemins et les réglages d'avant.

Le service joue le rôle Sendspin « player » (player@v1) avec aiosendspin, la bibliothèque de Music Assistant :
- il s'annonce en mDNS (_sendspin._tcp, port 8928) ; Music Assistant s'y connecte et le liste parmi ses lecteurs,
  qu'on peut grouper et synchroniser avec les autres lecteurs Sendspin ;
- il demande le flux en PCM stéréo, à la fréquence du moteur (Music Assistant convertit au besoin) : aucun
  rééchantillonnage ici, le son arrive intact au moteur ;
- chaque bloc porte l'heure (horloge du serveur) à laquelle il doit sortir des haut-parleurs ; aiosendspin la
  convertit en heure locale. Le lecteur dépose chaque trame dans l'anneau partagé /run/audiopirx-sendspin/audio
  « juste à temps » : à son heure de sortie moins le retard du moteur (sa réserve pour cette source + le tampon de
  la carte, lus dans /dev/shm/audiopirx-level). Le moteur lit l'anneau directement, sans Loopback : le son sort
  à l'heure voulue, synchronisé avec les autres lecteurs du groupe ;
- le dépôt est régulier : toutes les 4 ms, les trames dues et elles seules, même au milieu d'un bloc. Un bloc de 25 ms
  déposé d'un coup faisait osciller la réserve du moteur, qui la « corrigeait » sans cesse en déformant le son ;
- la ligne du temps reste continue : un écart de plus de 250 µs est rattrapé d'une trame par bloc, par un
  glissement fin (sans saut ni perte d'aigus) ; un trou (saut dans le morceau, changement de piste, pause) est rempli de
  silence, avec un fondu de 2 ms de part et d'autre, et le bloc suivant part à son heure ;
- le volume et la sourdine de Music Assistant sont appliqués ici, avec une rampe (son intact à 100 %) ;
- il publie son état dans /dev/shm/audiopirx-sendspin.json et lit les demandes d'appairage de la page web dans
  /run/audiopirx-web/sendspin-cmd ; chemins des lecteurs 2 et 3 : les mêmes avec « sendspin2 », « sendspin3 » ;
- il tient aussi le rôle « controller » : le bouton lecture / pause de la console de mixage envoie la commande à Music
  Assistant, qui lance ou met en pause la file de ce lecteur (ou de son groupe).
"""
import array
import asyncio
import collections
import functools
import json
import logging
import os
import re
import signal
import struct
import sys
import time
from pathlib import Path

from aiohttp import web
from aiosendspin.client import ClientListener, PairingSupport, SendspinClient
from aiosendspin.models.core import DeviceInfo
from aiosendspin.models.player import ClientHelloPlayerSupport, SupportedAudioFormat
from aiosendspin.models.types import AudioCodec, MediaCommand, PlayerCommand, Roles
from aiosendspin.noise import FileClientPairingStore, Identity, b64url_decode, b64url_encode

sys.path.insert(0, os.environ.get("AUDIOPIRX_LIB", "/usr/local/lib/audiopirx"))
import audiopirx_bus as apbus  # noqa: E402

try:
    import numpy as np
except ImportError:                     # volume calculé en Python pur (plus lent, mais suffisant)
    np = None

VERSION = "1.4.2"
NPLAYERS = 3
CONF = os.environ.get("AUDIOPIRX_CONF", "/etc/default/audiopirx")
LEVEL = "/dev/shm/audiopirx-level"
SAVE_DELAY_S = 5.0                    # volume : état écrit une fois, ce temps après le dernier changement


def instance(index, conf, env=os.environ):
    """Ce qui distingue le lecteur `index` (1 à 3) : source du moteur, clés de configuration, nom, port, chemins. Le
    lecteur 1 garde tout ce qu'il avait (source « sendspin », SENDSPIN_NAME, port 8928, /var/lib/audiopirx-sendspin)."""
    if not 1 <= index <= NPLAYERS:
        raise ValueError(f"SENDSPIN_INDEX : 1 à {NPLAYERS}")
    src = "sendspin" if index == 1 else f"sendspin{index}"
    key = src.upper()
    base = conf.get("SENDSPIN_NAME") or "AudioPiRx"
    if index > 1 and base.endswith(" 1"):
        base = base[:-2]
    return {
        "index": index, "src": src, "key": key,
        "name": conf.get(f"{key}_NAME") or (base if index == 1 else f"{base} {index}"),
        "port": int(conf.get(f"{key}_PORT") or 8927 + index),
        "state_dir": Path(env.get("STATE_DIRECTORY") or f"/var/lib/audiopirx-{src}"),
        "bus": env.get("AUDIOPIRX_SENDSPIN_BUS") or f"/run/audiopirx-{src}/audio",
        "status": f"/dev/shm/audiopirx-{src}.json",
        "cmd": os.path.join(env.get("AUDIOPIRX_WEB_RUN", "/run/audiopirx-web"), f"{src}-cmd"),
    }

TICK_S = 0.004                  # dépôt des trames toutes les 4 ms
EDGE_S = 0.002                  # trou dans le flux : fondus de 2 ms de part et d'autre du silence, sans clic
IDLE_S = 0.2                    # rien à jouer : réveil au premier bloc reçu, sinon pour le signe de vie du bus
RESYNC_US = 20000               # écart au-delà duquel la ligne du temps est remise à l'heure
NUDGE_US = 250                  # écart rattrapé d'une trame par bloc
RESERVE_MS = 60.0               # réserve du moteur pour Sendspin (SENDSPIN_MIN_MS), si son relevé manque
DEFAULT_LEAD_MS = RESERVE_MS + 8.0   # et le tampon de la carte
LATE_US = 20000                 # premier bloc en retard : au plus 20 ms gardées, le reste n'est plus à l'heure
TAIL_S = 1.0                    # plus rien à jouer : silence déposé ce temps-là, puis anneau en attente
RAMP_S = 0.02                   # rampe de volume
STOP_S = 5.0                    # arrêt : temps laissé à la fermeture des liaisons et de l'annonce mDNS

log = logging.getLogger("audiopirx-sendspin")


def cmd_sig(path):
    try:
        st = os.stat(path)
        return st.st_ino, st.st_mtime_ns
    except OSError:
        return None


def read_kv(path):
    kv = {}
    try:
        with open(path) as f:
            for line in f:
                m = re.match(r"^\s*([A-Z][A-Z0-9_]*)=(.*)$", line)
                if m:
                    kv[m.group(1)] = m.group(2).strip().strip('"')
    except OSError:
        pass
    return kv


def write_atomic(path, txt, mode=0o644):
    tmp = f"{path}.tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, mode)
    with os.fdopen(fd, "w") as f:
        f.write(txt)
    os.replace(tmp, path)


def unlink(path):
    try:
        os.unlink(path)
    except OSError:
        pass


def read_level():
    try:
        with open(LEVEL) as f:
            d = json.load(f)
    except (OSError, ValueError):
        return None
    return d if isinstance(d, dict) and time.time() - d.get("t", 0) < 2.5 else None


def load_identity(path):
    """Identité Noise persistante : sa clé publique est l'identifiant Sendspin de l'appareil."""
    try:
        return Identity.from_private_bytes(b64url_decode(json.loads(path.read_text())["private_key"]))
    except (OSError, ValueError, KeyError):
        identity = Identity.generate()
        path.parent.mkdir(parents=True, exist_ok=True)
        write_atomic(str(path), json.dumps({"private_key": b64url_encode(identity.private_bytes)}), 0o600)
        log.info("Nouvelle identité Sendspin : %s", identity.peer_id)
        return identity


def to_s32(data, bits):
    """PCM petit-boutiste 16 ou 24 bits -> int32 (bits utiles en haut), sans calcul : copie d'octets."""
    if bits == 24:
        n = len(data) // 3
        out = bytearray(n * 4)
        out[1::4], out[2::4], out[3::4] = data[0:n * 3:3], data[1:n * 3:3], data[2:n * 3:3]
    elif bits == 16:
        n = len(data) // 2
        out = bytearray(n * 4)
        out[2::4], out[3::4] = data[0:n * 2:2], data[1:n * 2:2]
    elif bits == 32:
        out = bytearray(data[:len(data) // 4 * 4])
    else:
        raise ValueError(f"{bits} bits non pris en charge")
    return out


def apply_gain(pcm, g0, g1):
    """Gain glissant de g0 à g1 sur le bloc (stéréo int32), en place."""
    n = len(pcm) // 8
    if not n:
        return pcm
    if np is not None:
        a = np.frombuffer(pcm, dtype="<i4").reshape(-1, 2).astype(np.float64)
        ramp = np.linspace(g0, g1, n, endpoint=False) if g0 != g1 else g1
        a = a * (ramp[:, None] if g0 != g1 else ramp)
        pcm[:] = np.clip(np.rint(a), -2147483648, 2147483647).astype("<i4").tobytes()
        return pcm
    a = array.array("i")
    a.frombytes(bytes(pcm))
    if sys.byteorder != "little":
        a.byteswap()
    step = (g1 - g0) / n
    for f in range(n):
        g = g0 + step * f
        a[2 * f] = max(-2147483648, min(2147483647, int(round(a[2 * f] * g))))
        a[2 * f + 1] = max(-2147483648, min(2147483647, int(round(a[2 * f + 1] * g))))
    if sys.byteorder != "little":
        a.byteswap()
    pcm[:] = a.tobytes()
    return pcm


_FR = struct.Struct("<4i")
_FR2 = struct.Struct("<2i")


def _taps():
    """Sinus cardinal fenêtré (Kaiser, 32 points), 257 positions entre deux trames : mêmes valeurs que engine/glide.h."""
    t = np.arange(32)[None, :] - 15 - np.arange(257)[:, None] / 256
    r = np.clip(1 - (t / 16) ** 2, 0, None)
    c = np.sinc(t) * np.i0(9.0 * np.sqrt(r)) / np.i0(9.0) * (np.abs(t) < 16)
    return c / c.sum(1, keepdims=True)


TAPS = _taps() if np is not None else None


GL_LEN = 1024                   # trames d'un glissement, comme engine/glide.h


@functools.lru_cache(maxsize=8)
def _plan(n, add):
    """Coefficients d'un glissement de n trames, calculés une fois : chaque trame sortie est la somme pondérée de 33 trames
    d'entrée voisines."""
    m = n + (1 if add else -1)
    k = np.arange(m, dtype=np.float64)
    d = (0.5 - 0.5 * np.cos(np.pi * (k + 1) / (m + 1))) * (-1 if add else 1)      # 0 -> une trame, départ et arrivée en douceur
    i = np.clip(np.floor(d), -1 if add else 0, 0 if add else 1).astype(np.int64)
    f = (d - i) * 256
    j = np.minimum(f.astype(np.int64), 255)
    c = TAPS[j] + (TAPS[j + 1] - TAPS[j]) * (f - j)[:, None]
    w = np.zeros((m, 33))
    col = i + (1 if add else 0)
    for q in (0, 1):
        r = np.flatnonzero(col == q)
        w[r, q:q + 32] = c[r]
    return w


def glide(pcm, add):
    """Une trame de plus ou de moins, répartie en douceur sur GL_LEN trames au milieu du bloc (le reste ne change pas) : ni
    saut ni perte d'aigus. Grille 24 bits du flux commun. Environ 2 ms de calcul sur un Pi 3 : le dépôt, toutes les
    4 ms, ne prend pas de retard."""
    x = np.frombuffer(bytes(pcm), "<i4").reshape(-1, 2)
    n = min(GL_LEN, len(x) - 34)
    a = (len(x) - n) // 2                                                    # 17 trames au moins de part et d'autre
    w = _plan(n, add)
    b = a - (16 if add else 15)                                              # première trame lue
    src = np.lib.stride_tricks.sliding_window_view(x[b:b + len(w) + 32].astype(np.float64), 33, axis=0)   # (trame, voie, voisine)
    y = np.clip(np.rint(np.einsum("ij,ikj->ik", w, src) / 256), -8388608, 8388607).astype(np.int64) * 256
    return bytearray(b"".join((x[:a].tobytes(), y.astype("<i4").tobytes(), x[a + n:].tobytes())))   # modifiable : fondus et
    #                                                                                                 volume sur place


def nudge(pcm, add):
    """Une trame de plus ou de moins dans le bloc, la plus discrète possible : glissement fin si numpy est là et le bloc
    assez long ; sinon, la trame ajoutée est la moyenne de ses deux voisines, et pour en retirer une, deux voisines
    sont remplacées par leur moyenne."""
    if np is not None and len(pcm) >= 256 * 8:
        return glide(pcm, add)
    m = (len(pcm) // 8 // 2) * 8
    l0, r0, l1, r1 = _FR.unpack_from(pcm, m)
    mid = struct.pack("<2i", (l0 + l1) // 2, (r0 + r1) // 2)
    return pcm[:m + 8] + mid + pcm[m + 8:] if add else pcm[:m] + mid + pcm[m + 16:]


class Player:
    def __init__(self, conf, index=1):
        self.inst = instance(index, conf)
        self.src = self.inst["src"]
        self.name, self.port, self.state_dir = self.inst["name"], self.inst["port"], self.inst["state_dir"]
        self.closing = False              # arrêt en cours : plus aucune connexion acceptée
        self.fresh = False                # état changé : à publier sans attendre la seconde
        self.playback = None              # état du groupe dans Music Assistant : "playing", "stopped" ; None : inconnu
        self.controls = ()                # commandes que le serveur accepte de ce lecteur (rôle controller)
        self.unpaired = conf.get("SENDSPIN_UNPAIRED", "1") != "0"
        self.rate = int(conf.get("RX_RATE") or 48000)
        self.client = None
        self.bus = None
        self.queue = collections.deque()  # (heure de sortie, µs horloge locale ; trames int32 stéréo)
        self.wake = asyncio.Event()       # bloc reçu : le dépôt reprend son pas de 4 ms
        self.wt = None                    # heure de sortie de la prochaine trame déposée (ligne du temps)
        self.cur = None                   # bloc en cours de dépôt (trames prêtes), et octets déjà déposés
        self.pos = 0
        self.quiet_us = 0.0               # silence déposé depuis le dernier son
        self.faded = 0                    # trames du fondu de sortie déjà déposées (il continue d'un dépôt à l'autre)
        self.last = (0, 0)                # dernière trame déposée : départ du fondu si un trou suit
        self.fadein = False               # prochain bloc après un trou : fondu d'entrée
        self.state = self._load_state()
        self.save_at = None               # enregistrement de l'état prévu (volume : un seul après une rafale)
        self.volume, self.muted = int(self.state.get("volume", 100)), bool(self.state.get("muted", False))
        self.gain = self._target_gain()
        self.pair_code = None
        self.fmt = None
        self.streaming = False
        self.since = None
        self.last_error = ""
        self.stats = {"chunks": 0, "late": 0, "resyncs": 0, "nudges": 0, "mismatch": 0, "clears": 0, "starts": 0}

    # ------------------------------------------------------------ état persistant

    def _load_state(self):
        try:
            d = json.loads((self.state_dir / "state.json").read_text())
            return d if isinstance(d, dict) else {}
        except (OSError, ValueError):
            return {}

    def _save_state(self, now=False):
        """État sur la carte SD : tout de suite, ou 5 s après le dernier changement de volume (un curseur tiré dans
        Music Assistant envoie des dizaines de pas : une seule écriture)."""
        if not now:
            if self.save_at is None:
                try:
                    self.save_at = asyncio.get_running_loop().call_later(SAVE_DELAY_S, self._save_state, True)
                    return
                except RuntimeError:                   # hors de la boucle (essais) : tout de suite
                    pass
            else:
                return
        if self.save_at is not None:
            self.save_at.cancel()
            self.save_at = None
        self.state.update(volume=self.volume, muted=self.muted)
        try:
            write_atomic(str(self.state_dir / "state.json"), json.dumps(self.state), 0o600)
        except OSError as err:
            log.warning("État non enregistré : %s", err)

    def _target_gain(self):
        return 0.0 if self.muted else (self.volume / 100.0) ** 1.5

    # ------------------------------------------------------------ démarrage

    async def run(self):
        self.state_dir.mkdir(parents=True, exist_ok=True)
        identity = load_identity(self.state_dir / "identity.json")
        store = await FileClientPairingStore.open(self.state_dir / "pairing.json")
        formats = [SupportedAudioFormat(codec=AudioCodec.PCM, channels=2, sample_rate=self.rate, bit_depth=b)
                   for b in (24, 16)]
        self.client = SendspinClient(
            identity=identity,
            client_name=self.name,
            roles=[Roles.PLAYER, Roles.CONTROLLER],
            pairing_store=store,
            device_info=DeviceInfo(product_name="AudioPiRx (Raspberry Pi + DAC)",
                                   software_version=f"audiopirx-sendspin {VERSION}"),
            player_support=ClientHelloPlayerSupport(supported_formats=formats, buffer_capacity=2 * 1024 * 1024),
            output_delay_ms=float(self.state.get("output_delay_ms", 0.0)),
            initial_volume=self.volume,
            initial_muted=self.muted,
            state_supported_commands=[PlayerCommand.VOLUME, PlayerCommand.MUTE, PlayerCommand.SET_OUTPUT_DELAY],
            pairing_support=PairingSupport(pairing_code_display=self._show_code, offer_static_pairing_code=False),
        )
        await self.client.set_unpaired_access(enabled=self.unpaired)
        self.client.add_audio_chunk_listener(self._on_chunk)
        self.client.add_stream_start_listener(self._on_start)
        self.client.add_stream_end_listener(self._on_end)
        self.client.add_stream_clear_listener(self._on_clear)
        self.client.add_server_command_listener(self._on_command)
        self.client.add_output_delay_listener(self._on_output_delay)
        self.client.add_group_update_listener(self._on_group)
        self.client.add_controller_state_listener(self._on_controller)
        self.client.add_disconnect_listener(self._on_disconnect)

        self.bus = apbus.Writer(self.inst["bus"], self.rate)
        listener = ClientListener(client_id=identity.peer_id, on_connection=self._on_connection,
                                  port=self.port, client_name=self.name)
        await listener.start()
        log.info("Lecteur Sendspin %d (%s) : « %s », identifiant %s, port %d, %d Hz, accès sans appairage %s",
                 self.inst["index"], VERSION, self.name, identity.peer_id, self.port, self.rate,
                 "autorisé" if self.unpaired else "refusé")
        if np is not None:                        # coefficients prêts avant le premier son
            _plan(GL_LEN, True), _plan(GL_LEN, False)
        tasks = [asyncio.create_task(t) for t in (self._writer(), self._status())]
        try:
            await asyncio.gather(*tasks)
        finally:
            unlink(self.inst["status"])
            self.bus.close()
            await self._shutdown(listener)

    async def _shutdown(self, listener):
        """Ferme la liaison, puis l'écoute. Music Assistant se reconnecte dès la coupure, alors que le port est encore
        ouvert : cette liaison est refusée (_on_connection), sinon l'arrêt du serveur web attendrait sa fin (plus de 90 s,
        puis SIGKILL de systemd)."""
        self.closing = True

        async def close():
            await self.client.disconnect()
            await listener.stop()
        try:
            await asyncio.wait_for(close(), STOP_S)
        except asyncio.TimeoutError:
            log.warning("Liaisons encore ouvertes après %g s : arrêt sans attendre", STOP_S)

    async def _on_connection(self, ws: web.WebSocketResponse):
        if self.closing:
            log.info("Connexion refusée : arrêt en cours")
            await ws.close(code=1001)
            return
        log.info("Connexion entrante d'un serveur Sendspin")
        try:
            await self.client.attach_websocket(ws)
        except Exception as err:      # handshake refusé, appairage manquant…
            log.warning("Connexion Sendspin terminée : %s", err)
            self.last_error = str(err)

    async def _show_code(self, code, *, grouped):
        self.pair_code = grouped
        if grouped:
            log.info("Appairage : saisir le code %s dans Music Assistant", grouped)

    # ------------------------------------------------------------ flux

    def _on_start(self, msg):
        self.stats["starts"] += 1
        self.streaming = True
        self.since = time.time()
        log.info("Flux Sendspin ouvert")

    def _stop(self, why):
        if self.streaming:
            log.info("Flux Sendspin fermé (%s)", why)
        self.streaming = False
        self.since = None
        self.queue.clear()
        self.cur = None                   # la ligne du temps continue : fondu de sortie, puis silence (_deposit)

    def _on_end(self, roles):
        if roles is None or "player" in roles:
            self._stop("fin du flux")

    def _on_clear(self, msg):
        roles = getattr(msg.payload, "roles", None)
        if roles is not None and "player" not in roles:
            return
        self.stats["clears"] += 1
        frm = getattr(msg.payload, "from_timestamp", None)
        if frm is None:
            self.queue.clear()
            self.cur = None
        else:                       # garde ce qui doit sortir avant l'instant donné (horloge du serveur)
            limit = self.client.compute_play_time(frm)
            while self.queue and self.queue[-1][0] >= limit:
                self.queue.pop()
            if self.wt is not None and self.wt >= limit:
                self.cur = None

    def _on_chunk(self, server_ts, data, fmt, send_ahead=0):
        pf = getattr(fmt, "pcm_format", fmt)
        codec = getattr(fmt, "codec", AudioCodec.PCM)
        rate, ch, bits = pf.sample_rate, pf.channels, pf.bit_depth
        if codec != AudioCodec.PCM or rate != self.rate or ch != 2:
            self.stats["mismatch"] += 1
            if self.stats["mismatch"] in (1, 1000):
                log.warning("Bloc ignoré : %s %d Hz %d voies (attendu : PCM %d Hz stéréo)",
                            getattr(codec, "value", codec), rate, ch, self.rate)
            return
        self.fmt = (rate, bits, ch)
        self.streaming = True
        try:
            pcm = to_s32(data, bits)
        except ValueError:
            self.stats["mismatch"] += 1
            return
        self.queue.append((self.client.compute_play_time(server_ts), pcm))
        self.wake.set()
        self.stats["chunks"] += 1

    def _on_command(self, payload):
        p = getattr(payload, "player", None)
        if p is None:
            return
        cmd = getattr(p.command, "value", p.command)
        if cmd == "volume" and p.volume is not None:
            self.volume = max(0, min(100, int(p.volume)))
        elif cmd == "mute" and p.mute is not None:
            self.muted = bool(p.mute)
        else:
            return
        log.info("Volume %d %%%s", self.volume, ", sourdine" if self.muted else "")
        self._save_state()
        asyncio.ensure_future(self._send_state())

    # ------------------------------------------------------------ lecture / pause (rôle controller)

    def _on_group(self, payload):
        st = getattr(payload, "playback_state", None)
        if st is not None:
            new = getattr(st, "value", st)
            self.fresh |= new != self.playback    # lecture ou pause : état publié tout de suite, la page suit
            self.playback = new

    def _on_controller(self, payload):
        ctl = getattr(payload, "controller", None)
        cmds = getattr(ctl, "supported_commands", None) or ()
        self.controls = tuple(getattr(c, "value", c) for c in cmds)

    def _on_disconnect(self):
        self.playback, self.controls = None, ()
        self._stop("déconnexion")

    def transport(self, want):
        """Commande à envoyer à Music Assistant pour « play », « pause » ou « toggle » (pause si le groupe joue, lecture
        sinon) ; None si le serveur ne l'accepte pas de ce lecteur."""
        if want == "toggle":
            want = "pause" if self.playback == "playing" else "play"
        if want == "pause" and "pause" not in self.controls and "stop" in self.controls:
            want = "stop"
        return want if want in self.controls else None

    async def _transport(self, want):
        cmd = self.transport(want)
        if cmd is None:
            self.last_error = "Music Assistant n'accepte pas cette commande de ce lecteur (rien dans sa file ?)"
            log.warning("Commande %s refusée : %s", want, self.last_error)
            return
        try:
            await self.client.send_group_command(MediaCommand(cmd))
            self.last_error = ""
            log.info("Commande envoyée à Music Assistant : %s", cmd)
        except Exception as err:      # déconnecté, commande refusée
            self.last_error = str(err)
            log.warning("Commande %s non envoyée : %s", cmd, err)

    def _on_output_delay(self, ms):
        self.state["output_delay_ms"] = float(ms)
        self._save_state(True)
        log.info("Retard de sortie : %.1f ms", ms)

    async def _send_state(self):
        try:
            await self.client.send_player_state(available=True, volume=self.volume, muted=self.muted)
        except Exception as err:
            log.debug("État non transmis : %s", err)

    # ------------------------------------------------------------ dépôt juste à temps

    def _lead_us(self):
        """Retard entre le dépôt d'une trame et sa sortie : réserve du moteur pour Sendspin + tampon de la carte."""
        lv = read_level()
        if not lv:
            return int(1000 * DEFAULT_LEAD_MS)
        res = RESERVE_MS                          # source pas encore ouverte : la réserve qu'elle aura, et le vrai tampon
        for s in lv.get("sources", []):
            if s.get("name") == self.src and s.get("direct"):
                res = float(s.get("reserve_ms", RESERVE_MS))
        return int(1000 * (res + float(lv.get("latency_ms", 8.0))))

    def _gap(self, n):
        """n trames de silence, dont les premières descendent depuis la dernière trame déposée (pas de marche)."""
        if self.last == (0, 0):
            return bytes(n * 8)
        e, a = max(1, int(EDGE_S * self.rate)), self.faded
        l0, r0 = self.last
        b = min(e, a + n)
        head = b"".join(_FR2.pack(int(l0 * (1 - (k + 1) / (e + 1))), int(r0 * (1 - (k + 1) / (e + 1)))) for k in range(a, b))
        self.faded = b
        if b == e:
            self.last, self.faded = (0, 0), 0
        return head + bytes((n - (b - a)) * 8)

    def _shape(self, pcm):
        """Bloc prêt à déposer : fondu d'entrée après un silence, volume."""
        if self.fadein and len(pcm) >= 8:         # reprise après un trou : fondu d'entrée de 2 ms
            self.fadein = False
            k = min(len(pcm) // 8, max(1, int(EDGE_S * self.rate))) * 8
            h = bytearray(pcm[:k])
            apply_gain(h, 0.0, 1.0)
            pcm[:k] = h
        g = self._target_gain()
        if g != 1.0 or self.gain != 1.0:          # volume : rampe vers la nouvelle valeur ; 100 % : intact
            g0 = self.gain
            n = len(pcm) // 8
            g1 = g if abs(g - g0) < 1e-6 else g0 + (g - g0) * min(1.0, n / (RAMP_S * self.rate))
            apply_gain(pcm, g0, g1)
            self.gain = g1 if abs(g1 - g) > 1e-6 else g
        return pcm

    def _put(self, pcm):
        if len(pcm) >= 8:
            self.last, self.faded = _FR2.unpack_from(pcm, len(pcm) - 8), 0
            self.bus.write(pcm)

    def _silence(self, n, fr_us):
        """n trames de silence sur la ligne du temps, en fondu depuis la dernière trame jouée ; le son suivant entrera de
        même."""
        self.bus.write(self._gap(n))
        self.wt += n * fr_us
        self.quiet_us += n * fr_us
        self.fadein = True

    def _next(self, horizon, fr_us):
        """Prend le premier bloc de la file s'il est dû, et le cale sur la ligne du temps ; False s'il ne l'est pas."""
        if not self.queue:
            return False
        due = self.queue[0][0]
        if self.wt is not None and not self.fadein and 0 < due - self.wt <= RESYNC_US:
            due = self.wt                         # suite du son, à un arrondi ou un petit écart près : sans silence entre deux
        if due > horizon:
            return False
        play, pcm = self.queue.popleft()
        n = len(pcm) // 8
        if self.wt is None:                       # début du son : ce qui ne peut plus sortir à l'heure est retiré
            self.wt = max(play, horizon - LATE_US)
            self.fadein = self.wt > play
        edge = max(1, int(EDGE_S * self.rate))
        if abs(play - self.wt) > RESYNC_US and not self.fadein:
            self.stats["resyncs"] += 1
            self._silence(edge, fr_us)            # le son en cours descend, le bloc entrera en fondu
        err = play - self.wt
        if err > 0 and self.fadein:               # trou : silence jusqu'à l'heure du bloc
            self._silence(int(err / fr_us), fr_us)
        elif err < 0 and self.fadein:             # son déjà passé : retiré du début du bloc
            k = int(-err / fr_us)
            if n - k < edge:
                self.stats["late"] += 1
                return True
            pcm = pcm[k * 8:]
        elif abs(err) > NUDGE_US and n > 4:       # une trame de plus (bloc en retard) ou de moins
            pcm = nudge(pcm, err > 0)
            self.stats["nudges"] += 1
        self.cur, self.pos, self.quiet_us = self._shape(pcm), 0, 0.0
        return True

    def _deposit(self, horizon):
        """Dépose les trames dues à l'instant horizon, et elles seules ; sans rien à jouer, du silence pendant TAIL_S,
        puis la ligne du temps s'arrête."""
        fr_us = 1e6 / self.rate
        while True:
            if self.cur is None and not self._next(horizon, fr_us):
                break
            if self.cur is None:                  # bloc entier trop tard
                continue
            left = len(self.cur) // 8 - self.pos // 8
            k = min(left, int((horizon - self.wt) / fr_us))
            if k > 0:
                self._put(memoryview(self.cur)[self.pos:self.pos + k * 8])
                self.pos += k * 8
                self.wt += k * fr_us
            if k < left:
                return
            self.cur = None
        if self.wt is None:
            return
        k = int((horizon - self.wt) / fr_us)
        if k > 0:
            self._silence(k, fr_us)
        if self.quiet_us > TAIL_S * 1e6 and not self.queue:
            self.wt, self.fadein, self.quiet_us = None, False, 0.0

    async def _writer(self):
        lead, t_lead, t_hb = int(1000 * DEFAULT_LEAD_MS), 0.0, 0.0
        while True:
            if self.queue or self.wt is not None:
                await asyncio.sleep(TICK_S)
            else:                                   # au repos : pas de réveil toutes les 4 ms (charge du Pi)
                self.wake.clear()
                try:
                    await asyncio.wait_for(self.wake.wait(), IDLE_S)
                except asyncio.TimeoutError:
                    pass
            mono = time.monotonic()
            if mono - t_lead > 0.5:
                lead, t_lead = self._lead_us(), mono
            if self.queue or self.wt is not None:   # une demi-période de dépôt d'avance : à l'heure en moyenne
                self._deposit(self.client.now_us() + lead + 500000 * TICK_S)
            if mono - t_hb > 0.2:
                t_hb = mono
                self.bus.heartbeat(apbus.RUNNING if self.wt is not None else apbus.STALL)

    # ------------------------------------------------------------ état, commandes

    async def _status(self):
        cmd_path, status_path = self.inst["cmd"], self.inst["status"]
        seen = cmd_sig(cmd_path)            # demande antérieure au démarrage : ignorée
        while True:
            try:
                sig = cmd_sig(cmd_path)
                if sig == seen or sig is None:
                    raise FileNotFoundError
                seen = sig
                with open(cmd_path) as f:
                    cmd = f.read().strip()
                if cmd == "pair":
                    self.client.open_pairing_window()
                    log.info("Fenêtre d'appairage ouverte : lancer l'appairage depuis Music Assistant")
                elif cmd == "cancel":
                    self.client.close_pairing_window()
                    await self.client.cancel_pairing()
                    self.pair_code = None
                elif cmd in ("play", "pause", "toggle"):
                    await self._transport(cmd)
            except OSError:
                pass
            c = self.client
            info = c.server_info
            st = {
                "t": time.time(), "version": VERSION, "index": self.inst["index"], "source": self.src,
                "name": self.name, "client_id": c.identity.peer_id,
                "playback": self.playback if c.connected else None,
                "can_play": self.transport("play") is not None, "can_pause": self.transport("pause") is not None,
                "port": self.port, "unpaired": self.unpaired, "rate": self.rate,
                "connected": bool(c.connected), "server": info.name if info and c.connected else None,
                "synced": bool(c.connected and c.is_time_synchronized()),
                "streaming": self.streaming, "since": self.since,
                "format": list(self.fmt) if self.streaming and self.fmt else None,
                "volume": self.volume, "muted": self.muted, "queued": len(self.queue),
                "output_delay_ms": self.state.get("output_delay_ms", 0.0),
                "pairing_window": c.pairing_window_open, "pairing_code": self.pair_code,
                "error": self.last_error, **self.stats,
            }
            try:
                write_atomic(status_path, json.dumps(st))
            except OSError:
                pass
            self.fresh = False
            for _ in range(20):                 # état chaque seconde ; demande de la page ou changement vus en 50 ms
                await asyncio.sleep(0.05)
                if self.fresh or cmd_sig(cmd_path) not in (seen, None):
                    break


async def main():
    logging.basicConfig(level=logging.INFO, format="%(levelname)s %(name)s: %(message)s")
    logging.getLogger("aiosendspin").setLevel(logging.INFO)
    player = Player(read_kv(CONF), int(os.environ.get("SENDSPIN_INDEX") or 1))
    task = asyncio.ensure_future(player.run())
    loop = asyncio.get_running_loop()
    for s in (signal.SIGTERM, signal.SIGINT):
        loop.add_signal_handler(s, task.cancel)
    try:
        await task
    except asyncio.CancelledError:
        pass
    if player.save_at is not None:                     # volume changé juste avant l'arrêt : gardé
        player._save_state(True)
    log.info("Arrêt du lecteur Sendspin")


if __name__ == "__main__":
    asyncio.run(main())
