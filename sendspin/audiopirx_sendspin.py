#!/usr/bin/env python3
"""Lecteur Sendspin : AudioPiRx devient un haut-parleur de Music Assistant.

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
- la ligne du temps reste continue : un écart de plus de 250 µs est rattrapé d'une trame par bloc, par un
  glissement fin (sans saut ni perte d'aigus), un écart de plus de 20 ms (saut, pause du serveur) remet la ligne à l'heure ;
- le volume et la sourdine de Music Assistant sont appliqués ici, avec une rampe (son intact à 100 %) ;
- il publie son état dans /dev/shm/audiopirx-sendspin.json et lit les demandes d'appairage de la page web dans
  /run/audiopirx-web/sendspin-cmd.
"""
import array
import asyncio
import collections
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
from aiosendspin.models.types import AudioCodec, PlayerCommand, Roles
from aiosendspin.noise import FileClientPairingStore, Identity, b64url_decode, b64url_encode

sys.path.insert(0, os.environ.get("AUDIOPIRX_LIB", "/usr/local/lib/audiopirx"))
import audiopirx_bus as apbus  # noqa: E402

try:
    import numpy as np
except ImportError:                     # volume calculé en Python pur (plus lent, mais suffisant)
    np = None

VERSION = "1.2.0"
CONF = os.environ.get("AUDIOPIRX_CONF", "/etc/default/audiopirx")
STATE_DIR = Path(os.environ.get("STATE_DIRECTORY", "/var/lib/audiopirx-sendspin"))
BUS_PATH = os.environ.get("AUDIOPIRX_SENDSPIN_BUS", "/run/audiopirx-sendspin/audio")
LEVEL = "/dev/shm/audiopirx-level"
STATUS = "/dev/shm/audiopirx-sendspin.json"
SAVE_DELAY_S = 5.0                    # volume : état écrit une fois, ce temps après le dernier changement
CMD = os.path.join(os.environ.get("AUDIOPIRX_WEB_RUN", "/run/audiopirx-web"), "sendspin-cmd")

TICK_S = 0.004                  # dépôt des trames toutes les 4 ms
EDGE_S = 0.002                  # trou dans le flux : fondus de 2 ms de part et d'autre du silence, sans clic
IDLE_S = 0.2                    # rien à jouer : réveil au premier bloc reçu, sinon pour le signe de vie du bus
RESYNC_US = 20000               # écart au-delà duquel la ligne du temps est remise à l'heure
NUDGE_US = 250                  # écart rattrapé d'une trame par bloc
DEFAULT_LEAD_MS = 25.0 + 8.0    # retard du moteur si son relevé manque (réserve Sendspin + tampon de la carte)
LATE_DROP_US = 50000            # bloc dont l'heure est passée de plus de 50 ms : abandonné
RAMP_S = 0.02                   # rampe de volume

log = logging.getLogger("audiopirx-sendspin")


def cmd_sig():
    try:
        st = os.stat(CMD)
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


