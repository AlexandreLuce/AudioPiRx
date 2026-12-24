"""Page web dans un vrai navigateur sans écran (Chromium par Playwright), sans Pi : chaque onglet s'affiche sans erreur.

Le serveur de la page tourne sur un port libre avec des réglages temporaires ; le relevé du moteur est un relevé
réel (tests/data/level.json, pris sur le Pi de test), rafraîchi chaque seconde. Vérifie, pour chaque onglet (Console,
Statut, Sortie & zones, Plugins, Système) : aucune erreur JavaScript ni message d'erreur de la console, onglet
affiché et rempli, ni « NaN » ni « undefined » à l'écran ; puis la même chose à 360 px de large (téléphone).
Captures dans $AUDIOPIRX_SHOTS si la variable est donnée.

    pip install playwright && python3 -m playwright install chromium
    python3 tests/test_browser.py
"""
import http.client, json, os, shutil, socket, subprocess, sys, tempfile, threading, time

try:
    from playwright.sync_api import sync_playwright
except ImportError:
    print("info  Playwright absent (pip install playwright) : essai dans un navigateur non fait")
    sys.exit(0)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = tempfile.mkdtemp(prefix="audiopirx-browser-")
SHOTS = os.environ.get("AUDIOPIRX_SHOTS")
fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what, flush=True)
    fails += not ok


with socket.socket() as s:
    s.bind(("127.0.0.1", 0))
    PORT = s.getsockname()[1]
P = lambda *a: os.path.join(TMP, *a)                                       # noqa: E731
for d in ("run", "plugins", "pconf", "units", "upd", "updrun", "wifirun", "etc"):
    os.makedirs(P(d), exist_ok=True)
shutil.copy(os.path.join(ROOT, "conf", "audiopirx.conf"), P("conf"))
ENV = {**os.environ, "AUDIOPIRX_WEB_PORT": str(PORT), "AUDIOPIRX_WEB_BIND": "127.0.0.1",
       "AUDIOPIRX_WEB_RUN": P("run"), "AUDIOPIRX_CONF": P("conf"), "AUDIOPIRX_DSP_SAVED": P("dsp"),
       "AUDIOPIRX_EQ_SAVED": P("eq"), "AUDIOPIRX_LEVEL": P("level"), "AUDIOPIRX_AUTH": P("etc", "web-auth.json"),
       "AUDIOPIRX_PLUGINS": P("plugins"), "AUDIOPIRX_PLUGIN_CATALOG": os.path.join(ROOT, "plugins"),
       "AUDIOPIRX_PLUGIN_CONF_DIR": P("pconf"), "AUDIOPIRX_UNIT_DIR": P("units"),
       "AUDIOPIRX_UPDATE_CONF": P("update"), "AUDIOPIRX_UPDATE_LIB": P("upd"), "AUDIOPIRX_UPDATE_RUN": P("updrun"),
       "AUDIOPIRX_UPDATE_API": "http://127.0.0.1:9", "AUDIOPIRX_UPDATE_RAW": "http://127.0.0.1:9",
       "AUDIOPIRX_WIFI_CONF": P("wifi"), "AUDIOPIRX_WIFI_RUN": P("wifirun"), "AUDIOPIRX_BOOT_CONFIG": P("config.txt"),
       "PYTHONDONTWRITEBYTECODE": "1", "PYTHONIOENCODING": "utf-8"}
ENV.pop("AUDIOPIRX_WEB_PASSWORD", None)
ENV.pop("NOTIFY_SOCKET", None)

with open(os.path.join(ROOT, "tests", "data", "level.json"), encoding="utf-8") as f:
    LEVEL = json.load(f)
stop = threading.Event()


def level_loop():                                       # relevé « frais » : la page le croit vivant
    while not stop.is_set():
        LEVEL["t"] = time.time()
        with open(P("level.tmp"), "w", encoding="utf-8") as f:
            json.dump(LEVEL, f)
        os.replace(P("level.tmp"), P("level"))
        stop.wait(1.0)


threading.Thread(target=level_loop, daemon=True).start()
srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "web", "audiopirx_web.py")], env=ENV,
                       stdout=open(P("web.log"), "a", encoding="utf-8"), stderr=subprocess.STDOUT)
for _ in range(100):
    try:
        socket.create_connection(("127.0.0.1", PORT), timeout=0.2).close()
        break
    except OSError:
        time.sleep(0.1)

