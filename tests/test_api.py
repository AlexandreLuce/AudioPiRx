"""Page web de bout en bout : serveur lancé sur un port libre avec des fichiers de réglages temporaires, sans Pi.

Vérifie chaque adresse GET et POST, les refus (sans en-tête X-AudioPiRx, sans mot de passe, mauvais nom d'hôte,
jeton de plugin faux), le mot de passe (premier choix, session, changement, essais limités, survie au redémarrage),
les plugins hors catalogue (examen, paquets refusés, interdiction), les écritures sûres (copie .bak reprise) et la
sauvegarde puis sa restauration à l'identique.

    python3 tests/test_api.py
    python3 tests/test_api.py --frontal     # la même chose à travers le frontal sans droits (audiopirx_front.py),
                                           # page sur son socket local, comme sur le Pi ; essais du frontal en plus
"""
import base64, http.client, io, json, os, re, shutil, socket, subprocess, sys, tempfile, threading, time, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = tempfile.mkdtemp(prefix="audiopirx-api-")
fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what, flush=True)
    fails += not ok


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


PORT = free_port()
P = lambda *a: os.path.join(TMP, *a)                                       # noqa: E731
for d in ("run", "plugins", "pconf", "units", "upd", "updrun", "wifirun", "etc"):
    os.makedirs(P(d), exist_ok=True)
with open(P("conf"), "w", encoding="utf-8") as f:
    f.write("# réglages de test\nRX_CHANNELS=2\nRX_OUTPUT=dac\nVBAN_ENABLED=0\nSNAP_HOST=192.168.7.42\n"
            "AIRPLAY_PASSWORD=secret-airplay-123\n")
with open(P("update"), "w", encoding="utf-8") as f:
    f.write('UPDATE_CHECK="0"\nUPDATE_TOKEN="github_pat_jetonessai1234567890"\n')
ENV = {**os.environ, "AUDIOPIRX_WEB_PORT": str(PORT), "AUDIOPIRX_WEB_BIND": "127.0.0.1",
       "AUDIOPIRX_WEB_RUN": P("run"), "AUDIOPIRX_CONF": P("conf"), "AUDIOPIRX_DSP_SAVED": P("dsp"),
       "AUDIOPIRX_EQ_SAVED": P("eq"), "AUDIOPIRX_LEVEL": P("level"), "AUDIOPIRX_ALSA_CONF": P("alsa"), "AUDIOPIRX_RATE_WAIT": "1.5",
       "AUDIOPIRX_AUTH": P("etc", "web-auth.json"),
       "AUDIOPIRX_PLUGINS": P("plugins"), "AUDIOPIRX_PLUGIN_CATALOG": os.path.join(ROOT, "plugins"),
       "AUDIOPIRX_PLUGIN_CONF_DIR": P("pconf"), "AUDIOPIRX_UNIT_DIR": P("units"),
       "AUDIOPIRX_UPDATE_CONF": P("update"), "AUDIOPIRX_UPDATE_LIB": P("upd"), "AUDIOPIRX_UPDATE_RUN": P("updrun"),
       "AUDIOPIRX_UPDATE_API": "http://127.0.0.1:9", "AUDIOPIRX_UPDATE_RAW": "http://127.0.0.1:9",
       "AUDIOPIRX_WIFI_CONF": P("wifi"), "AUDIOPIRX_WIFI_RUN": P("wifirun"), "AUDIOPIRX_BOOT_CONFIG": P("config.txt"),
       "PYTHONDONTWRITEBYTECODE": "1", "PYTHONIOENCODING": "utf-8"}
ENV.pop("AUDIOPIRX_WEB_PASSWORD", None)
ENV.pop("NOTIFY_SOCKET", None)
FRONT = "--frontal" in sys.argv
if FRONT:
    if os.name == "nt":
        print("--frontal : socket Unix, Linux seulement")
        sys.exit(0)
    ENV["AUDIOPIRX_WEB_SOCKET"] = P("run", "api.sock")
SRV = None
FRONT_SRV = None


def start():
    global SRV, FRONT_SRV
    log = open(P("web.log"), "a", encoding="utf-8")
    SRV = subprocess.Popen([sys.executable, os.path.join(ROOT, "web", "audiopirx_web.py")], env=ENV,
                           stdout=log, stderr=subprocess.STDOUT)
    if FRONT:
        for _ in range(100):                # page prête : son socket accepte (comme After= et Type=notify sur le Pi)
            try:
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as u:
                    u.connect(ENV["AUDIOPIRX_WEB_SOCKET"])
                break
            except OSError:
                time.sleep(0.1)
        FRONT_SRV = subprocess.Popen([sys.executable, os.path.join(ROOT, "web", "audiopirx_front.py")], env=ENV,
                                     stdout=log, stderr=subprocess.STDOUT)
    for _ in range(100):
        try:
            socket.create_connection(("127.0.0.1", PORT), timeout=0.2).close()
            return
        except OSError:
            time.sleep(0.1)
    raise SystemExit("la page web ne démarre pas : " + open(P("web.log"), encoding="utf-8", errors="replace").read()[-2000:])


def stop():
    for p in (FRONT_SRV, SRV):
        if p is None or p.poll() is not None:
            continue
        p.terminate()
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()


def req(method, path, body=None, cookie=None, page=True, headers=None, raw=None):
    """(code, json ou octets, en-têtes) ; page=True : en-tête X-AudioPiRx comme la page."""
    c = http.client.HTTPConnection("127.0.0.1", PORT, timeout=30)
    h = {"Host": f"127.0.0.1:{PORT}"}
    if page:
        h["X-AudioPiRx"] = "1"
    if cookie:
        h["Cookie"] = cookie
    h.update(headers or {})
    data = raw if raw is not None else (json.dumps(body).encode() if body is not None else None)
    if data is not None:
        h.setdefault("Content-Type", "application/json")
    c.request(method, path, data, h)
    r = c.getresponse()
    b = r.read()
    c.close()
    try:
        b = json.loads(b)
    except ValueError:
        pass
    return r.status, b, r