def glide(pcm, add):
    """Une trame de plus ou de moins, répartie en douceur sur tout le bloc (ses 17 premières et dernières trames ne
    changent pas) : ni saut ni perte d'aigus. Grille 24 bits du flux commun."""
    x = np.frombuffer(bytes(pcm), "<i4").reshape(-1, 2)
    n, m = len(x), len(x) + (1 if add else -1)
    k = np.arange(m, dtype=np.float64)
    u = np.clip((k - 17) / (m - 35), 0.0, 1.0)
    pos = k - (0.5 - 0.5 * np.cos(np.pi * u)) * (1 if add else -1)
    i = np.floor(pos).astype(np.int64)
    f = (pos - i) * 256
    j = np.minimum(f.astype(np.int64), 255)
    f = (f - j)[:, None]
    c = TAPS[j] + (TAPS[j + 1] - TAPS[j]) * f
    src = x[np.clip(i[:, None] + np.arange(-15, 17), 0, n - 1)]            # trames voisines de chaque position
    y = np.clip(np.rint(np.einsum("ij,ijk->ik", c, src) / 256), -8388608, 8388607).astype(np.int64) * 256
    y[:17], y[-17:] = x[:17], x[-17:]
    return bytearray(y.astype("<i4").tobytes())                            # modifiable : fondus et volume sur place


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
    def __init__(self, conf):
        self.name = conf.get("SENDSPIN_NAME") or "AudioPiRx"
        self.port = int(conf.get("SENDSPIN_PORT") or 8928)
        self.unpaired = conf.get("SENDSPIN_UNPAIRED", "1") != "0"
        self.rate = int(conf.get("RX_RATE") or 48000)
        self.client = None
        self.bus = None
        self.queue = collections.deque()  # (heure de sortie, µs horloge locale ; trames int32 stéréo)
        self.wake = asyncio.Event()       # bloc reçu : le dépôt reprend son pas de 4 ms
        self.wt = None                    # heure de sortie de la prochaine trame déposée (ligne du temps)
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
            d = json.loads((STATE_DIR / "state.json").read_text())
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
            write_atomic(str(STATE_DIR / "state.json"), json.dumps(self.state), 0o600)
        except OSError as err:
            log.warning("État non enregistré : %s", err)

    def _target_gain(self):
        return 0.0 if self.muted else (self.volume / 100.0) ** 1.5

    # ------------------------------------------------------------ démarrage

    async def run(self):
        STATE_DIR.mkdir(parents=True, exist_ok=True)
        identity = load_identity(STATE_DIR / "identity.json")
        store = await FileClientPairingStore.open(STATE_DIR / "pairing.json")
        formats = [SupportedAudioFormat(codec=AudioCodec.PCM, channels=2, sample_rate=self.rate, bit_depth=b)
                   for b in (24, 16)]
        self.client = SendspinClient(
            identity=identity,
            client_name=self.name,
            roles=[Roles.PLAYER],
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
        self.client.add_disconnect_listener(lambda: self._stop("déconnexion"))

        self.bus = apbus.Writer(BUS_PATH, self.rate)
        listener = ClientListener(client_id=identity.peer_id, on_connection=self._on_connection,
                                  port=self.port, client_name=self.name)
        await listener.start()
        log.info("Lecteur Sendspin %s : « %s », identifiant %s, port %d, %d Hz, accès sans appairage %s",
                 VERSION, self.name, identity.peer_id, self.port, self.rate,
                 "autorisé" if self.unpaired else "refusé")
        tasks = [asyncio.create_task(t) for t in (self._writer(), self._status())]
        try:
            await asyncio.gather(*tasks)
        finally:
            unlink(STATUS)
            self.bus.close()
            await self.client.disconnect()
            await listener.stop()

    async def _on_connection(self, ws: web.WebSocketResponse):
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
        self.wt = None
        log.info("Flux Sendspin ouvert")

    def _stop(self, why):
        if self.streaming:
            log.info("Flux Sendspin fermé (%s)", why)
        self.streaming = False
        self.since = None
        self.queue.clear()
        self.wt = None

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
        else:                       # garde ce qui doit sortir avant l'instant donné (horloge du serveur)
            limit = self.client.compute_play_time(frm)
            while self.queue and self.queue[-1][0] >= limit:
                self.queue.pop()
        self.wt = None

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
        if lv:
            for s in lv.get("sources", []):
                if s.get("name") == "sendspin" and s.get("direct"):
                    return int(1000 * (float(s.get("reserve_ms", 25.0)) + float(lv.get("latency_ms", 8.0))))
        return int(1000 * DEFAULT_LEAD_MS)

    def _gap(self, n):
        """n trames de silence, dont les premières descendent depuis la dernière trame déposée (pas de marche)."""
        e = min(n, max(1, int(EDGE_S * self.rate)))
        l0, r0 = self.last
        head = b"".join(_FR2.pack(int(l0 * (1 - (k + 1) / (e + 1))), int(r0 * (1 - (k + 1) / (e + 1)))) for k in range(e))
        self.last = (0, 0)
        return head + bytes((n - e) * 8)

    def _put(self, pcm):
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
        if len(pcm) >= 8:
            self.last = _FR2.unpack_from(pcm, len(pcm) - 8)
        self.bus.write(pcm)

    async def _writer(self):
        lead, t_lead, t_hb = int(1000 * DEFAULT_LEAD_MS), 0.0, 0.0
        fr_us = 1e6 / self.rate
        while True:
            if self.queue:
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
            if mono - t_hb > 0.2:
                t_hb = mono
                self.bus.heartbeat(apbus.RUNNING if self.streaming and self.queue else apbus.STALL)
            if not self.queue:
                continue
            horizon = self.client.now_us() + lead
            while self.queue and self.queue[0][0] <= horizon:
                play, pcm = self.queue.popleft()
                n = len(pcm) // 8
                if play + n * fr_us < horizon - LATE_DROP_US:     # trop tard : il ne sortirait plus à l'heure
                    self.stats["late"] += 1
                    self.wt = None
                    continue
                err = None if self.wt is None else play - self.wt
                if err is None or abs(err) > RESYNC_US:
                    if err is not None:
                        self.stats["resyncs"] += 1
                        if err > 0 and err < 500000:              # trou : silence jusqu'au bloc, fondus autour
                            self.bus.write(self._gap(int(err / fr_us)))
                            self.fadein = True
                elif abs(err) > NUDGE_US and n > 4:               # une trame de plus (bloc en retard) ou de moins
                    pcm = nudge(pcm, err > 0)
                    self.stats["nudges"] += 1
                self._put(pcm)
                self.wt = play + n * fr_us

    # ------------------------------------------------------------ état, commandes

    async def _status(self):
        seen = cmd_sig()                    # demande antérieure au démarrage : ignorée
        while True:
            try:
                sig = cmd_sig()
                if sig == seen or sig is None:
                    raise FileNotFoundError
                seen = sig
                with open(CMD) as f:
                    cmd = f.read().strip()
                if cmd == "pair":
                    self.client.open_pairing_window()
                    log.info("Fenêtre d'appairage ouverte : lancer l'appairage depuis Music Assistant")
                elif cmd == "cancel":
                    self.client.close_pairing_window()
                    await self.client.cancel_pairing()
                    self.pair_code = None
            except OSError:
                pass
            c = self.client
            info = c.server_info
            st = {
                "t": time.time(), "version": VERSION, "name": self.name, "client_id": c.identity.peer_id,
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
                write_atomic(STATUS, json.dumps(st))
            except OSError:
                pass
            await asyncio.sleep(1.0)


async def main():
    logging.basicConfig(level=logging.INFO, format="%(levelname)s %(name)s: %(message)s")
    logging.getLogger("aiosendspin").setLevel(logging.INFO)
    player = Player(read_kv(CONF))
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