# mot de passe choisi par l'API (comme la page au premier démarrage) : cookie de session pour le navigateur
c = http.client.HTTPConnection("127.0.0.1", PORT, timeout=20)
c.request("POST", "/api/password", json.dumps({"action": "set", "password": "essai-navigateur"}),
          {"Host": f"127.0.0.1:{PORT}", "X-AudioPiRx": "1", "Content-Type": "application/json"})
r = c.getresponse()
r.read()
cookie = (r.getheader("Set-Cookie") or "").split(";", 1)[0]
check(r.status == 200 and cookie.startswith("apx_session="), "session ouverte pour le navigateur")

OVERFLOW = """() => {                         // éléments visibles qui dépassent à droite (les plus hauts dans l'arbre)
  const W = document.documentElement.clientWidth, out = [];
  for (const el of document.querySelectorAll("body *")) {
    const r = el.getBoundingClientRect();
    if (!r.width || r.right <= W + 1 || getComputedStyle(el).position === "fixed") continue;
    let p = el.parentElement, clipped = false;
    for (; p && p !== document.body; p = p.parentElement) {
      const o = getComputedStyle(p).overflowX;
      if (o === "auto" || o === "scroll" || o === "hidden") { clipped = true; break; }
    }
    if (clipped || out.some(x => x.el.contains(el))) continue;
    out.push({ el, txt: `${el.tagName.toLowerCase()}${el.id ? "#" + el.id : ""}${el.className && typeof el.className === "string" ? "." + el.className.trim().split(/\\s+/).join(".") : ""} +${Math.round(r.right - W)} px` });
  }
  return out.map(x => x.txt);
}"""
TABS = [("mix", "Console"), ("statut", "Statut"), ("sortie", "Sortie & zones"), ("plugins", "Plugins"),
        ("systeme", "Système")]
try:
    with sync_playwright() as pw:
        browser = pw.chromium.launch()
        for width, label in ((1280, "ordinateur"), (360, "téléphone")):
            ctx = browser.new_context(viewport={"width": width, "height": 900})
            name, val = cookie.split("=", 1)
            ctx.add_cookies([{"name": name, "value": val, "domain": "127.0.0.1", "path": "/"}])
            page = ctx.new_page()
            errs = []
            page.on("pageerror", lambda e, errs=errs: errs.append(f"exception : {e}"))
            page.on("console", lambda m, errs=errs: m.type == "error" and errs.append(f"console : {m.text}"))
            page.goto(f"http://127.0.0.1:{PORT}/", wait_until="load")
            page.wait_for_timeout(1500)
            for tab, title in TABS:
                errs.clear()
                page.click(f'button[data-tab="{tab}"]')
                page.wait_for_timeout(2500)                     # rafraîchissements de l'onglet (relevés, état)
                sec = page.locator(f"#tab-{tab}")
                shown = sec.is_visible()
                text = sec.inner_text() if shown else ""
                bad = [w for w in ("NaN", "undefined", "[object Object]") if w in text]
                # erreurs réseau attendues sans Pi : services absents (systemctl), GitHub injoignable
                real = [e for e in errs if "Failed to load resource" not in e]
                if SHOTS:
                    os.makedirs(SHOTS, exist_ok=True)
                    page.screenshot(path=os.path.join(SHOTS, f"{width}-{tab}.png"), full_page=True)
                check(shown and len(text) > 200 and not bad and not real,
                      f"{label} ({width} px), onglet {title} : affiché ({len(text)} caractères)"
                      + (f", à l'écran : {bad}" if bad else "") + (f", erreurs : {real[:3]}" if real else ""))
                if width == 360:
                    over = page.evaluate(OVERFLOW)
                    check(not over, f"téléphone, onglet {title} : rien ne dépasse en largeur"
                          + (f" ({'; '.join(over[:4])})" if over else ""))
            ctx.close()
        browser.close()
finally:
    stop.set()
    srv.terminate()
    srv.wait(5)
    if fails:
        print(open(P("web.log"), encoding="utf-8", errors="replace").read()[-3000:])
    shutil.rmtree(TMP, ignore_errors=True)

print("\nTout est bon : 0 échec(s)" if not fails else f"\nÀ corriger : {fails} échec(s)")
sys.exit(1 if fails else 0)
