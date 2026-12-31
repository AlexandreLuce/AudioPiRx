"""AudioPiRx : frontal de la page web (port 80), sans droits, bibliothèque standard uniquement.

Le service de la page (audiopirx_web.py) tourne en root : il pilote les services, la carte son, les plugins, le
Wi-Fi, les mises à jour. Il n'écoute plus le réseau, seulement un socket local (AUDIOPIRX_WEB_SOCKET, 0660) ouvert au
groupe de ce frontal. Le frontal, utilisateur audiopirx-page sans autre droit que le port 80 :
- vérifie le nom d'hôte (« DNS rebinding »), renvoie vers la page en point d'accès de secours (portail captif) ;
- tient l'accès (audiopirx_auth.py : mot de passe, sessions, essais limités ; il est seul à écrire leur fichier) ;
- sert la page elle-même (index.html), les vumètres de la console (/api/level, 8 fois par seconde : fichier du
  moteur lisible par tous, sans passer par root ; avec ?bands=1, une demande par seconde passe, pour que la page
  réclame au moteur les niveaux par bande) et répond aux pages des plugins (/api/auth) ;
- vérifie le mot de passe redemandé pour permettre l'installation hors catalogue et pour les réglages d'usine
  (en-tête X-AudioPiRx-Password) ;
- transmet le reste au service de la page, une requête admise à la fois : sans cookie ni en-tête Authorization, avec
  X-AudioPiRx-Front (et l'adresse du client), en-têtes de confiance venus du réseau retirés. Les jetons des plugins
  (X-AudioPiRx-Token) passent tels quels : le service de la page les vérifie lui-même.
Une requête du réseau n'atteint donc root qu'une fois admise, et jamais avec des en-têtes mal formés, un corps plus
grand que permis ou une connexion laissée ouverte.
"""
import http.client, json, os, signal, socket, sys, threading, time
from http.server import ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import audiopirx_web as web                      # noqa: E402
import audiopirx_auth as auth                    # noqa: E402
import audiopirx_plugins as plugins              # noqa: E402

SOCK = os.environ.get("AUDIOPIRX_WEB_SOCKET", "/run/audiopirx-web/api.sock")
TIMEOUT = 150                                     # opérations longues de la page (redémarrage d'un service…)
LOCAL_GET = {"/", "/index.html", "/api/session", "/api/auth"}
ACCESS = {"/api/login", "/api/logout", "/api/password"}
HOP = {"connection", "keep-alive", "proxy-connection", "proxy-authenticate", "proxy-authorization", "te", "trailer",
       "transfer-encoding", "upgrade", "content-length", "expect"}
TRUSTED = {"x-audiopirx-front", "x-audiopirx-client", "x-audiopirx-password"}
DROP_IN = HOP | TRUSTED | {"cookie", "authorization"}
DROP_OUT = HOP | {"server", "date"} | {k.lower() for k, _ in web.SEC_HEADERS}


class UnixConnection(http.client.HTTPConnection):
    def __init__(self, path, timeout):
        super().__init__("localhost", timeout=timeout)
        self.unix_path = path

    def connect(self):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(self.timeout)
        try:
            s.connect(self.unix_path)
        except OSError:
            s.close()
            raise
        self.sock = s


class Front(web.H):
    BEHIND = False
    bands_t = -10.0                             # dernière demande de niveaux par bande passée à la page (toutes connexions)

    def check_token(self, tok):
        return True                             # vérifié par le service de la page, qui tient les jetons

    def do_GET(self):
        if self.captive() or not self.guard():
            return
        path, _, qs = self.path.partition("?")
        if path in LOCAL_GET:
            return super().do_GET()
        if path == "/api/level" and not self.headers.get("X-AudioPiRx-Token"):   # jeton : vérifié par la page
            if "bands=1" in qs.split("&") and time.monotonic() - Front.bands_t >= 1:
                Front.bands_t = time.monotonic()
                return self.forward(None)       # même réponse ; seule la page (root) écrit la demande pour le moteur
            return self.send(200, web.level_reply())
        return self.forward(None)

    def do_POST(self):
        if not self.guard():
            return
        token = self.headers.get("X-AudioPiRx-Token")
        if not token and self.headers.get("X-AudioPiRx") != "1":      # bloque les requêtes venues d'un autre site
            self.close_connection = True
            return self.send(403, {"error": "en-tête X-AudioPiRx manquant"})
        if self.path in ACCESS:
            return super().do_POST()
        limit = plugins.MAX_ZIP if self.path == "/api/plugins/upload" else 1 << 19
        try:
            n = int(self.headers.get("Content-Length", 0) or 0)
        except ValueError:
            n = -1
        if not 0 <= n <= limit:
            self.close_connection = True                 # même réponse que la page elle-même
            return self.send(400, {"error": "requête trop grande"})
        data, left = [], n
        while left > 0:
            buf = self.rfile.read(min(left, 1 << 16))
            if not buf:
                break
            data.append(buf)
            left -= len(buf)
        if left:
            self.close_connection = True
            return self.send(400, {"error": "envoi interrompu"})
        body, extra = b"".join(data), {}
        if self.path in ("/api/plugins", "/api/backup/factory") and not token:
            try:
                b = json.loads(body or b"{}")
            except (ValueError, RecursionError):
                b = None
            again = isinstance(b, dict) and ((self.path == "/api/backup/factory" and b.get("confirm") == "usine")
                                             or (b.get("action") == "url_policy" and b.get("allow") is True))
            if again and auth.mode() == "password":
                ip = self.client_address[0]     # action sensible : mot de passe redonné
                if auth.wait_for(ip):
                    return self.send(429, {"error": "trop d'essais, réessayez plus tard"})
                if not auth.check_password(b.get("current")):
                    auth.failed(ip)
                    return self.send(403, {"error": "mot de passe incorrect"})
                auth.succeeded(ip)
                extra["X-AudioPiRx-Password"] = "ok"
        return self.forward(body, extra)

    def forward(self, body, extra=None):
        hdr = {k: v for k, v in self.headers.items() if k.lower() not in DROP_IN}
        hdr.update({"X-AudioPiRx-Front": "1", "X-AudioPiRx-Client": self.client_address[0], **(extra or {})})
        if body is not None:
            hdr["Content-Length"] = str(len(body))
        c = UnixConnection(SOCK, TIMEOUT)
        try:
            c.request(self.command, self.path, body=body, headers=hdr)
            r = c.getresponse()
            data, status, headers = r.read(), r.status, r.getheaders()
        except (OSError, http.client.HTTPException):
            return self.send(502, {"error": "le service de la page (audiopirx-web) ne répond pas"})
        finally:
            c.close()
        self.send_response(status)
        for k, v in headers:
            if k.lower() == "content-security-policy":  # plus stricte pour les images des plugins
                self.csp = v
            if k.lower() not in DROP_OUT:
                self.send_header(k, v)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.csp = None
        if self.command != "HEAD":
            self.wfile.write(data)


def main():
    print(f"AudioPiRx, frontal de la page {web.VERSION} sur le port {web.PORT} (service de la page : {SOCK})",
          flush=True)
    signal.signal(signal.SIGTERM, lambda *a: sys.exit(0))
    ThreadingHTTPServer.daemon_threads = True
    srv = ThreadingHTTPServer((os.environ.get("AUDIOPIRX_WEB_BIND", "0.0.0.0"), web.PORT), Front)
    threading.Thread(target=web.watchdog, daemon=True).start()     # s'interroge lui-même sur le port
    srv.serve_forever()


if __name__ == "__main__":
    main()