def cookie_of(r):
    sc = r.getheader("Set-Cookie") or ""
    return sc.split(";", 1)[0], sc


def unix_req(method, path, headers=None, body=None):
    """Requête envoyée tout droit au socket de la page, sans le frontal."""
    c = http.client.HTTPConnection("localhost", timeout=30)
    c.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    c.sock.connect(ENV["AUDIOPIRX_WEB_SOCKET"])
    c.request(method, path, body, headers or {})
    r = c.getresponse()
    b = r.read()
    c.close()
    try:
        b = json.loads(b)
    except ValueError:
        pass
    return r.status, b


def front_checks():
    """Frontal : seul chemin vers la page ; en-têtes de confiance du réseau retirés ; socket fermé aux autres."""
    stop()
    start()                                 # essais limités plus haut : adresse débloquée (gardée en mémoire)
    code, _, r = req("POST", "/api/password", {"action": "set", "password": "frontal-mdp1"})
    ck = cookie_of(r)[0]
    check(code == 200, "frontal : mot de passe choisi")
    code, _ = unix_req("GET", "/api/status")
    check(code == 403, f"socket de la page sans le frontal (pas d'en-tête X-AudioPiRx-Front) : refusé ({code})")
    code, b = unix_req("GET", "/api/status", {"X-AudioPiRx-Front": "1", "Host": "localhost"})
    check(code == 200 and "services" in b, "socket de la page : requête du frontal servie")
    code, _ = unix_req("POST", "/api/password", {"X-AudioPiRx-Front": "1", "X-AudioPiRx": "1",
                                                  "Content-Type": "application/json", "Content-Length": "34"},
                       b'{"action":"open","current":"x123"}')
    check(code == 404, f"socket de la page : mot de passe jamais changé derrière le frontal ({code})")
    code, _, _ = req("GET", "/api/status", headers={"X-AudioPiRx-Front": "1", "X-AudioPiRx-Client": "127.0.0.9"})
    check(code == 401, "en-tête X-AudioPiRx-Front venu du réseau : sans effet, session toujours exigée")
    code, _, _ = req("POST", "/api/plugins", {"action": "url_policy", "allow": True, "current": "faux-mdp"},
                     cookie=ck, headers={"X-AudioPiRx-Password": "ok"})
    check(code == 403, f"installation hors catalogue : X-AudioPiRx-Password venu du réseau ignoré ({code})")
    code, b, _ = req("POST", "/api/plugins", {"action": "url_policy", "allow": True, "current": "frontal-mdp1"},
                     cookie=ck)
    check(code == 200 and b.get("url_install") is True, f"installation hors catalogue : bon mot de passe ({code})")
    req("POST", "/api/plugins", {"action": "url_policy", "allow": False}, cookie=ck)
    code, _, _ = req("GET", "/api/status", headers={"X-AudioPiRx-Token": "faux-jeton"})
    check(code == 403, "jeton de plugin faux : passé par le frontal, refusé par la page")
    code, b, r = req("GET", "/api/status", cookie=ck)
    check(code == 200 and r.getheader("X-Frame-Options") == "DENY"
          and len(r.msg.get_all("X-Frame-Options") or []) == 1, "réponse transmise : en-têtes de sécurité une fois")
    code, b, _ = req("GET", "/api/level", cookie=ck)
    check(code == 200 and isinstance(b, dict), "vumètres servis par le frontal, avec session")
    code, _, _ = req("GET", "/api/level")
    check(code == 401, "vumètres : session exigée")
    flag = P("run", "bands")
    time.sleep(1.1)                         # une demande passe à la page par seconde
    if os.path.exists(flag):
        os.remove(flag)
    req("GET", "/api/level", cookie=ck)
    code, _, _ = req("GET", "/api/level?bands=1")
    quiet = not os.path.exists(flag)
    code2, b, _ = req("GET", "/api/level?bands=1", cookie=ck)
    made = os.path.exists(flag)
    if made:
        os.remove(flag)
    code3, b3, _ = req("GET", "/api/level?bands=1", cookie=ck)
    check(quiet and code == 401 and code2 == code3 == 200 and set(b) == set(b3) and made and not os.path.exists(flag),
          "niveaux par bande à travers le frontal : session exigée, demande passée à la page, une fois par seconde au plus")
    code, _, _ = req("GET", "/api/level", headers={"X-AudioPiRx-Token": "faux-jeton"})
    check(code == 403, "vumètres avec un jeton faux : transmis, refusé par la page")
    code, b, r = req("GET", "/api/diagnostic", cookie=ck)
    check(code == 200 and "attachment" in (r.getheader("Content-Disposition") or ""),
          "réponse transmise : pièce jointe (rapport de diagnostic)")
    with socket.create_connection(("127.0.0.1", PORT), timeout=10) as c:       # corps annoncé, jamais envoyé
        c.sendall(f"POST /api/eq HTTP/1.1\r\nHost: 127.0.0.1\r\nX-AudioPiRx: 1\r\nCookie: {ck}\r\n"
                  f"Content-Length: {600 << 10}\r\n\r\n".encode())
        head = c.recv(200)
    check(head.startswith(b"HTTP/1.1 400"), "corps trop grand : arrêté au frontal, sans le lire")
    st = os.stat(ENV["AUDIOPIRX_WEB_SOCKET"])
    check(st.st_mode & 0o777 == 0o660, f"socket de la page : 0660 ({oct(st.st_mode & 0o777)})")
    SRV.terminate()
    SRV.wait(10)
    code, b, _ = req("GET", "/api/status", cookie=ck)
    check(code == 502, f"page arrêtée : le frontal répond 502 ({code})")
    code, b, _ = req("GET", "/api/session")
    check(code == 200, "page arrêtée : le frontal sert encore l'accès")


GETS = ["/api/status", "/api/dsp", "/api/eq", "/api/update", "/api/level", "/api/zones", "/api/plugins",
        "/api/console", "/api/siren", "/api/plugins/log?id=peq", "/api/system", "/api/wifi", "/api/backup", "/api/backup/export",
        "/api/diagnostic"]

try:
    start()

    # ------------------------------------------------ premier démarrage : aucun mot de passe encore choisi
    code, b, _ = req("GET", "/")
    check(code == 200 and b"<html" in (b if isinstance(b, bytes) else b""), "page servie sans session")
    code, b, _ = req("GET", "/api/session")
    check(code == 200 and b.get("mode") == "unset" and not b.get("logged"), "premier démarrage : accès à choisir")
    code, b, _ = req("GET", "/api/status")
    check(code == 401 and b.get("auth") == "unset", "réglages refusés tant qu'aucun choix n'est fait")
    code, _, r = req("GET", "/api/status", page=False)
    check(code == 401 and not r.getheader("WWW-Authenticate"), "pas de fenêtre « Basic » du navigateur")
    code, _, _ = req("POST", "/api/password", {"action": "set", "password": "motdepasse1"}, page=False)
    check(code == 403, "choix du mot de passe sans X-AudioPiRx : refusé (autre site)")
    code, b, _ = req("POST", "/api/password", {"action": "set", "password": "court"})
    check(code == 400, "mot de passe trop court refusé")
    code, b, r = req("POST", "/api/password", {"action": "set", "password": "motdepasse1"})
    ck, sc = cookie_of(r)
    check(code == 200 and ck.startswith("apx_session=") and len(ck) > 30, "mot de passe choisi : session ouverte")
    check("HttpOnly" in sc and "SameSite=Strict" in sc and "Path=/" in sc, "cookie HttpOnly, SameSite=Strict")
    st = json.load(open(P("etc", "web-auth.json"), encoding="utf-8"))
    raw = open(P("etc", "web-auth.json"), encoding="utf-8").read()
    check(st["mode"] == "password" and "motdepasse1" not in raw and len(st["hash"]) == 64,
          "fichier d'accès : empreinte scrypt seulement, jamais le mot de passe")
    check(ck.split("=", 1)[1] not in raw, "fichier d'accès : jeton de session absent (seulement son empreinte)")
    check(os.path.isfile(P("etc", "web-auth.json.bak")), "fichier d'accès : copie de secours")
    if os.name == "posix":
        check(os.stat(P("etc", "web-auth.json")).st_mode & 0o077 == 0, "fichier d'accès lisible par son seul propriétaire")
    code, _, _ = req("POST", "/api/password", {"action": "open"})
    check(code == 401, "sans session, impossible de retirer le mot de passe")

    # ------------------------------------------------ chaque adresse GET : avec session, sans, avec un faux cookie
    for path in GETS:
        code, b, _ = req("GET", path, cookie=ck)
        check(code == (404 if "log?id=" in path else 200), f"GET {path} avec session ({code})")
        code, _, _ = req("GET", path)
        check(code == 401, f"GET {path} sans session : refusé ({code})")
    _, b, _ = req("GET", "/api/plugins", cookie=ck)
    cats = [c for c, _ in b.get("categories", [])]
    img = {p["id"]: p.get("image") for p in b.get("catalog", [])}
    check(len(cats) >= 5 and len(img) >= 12 and all(img.values()) and all(p["category"] in cats for p in b["catalog"]),
          f"catalogue : {len(img)} plugins, chacun avec sa catégorie et son illustration")
    code, svg, r = req("GET", "/api/plugins/image?id=siren&v=1", cookie=ck, page=False)
    csp = r.getheader("Content-Security-Policy") or ""
    check(code == 200 and r.getheader("Content-Type", "").startswith("image/svg+xml") and b"<svg" in svg
          and "default-src 'none'" in csp and "sandbox" in csp and "script-src" not in csp,
          f"illustration servie, ouverte seule elle ne peut rien exécuter ({code}, {csp[:60]})")
    for q in ("nexistepas", "../web", "..%2f..%2fetc", ""):
        code, _, _ = req("GET", f"/api/plugins/image?id={q}", cookie=ck)
        check(code == 404, f"illustration de « {q} » : 404 ({code})")
    code, _, _ = req("GET", "/api/plugins/image?id=siren")
    check(code == 401, "illustration sans session : refusée")
    code, b, r = req("GET", "/", cookie=ck)
    check("sandbox" not in (r.getheader("Content-Security-Policy") or ""), "page : règle de sécurité propre, pas celle des illustrations")
    code, b, _ = req("POST", "/api/siren", {"gate": 1}, cookie=ck)
    check(code == 409 and "Sirène" in b.get("error", ""), "sirène sans son plugin : refusée, rien ne sonne")
    _, b, _ = req("GET", "/api/level", cookie=ck)
    check(b.get("siren") is False, "relevé rapide de la console : état de la sirène")
    codes = [req("GET", "/api/synth", cookie=ck)[0], req("POST", "/api/synth", {"preset": 1}, cookie=ck)[0], req("GET", "/api/synth")[0]]
    codes += [req("GET", "/api/bass33", cookie=ck)[0], req("POST", "/api/bass33", {"run": 1}, cookie=ck)[0], req("GET", "/api/bass33")[0]]
    check(codes == [409, 409, 401] * 2, f"synthé, basse acid sans leur plugin : refusés ; sans session : refusés ({codes})")
    codes = [req("GET", "/api/beat88", cookie=ck)[0], req("POST", "/api/beat88", {"run": 1}, cookie=ck)[0], req("GET", "/api/beat88")[0]]
    check(codes == [409, 409, 401], f"boîte à rythmes sans son plugin : refusé ; sans session : refusé ({codes})")
    codes = [req("GET", "/api/sampler", cookie=ck)[0], req("POST", "/api/sampler", {"run": 1}, cookie=ck)[0], req("GET", "/api/sampler")[0]]
    check(codes == [409, 409, 401], f"sampler sans son plugin : refusé ; sans session : refusé ({codes})")
    before = os.path.exists(P("run", "bands"))
    code, b2, _ = req("GET", "/api/level?bands=1", cookie=ck)
    check(not before and code == 200 and set(b2) == set(b) and os.path.exists(P("run", "bands")),
          f"relevé avec ?bands=1 : même réponse, niveaux par bande demandés au moteur ({code})")
    code, _, _ = req("POST", "/api/siren", {"chip": 0}, cookie=ck)
    check(code == 409 and not os.path.exists(P("run", "chip")), "son 8 bits sans le plugin : refusé, rien de joué")
    with open(P("run", "eq"), "w", encoding="utf-8") as f:             # comme si le plugin était en marche
        f.write("SIR_ON=1\nCHP_PITCH=500\n")
    codes = [req("POST", "/api/siren", {"chip": n}, cookie=ck)[0] for n in (-1, 9, "2", 1.5, True, None, [1])]
    codes += [req("POST", "/api/siren", {"chip": 0, "mode": m}, cookie=ck)[0] for m in ("hold", 1, None, {})]
    check(set(codes) == {400} and not os.path.exists(P("run", "chip")), f"son 8 bits, numéro ou mode invalide : 400, rien de joué ({codes})")
    code, b, _ = req("POST", "/api/siren", {"chip": 2}, cookie=ck)
    check(code == 409 and "8 bits" in b.get("error", ""), f"son mémorisé que le plugin ne publie pas : refusé ({code})")
    code, b, _ = req("POST", "/api/siren", {"chip": 0, "mode": "toggle"}, cookie=ck)
    _, held, _ = req("GET", "/api/siren", cookie=ck)
    code2, _, _ = req("POST", "/api/siren", {"chip": 0, "mode": "stop"}, cookie=ck)
    _, off, _ = req("GET", "/api/siren", cookie=ck)
    check((code, code2, b.get("chp_pitch"), held.get("chip"), off.get("chip")) == (200, 200, 500, True, False),
          "son 8 bits en cours : maintenu, puis arrêté")
    os.unlink(P("run", "eq"))
    _, b, _ = req("POST", "/api/eq", {"sir_on": 1, "dly_on": 1, "lim_on": 1, "flt2_freq": 90}, cookie=ck)
    check((b["sir_on"], b["dly_on"], b["lim_on"], b["flt2_freq"]) == (0, 0, 1, 90), "traitements en service : décidés par les plugins, pas par une requête")
    _, b, _ = req("POST", "/api/eq", {"mix_on": 1, "mix_bypass": 0, "mix_b_dly": 33, "mix_c_level": -90, "mix_flt_pos": 1}, cookie=ck)
    _, g, _ = req("GET", "/api/eq", cookie=ck)
    want = {"mix_on": 0, "mix_bypass": 0, "mix_b_dly": 33, "mix_c_level": -40, "mix_flt_pos": 1}
    check({k: b[k] for k in want} == want == {k: g[k] for k in want}, "mixage : réglages bornés et relus, mise en service refusée à une requête")
    _, b, _ = req("GET", "/api/console", cookie=ck)
    check("mixer" in b and not b["mixer"], "console : pas de carte Mixage sans son plugin")
    code, _, _ = req("GET", "/api/status", cookie="apx_session=" + "x" * 43)
    check(code == 401, "faux cookie refusé")
    code, _, _ = req("GET", "/api/wifi/scan", cookie=ck)
    check(code in (200, 409), f"GET /api/wifi/scan avec session ({code})")
    code, _, _ = req("GET", "/api/nexistepas", cookie=ck)
    check(code == 404, "adresse inconnue : 404")
    code, _, _ = req("GET", "/api/status", cookie=ck, headers={"Host": "attaquant.example"})
    check(code == 421, "nom d'hôte inconnu refusé (DNS rebinding)")
    code, b, _ = req("GET", "/api/auth", headers={"X-AudioPiRx-Host": f"127.0.0.1:{PORT}"})
    check(code == 401, "/api/auth (pages des plugins) sans session : refusé")
    code, b, _ = req("GET", "/api/auth", cookie=ck, headers={"X-AudioPiRx-Host": f"127.0.0.1:{PORT}"})
    check(code == 200 and b.get("password") is True, "/api/auth avec la session de la page : accepté")
    code, _, _ = req("GET", "/api/auth", cookie=ck, headers={"X-AudioPiRx-Host": "attaquant.example"})
    check(code == 421, "/api/auth : nom d'hôte inconnu refusé")

    # ------------------------------------------------ scripts : en-tête Basic
    basic = lambda pw: {"Authorization": "Basic " + base64.b64encode(f"ha:{pw}".encode()).decode()}   # noqa: E731
    code, _, _ = req("GET", "/api/status", headers=basic("motdepasse1"))
    check(code == 200, "Basic avec le mot de passe : accepté")
    code, _, _ = req("GET", "/api/status", headers=basic("faux"))
    check(code == 401, "Basic avec un faux mot de passe : refusé")

    # ------------------------------------------------ page d'un plugin : essais comptés par visiteur
    def visitor(ip, pw):
        return req("GET", "/api/auth", headers={**basic(pw), "X-AudioPiRx-Host": f"127.0.0.1:{PORT}", "X-AudioPiRx-Client": ip})[0]
    codes = [visitor("192.0.2.7", f"faux{i}") for i in range(5)]
    check(codes == [401] * 5 and visitor("192.0.2.7", "motdepasse1 ") == 401, "page d'un plugin : un visiteur se trompe cinq fois")
    check(visitor("192.0.2.8", "motdepasse1") == 200, "page d'un plugin : un autre visiteur n'est pas bloqué")
    code, _, _ = req("GET", "/api/status", headers={"Authorization": "Basic " + base64.b64encode(b"autre:motdepasse1").decode()})
    check(code == 200, "page elle-même : pas bloquée non plus")
    code = req("GET", "/api/auth", headers={"Authorization": "Basic " + base64.b64encode(b"x:motdepasse1").decode(),
                                            "X-AudioPiRx-Host": f"127.0.0.1:{PORT}", "X-AudioPiRx-Client": "192.0.2.7"})[0]
    check(code == 401, "page d'un plugin : ce visiteur-là attend, même avec le bon mot de passe")
    prog = ("import types, audiopirx_web as w\n"
            "for a in ('192.0.2.9', '127.0.0.1'):\n"
            "    print(w.H.client_key(types.SimpleNamespace(client_address=(a, 1), headers={'X-AudioPiRx-Client': '192.0.2.10'})))\n")
    r = subprocess.run([sys.executable, "-c", prog], env=dict(ENV, PYTHONPATH=os.path.join(ROOT, "web")), capture_output=True, text=True,
                       timeout=30)
    check(r.stdout.split("\n")[:2] == ["192.0.2.9", "plugin 192.0.2.10"],
          f"adresse du visiteur : crue d'un plugin du Pi, jamais du réseau ({r.stdout!r} {r.stderr[-200:]})")

    # ------------------------------------------------ POST : chaque adresse, refusée sans en-tête, sans session, jeton faux
    POSTS = [("/api/dsp", {"zone1_volume_db": -6}), ("/api/zones", {"zone1_volume_db": -6}),
             ("/api/eq", {"geq_3": 2}), ("/api/siren", {"gate": 1}), ("/api/source", {"id": "vban", "enabled": 0}),
             ("/api/plugins", {"action": "nimporte"}), ("/api/update", {"action": "nimporte"}),
             ("/api/service", {"action": "nimporte"}), ("/api/power", {"action": "nimporte"}),
             ("/api/wifi", {"action": "nimporte"}), ("/api/sendspin", {"cmd": "nimporte"}),
             ("/api/backup/import", {"audiopirx": "autre"}), ("/api/backup/factory", {"confirm": "non"})]
    for path, body in POSTS:
        code, _, _ = req("POST", path, body, cookie=ck, page=False)
        check(code == 403, f"POST {path} sans X-AudioPiRx : refusé ({code})")
        code, _, _ = req("POST", path, body)
        check(code == 401, f"POST {path} sans session : refusé ({code})")
        code, _, _ = req("POST", path, body, page=False, headers={"X-AudioPiRx-Token": "faux" * 8})
        check(code == 403, f"POST {path} avec un jeton de plugin faux : refusé ({code})")
        code, b, _ = req("POST", path, body, cookie=ck)
        check(code not in (401, 403, 500), f"POST {path} avec session : traité ({code} {str(b)[:60]})")
    code, b, _ = req("POST", "/api/dsp", {"zone1_volume_db": -7.5, "zone1_source": "airplay"}, cookie=ck)
    check(code == 200 and b.get("zone1_volume_db") == -7.5 and b.get("zone1_source") == "airplay", "réglage appliqué")
    _, b, _ = req("GET", "/api/dsp", cookie=ck)
    check(b.get("zone1_volume_db") == -7.5, "réglage relu")

    # ------------------------------------------------ trois lecteurs Sendspin : sources A, B, C ; appairage, lecture / pause
    mix3 = {"zone1_source": "sendspin", "zone1_mix_source": "sendspin2", "zone1_mix2_source": "sendspin3"}
    code, b, _ = req("POST", "/api/dsp", mix3, cookie=ck)
    check(code == 200 and all(b.get(k) == v for k, v in mix3.items()), "trois lecteurs Sendspin choisis comme sources A, B et C")
    req("POST", "/api/dsp", {"zone1_source": "airplay", "zone1_mix_source": "none", "zone1_mix2_source": "none"}, cookie=ck)
    _, b, _ = req("GET", "/api/status", cookie=ck)
    ids = [x["id"] for x in b.get("sources", [])]
    check(all(x in ids for x in ("sendspin", "sendspin2", "sendspin3")) and set(b.get("sendspin", {})) == set(ids) & {
        "sendspin", "sendspin2", "sendspin3"}, f"/api/status : trois sources Sendspin et l'état de chaque lecteur ({ids})")
    hl, nt = b.get("health") or {}, b.get("network") or {}
    check(hl.get("state") in ("ok", "warn", "bad") and any(f["id"] == "engine" for f in hl.get("flows", []))
          and nt.get("link") in ("ethernet", "wifi", "ap", "none") and "ping" in nt, f"/api/status : santé et connexion ({hl.get('state')}, {nt})")
    code, b, _ = req("POST", "/api/wifi", {"action": "radio", "on": "oui"}, cookie=ck)
    check(code in (400, 409), f"Wi-Fi, marche et arrêt : valeur fausse refusée, ou Pi sans Wi-Fi ({code} {b})")
    cmdfile = lambda sid: P("run", f"{sid}-cmd")   # noqa: E731
    code, _, _ = req("POST", "/api/sendspin", {"cmd": "toggle", "id": "sendspin2"}, cookie=ck)
    check(code == 200 and open(cmdfile("sendspin2")).read() == "toggle\n" and not os.path.exists(cmdfile("sendspin"))
          and not os.path.exists(cmdfile("sendspin3")), "lecture / pause : demande déposée pour le lecteur 2 seul")
    code, _, _ = req("POST", "/api/sendspin", {"cmd": "pair"}, cookie=ck)
    check(code == 200 and open(cmdfile("sendspin")).read() == "pair\n", "appairage sans « id » : lecteur 1, comme avant")
    code, _, _ = req("POST", "/api/sendspin", {"cmd": "play", "id": "sendspin3"}, cookie=ck)
    check(code == 200 and open(cmdfile("sendspin3")).read() == "play\n", "lecture demandée au lecteur 3")
    code, _, _ = req("POST", "/api/sendspin", {"cmd": "toggle", "id": "../dsp"}, cookie=ck)
    check(code == 400 and open(P("run", "dsp")).read().count("ZONE1_SOURCE") == 1, "lecteur inconnu : refusé, rien d'écrit ailleurs")
    code, _, _ = req("POST", "/api/dac", {"action": "extra", "extras": "hw:0"}, cookie=ck)
    check(code == 400, f"cartes supplémentaires : liste mal formée refusée ({code})")
    code, b, _ = req("POST", "/api/dac", {"action": "extra", "extras": [{"card": "absente", "channels": 2}]}, cookie=ck)
    check(code == 400 and "absente" in str(b.get("error")), f"cartes supplémentaires : carte absente refusée ({code})")
    # Fréquence de sortie : sans moteur, aucun relevé à la nouvelle fréquence, l'ancienne revient ; avec lui, elle reste
    rate_of = lambda: dict(x.split("=", 1) for x in open(P("conf"), encoding="utf-8").read().splitlines() if re.match(r"\w+=", x))   # noqa: E731
    check("RX_RATE" not in rate_of(), "réglage de fréquence absent au départ : 48 kHz par défaut")
    with open(P("conf"), "a", encoding="utf-8") as f:
        f.write("\nRX_BUFSIZE=1024\nRX_PERIOD=256\n")
    was = {"RX_RATE": "48000", "RX_BUFSIZE": "1024", "RX_PERIOD": "256"}
    code, b, _ = req("POST", "/api/dac", {"action": "rate", "rate": 12345}, cookie=ck)
    check(code == 400 and "kHz" in str(b.get("error")), f"fréquence hors liste : refusée ({code})")
    code, b, _ = req("POST", "/api/dac", {"action": "rate", "rate": 96000}, cookie=ck)
    check(code == 409 and "retour à 48 kHz" in str(b.get("error")) and {k: rate_of()[k] for k in was} == was
          and "rate 48000" in open(P("alsa"), encoding="utf-8").read(), f"fréquence que la carte ne prend pas : l'ancienne remise ({code} {b.get('error')})")
    halt = threading.Event()

    def engine():                                  # moteur simulé : son relevé suit la fréquence réglée
        while not halt.wait(0.2):
            try:
                with open(P("level.new"), "w") as f:
                    json.dump({"t": time.time(), "rate": int(rate_of()["RX_RATE"])}, f)
                os.replace(P("level.new"), P("level"))
            except (OSError, KeyError):            # Windows : fichier lu par l'autre au même instant ; au tour suivant
                pass
    threading.Thread(target=engine, daemon=True).start()
    code, b, _ = req("POST", "/api/dac", {"action": "rate", "rate": 96000}, cookie=ck)
    now = rate_of()
    check(code == 200 and b["rate"]["now"] == 96000 and now["RX_RATE"] == "96000" and int(now["RX_PERIOD"]) == 2 * int(was["RX_PERIOD"])
          and open(P("alsa"), encoding="utf-8").read().count("rate 96000;") == 8, f"96 kHz : réglage, tampon et sorties ALSA ({code})")
    code, b, _ = req("POST", "/api/dac", {"action": "rate", "rate": 48000}, cookie=ck)
    check(code == 200 and {k: rate_of()[k] for k in was} == was, "retour à 48 kHz : réglages d'avant")
    halt.set()
    code, _, _ = req("POST", "/api/dsp", raw=b"{" * 10, cookie=ck)
    check(code == 400, "JSON illisible : 400")
    code, _, _ = req("POST", "/api/dsp", raw=b" " * (1 << 17), cookie=ck)
    check(code == 400, "requête trop grande : 400")

    # ------------------------------------------------ rapport de diagnostic : rien de privé
    code, dg, r = req("GET", "/api/diagnostic", cookie=ck)
    dg = dg if isinstance(dg, bytes) else json.dumps(dg).encode()
    txt = dg.decode("utf-8", "replace")
    check(code == 200 and "attachment" in (r.getheader("Content-Disposition") or "") and "===== Réglages" in txt
          and "RX_CHANNELS=2" in txt and "===== Services" in txt, f"diagnostic : fichier texte complet ({len(dg)} octets)")
    check("secret-airplay-123" not in txt and "AIRPLAY_PASSWORD=***" in txt and "jetonessai" not in txt
          and "192.168.7.42" not in txt and "motdepasse1" not in txt,
          "diagnostic : mots de passe, jetons et adresses IP retirés")

    # ------------------------------------------------ sauvegarde puis restauration à l'identique
    code, exp, _ = req("GET", "/api/backup/export", cookie=ck)
    check(code == 200 and exp.get("audiopirx") == "configuration" and exp["dsp"]["zone1_volume_db"] == -7.5,
          "sauvegarde exportée")
    req("POST", "/api/dsp", {"zone1_volume_db": -30, "zone1_source": "spotify", "out1_hp": 200}, cookie=ck)
    req("POST", "/api/eq", {"geq_5": -4}, cookie=ck)
    code, b, _ = req("POST", "/api/backup/import", exp, cookie=ck)
    check(code == 200 and b.get("ok"), f"sauvegarde restaurée ({code})")
    _, d2, _ = req("GET", "/api/dsp", cookie=ck)
    _, e2, _ = req("GET", "/api/eq", cookie=ck)
    _, exp2, _ = req("GET", "/api/backup/export", cookie=ck)
    check(d2 == exp["dsp"], "zones, mixage et matrice : identiques à la sauvegarde")
    check({k: v for k, v in e2.items() if k in exp["eq"]} == exp["eq"], "égaliseurs : identiques à la sauvegarde")
    check({k: v for k, v in exp2.items() if k != "exported"} == {k: v for k, v in exp.items() if k != "exported"},
          "nouvelle sauvegarde identique à la première")

    # ------------------------------------------------ requêtes mal formées : une réponse, jamais une connexion coupée
    codes = [req("POST", "/api/zones", raw=b"[" * 60000, cookie=ck)[0], req("POST", "/api/source", {"id": [], "enabled": 1}, cookie=ck)[0],
             req("POST", "/api/zones", raw=b'{"zone1_volume_db": 1' + b"0" * 400 + b"}", cookie=ck)[0],
             req("POST", "/api/backup/factory", raw=b"[" * 60000, cookie=ck)[0]]
    check(codes == [400, 500, 200, 400], f"requêtes mal formées (imbrication, mauvais type, nombre démesuré) : réponse claire ({codes})")

    # ------------------------------------------------ plugins hors catalogue : examen, paquets refusés, interdiction
    def zipped(manifest):
        bio = io.BytesIO()
        with zipfile.ZipFile(bio, "w") as z:
            z.writestr("demo/plugin.json", json.dumps(manifest))
            z.writestr("demo/main.py", "print('demo')\n")
        return bio.getvalue()
    good = zipped({"id": "demo", "name": "Démo", "version": "1.0", "exec": ["python3", "main.py"], "api": ["zones"]})
    bad = zipped({"id": "demo", "name": "Démo", "version": "1.0", "exec": ["python3", "main.py"],
                  "apt": ["python3-numpy", "openssh-server"]})
    code, b, _ = req("POST", "/api/plugins/upload", raw=good, cookie=ck, headers={"Content-Type": "application/zip"})
    I = b.get("inspect") or {}
    check(code == 200 and I.get("id") == "demo" and I.get("api") == ["zones"] and len(I.get("sha256", "")) == 64,
          "archive examinée sans être installée : nom, droits, empreinte")
    check(not os.path.exists(P("plugins", "demo")), "rien d'installé avant confirmation")
    code, b, _ = req("POST", "/api/plugins/upload", raw=bad, cookie=ck, headers={"Content-Type": "application/zip"})
    I2 = b.get("inspect") or {}
    check(code == 200 and I2.get("apt_refused") == ["openssh-server"], "paquet Debian hors liste signalé")
    code, b, _ = req("POST", "/api/plugins", {"action": "install", "sha256": I2.get("sha256")}, cookie=ck)
    check(code == 400 and "openssh-server" in b.get("error", ""), "installation refusée : paquet hors liste")
    code, b, _ = req("POST", "/api/plugins", {"action": "install", "sha256": "0" * 64}, cookie=ck)
    check(code == 400, "empreinte inconnue : refusée")
    code, b, _ = req("POST", "/api/plugins", {"action": "install", "url": "https://example.com/p.zip"}, cookie=ck)
    check(code == 400, "adresse sans examen : refusée")
    code, b, _ = req("POST", "/api/plugins", {"action": "url_policy", "allow": False}, cookie=ck)
    check(code == 200, "installation hors catalogue interdite")
    _, b, _ = req("GET", "/api/plugins", cookie=ck)
    check(b.get("url_install") is False, "interdiction lue par la page")
    code, _, _ = req("POST", "/api/plugins/upload", raw=good, cookie=ck, headers={"Content-Type": "application/zip"})
    check(code == 403, "archive refusée quand c'est interdit")
    code, _, _ = req("POST", "/api/plugins", {"action": "inspect", "url": "https://example.com/p.zip"}, cookie=ck)
    check(code == 403, "adresse refusée quand c'est interdit")
    code, _, _ = req("POST", "/api/plugins", {"action": "url_policy", "allow": True}, cookie=ck)
    check(code == 403, "réautoriser sans le mot de passe : refusé")
    code, _, _ = req("POST", "/api/plugins", {"action": "url_policy", "allow": True, "current": "motdepasse1"}, cookie=ck)
    check(code == 200, "réautoriser avec le mot de passe : accepté")

    # ------------------------------------------------ réglages d'usine : confirmés, mot de passe redonné, plugins retirés
    os.makedirs(P("plugins", "faux1"), exist_ok=True)
    with open(P("plugins", "faux1", "plugin.json"), "w", encoding="utf-8") as f:
        json.dump({"id": "faux1", "name": "Faux plugin", "version": "1.0", "exec": ["python3", "main.py"]}, f)
    req("POST", "/api/dsp", {"zone1_volume_db": -12, "zone1_source": "airplay"}, cookie=ck)
    req("POST", "/api/eq", {"geq_5": -4}, cookie=ck)
    code, _, _ = req("POST", "/api/backup/factory", {"confirm": "usine"}, cookie=ck)
    check(code == 403, f"réglages d'usine sans le mot de passe : refusés ({code})")
    code, _, _ = req("POST", "/api/backup/factory", {"confirm": "usine", "current": "faux-mdp"}, cookie=ck)
    check(code == 403, f"réglages d'usine, mot de passe faux : refusés ({code})")
    code, _, _ = req("POST", "/api/backup/factory", {"current": "motdepasse1"}, cookie=ck)
    check(code == 400, f"réglages d'usine sans confirmation : refusés ({code})")
    _, d0, _ = req("GET", "/api/dsp", cookie=ck)
    check(d0.get("zone1_volume_db") == -12, "rien de changé par les refus")
    code, b, _ = req("POST", "/api/backup/factory", {"confirm": "usine", "current": "motdepasse1"}, cookie=ck)
    rep = " | ".join(m for _, m in b.get("report", [])) if isinstance(b, dict) else str(b)
    check(code == 200 and "Faux plugin" in rep, f"réglages d'usine appliqués ({code} : {rep[:160]})")
    _, d3, _ = req("GET", "/api/dsp", cookie=ck)
    _, e3, _ = req("GET", "/api/eq", cookie=ck)
    _, pl, _ = req("GET", "/api/plugins", cookie=ck)
    check(d3.get("zone1_volume_db") == 0 and d3.get("zone1_source") == "auto" and e3.get("geq_5") == 0,
          "zones, matrice et égaliseurs : valeurs d'installation")
    check(not os.path.exists(P("plugins", "faux1")) and pl.get("url_install") is False,
          "plugins retirés, installation hors catalogue de nouveau interdite")
    check(os.path.isfile(P("etc", "web-auth.json")) and req("GET", "/api/status", cookie=ck)[0] == 200,
          "accès à la page gardé (même mot de passe, même session)")
    code, _, _ = req("POST", "/api/backup/import", exp, cookie=ck)     # réglages d'avant, pour la suite
    check(code == 200, "sauvegarde remise après les réglages d'usine")

    # ------------------------------------------------ connexion, changement, autres appareils, redémarrage
    code, _, r = req("POST", "/api/login", {"password": "motdepasse1"})
    ck2 = cookie_of(r)[0]
    check(code == 200 and ck2 != ck, "connexion d'un second appareil")
    _, b, _ = req("GET", "/api/session", cookie=ck)
    check(b.get("logged") and b.get("sessions") == 2, "deux appareils connectés")
    stop()
    start()                                                         # redémarrage de la page : sessions gardées
    code, _, _ = req("GET", "/api/status", cookie=ck2)
    check(code == 200, "session gardée après redémarrage de la page")
    code, b, _ = req("POST", "/api/password", {"action": "logout_others"}, cookie=ck)
    check(code == 200 and b.get("closed") == 1, "autres appareils déconnectés")
    code, _, _ = req("GET", "/api/status", cookie=ck2)
    check(code == 401, "session de l'autre appareil fermée")
    code, b, _ = req("POST", "/api/password", {"action": "set", "password": "nouveaumdp2", "current": "faux"}, cookie=ck)
    check(code == 403, "changement sans le bon mot de passe actuel : refusé")
    code, _, r = req("POST", "/api/password", {"action": "set", "password": "nouveaumdp2", "current": "motdepasse1"}, cookie=ck)
    ck3 = cookie_of(r)[0]
    check(code == 200 and ck3.startswith("apx_session="), "mot de passe changé")
    code, _, _ = req("GET", "/api/status", cookie=ck)
    check(code == 401, "ancienne session fermée par le changement")
    codes = [req("GET", "/api/status", headers=basic(pw))[0] for pw in ("motdepasse1", "nouveaumdp2")]
    check(codes == [401, 200], f"Basic : ancien mot de passe refusé aussitôt, nouveau accepté ({codes})")
    code, _, _ = req("GET", "/api/status", cookie=ck3)
    check(code == 200, "nouvelle session valable")
    code, _, r = req("POST", "/api/logout", {}, cookie=ck3)
    check(code == 200 and "Max-Age=0" in (r.getheader("Set-Cookie") or ""), "déconnexion : cookie effacé")
    code, _, _ = req("GET", "/api/status", cookie=ck3)
    check(code == 401, "session fermée par la déconnexion")

    # ------------------------------------------------ écritures sûres : réglage vide au démarrage -> copie .bak
    stop()
    check(os.path.isfile(P("dsp.bak")), "réglages : copie de secours .bak écrite")
    open(P("dsp"), "w").close()                                     # coupure pendant l'écriture : fichier vide
    shutil.rmtree(P("run"))
    os.makedirs(P("run"))
    start()
    code, _, r = req("POST", "/api/login", {"password": "nouveaumdp2"})
    ck4 = cookie_of(r)[0]
    _, d3, _ = req("GET", "/api/dsp", cookie=ck4)
    check(d3 == exp["dsp"], "réglages vides : copie de secours reprise, pas les réglages d'usine")

    # ------------------------------------------------ essais limités (en dernier : l'adresse reste bloquée)
    codes = [req("POST", "/api/login", {"password": f"faux{i}"})[0] for i in range(6)]
    check(codes[:5] == [403] * 5 and codes[5] == 429, f"5 essais faux puis attente ({codes})")
    code, b, _ = req("POST", "/api/login", {"password": "nouveaumdp2"})
    check(code == 429 and b.get("wait", 0) >= 1, "même le bon mot de passe attend la fin du blocage")
    code, _, _ = req("GET", "/api/status", headers=basic("nouveaumdp2"))
    check(code == 401, "Basic bloqué aussi pendant l'attente")
    code, _, _ = req("GET", "/api/status", cookie=ck4)
    check(code == 200, "session déjà ouverte : pas bloquée")

    # ------------------------------------------------ mot de passe effacé en ligne de commande, page en marche
    subprocess.run([sys.executable, os.path.join(ROOT, "web", "audiopirx_auth.py"), "--reset"], env=ENV,
                   capture_output=True, timeout=30)
    _, b, _ = req("GET", "/api/session")
    check(b.get("mode") == "unset", f"--reset vu tout de suite par la page en marche ({b.get('mode')})")

    if FRONT:
        front_checks()
finally:
    if SRV and SRV.poll() is None:
        stop()
    if fails:
        print(open(P("web.log"), encoding="utf-8", errors="replace").read()[-3000:])
    shutil.rmtree(TMP, ignore_errors=True)

print(f"\n{'Tout est bon' if not fails else 'À corriger'} : {fails} échec(s)")
sys.exit(1 if fails else 0)
