"""Page web dans un vrai navigateur sans écran (Chromium par Playwright), sans Pi : chaque onglet s'affiche sans erreur.

Le serveur de la page tourne sur un port libre avec des réglages temporaires ; le relevé du moteur est un relevé
réel (tests/data/level.json, pris sur le Pi de test), rafraîchi chaque seconde. Vérifie, pour chaque onglet (Console,
Statut, Sortie & zones, Plugins, Système) : aucune erreur JavaScript ni message d'erreur de la console, onglet
affiché et rempli, ni « NaN » ni « undefined » à l'écran ; la console avec tous les plugins de traitement en marche
(cartes, gestes, envois) ; puis la même chose à 360 px de large (téléphone).
Captures dans $AUDIOPIRX_SHOTS si la variable est donnée.

    pip install playwright && python3 -m playwright install chromium
    python3 tests/test_browser.py            # ou une seule largeur : 1280, 360 (deux essais en parallèle)
"""
import http.client, json, os, re, shutil, socket, subprocess, sys, tempfile, threading, time

try:
    from playwright.sync_api import sync_playwright
except ImportError:
    print("info  Playwright absent (pip install playwright) : essai dans un navigateur non fait")
    sys.exit(0)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = tempfile.mkdtemp(prefix="audiopirx-browser-")
SHOTS = os.environ.get("AUDIOPIRX_SHOTS")
SIZES = [x for x in ((1280, "ordinateur"), (360, "téléphone")) if not sys.argv[1:] or str(x[0]) in sys.argv[1:]]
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
       "AUDIOPIRX_EQ_SAVED": P("eq"), "AUDIOPIRX_LEVEL": P("level"), "AUDIOPIRX_ALSA_CONF": P("alsa"),
       "AUDIOPIRX_AUTH": P("etc", "web-auth.json"),
       "AUDIOPIRX_PLUGINS": P("plugins"), "AUDIOPIRX_PLUGIN_CATALOG": os.path.join(ROOT, "plugins"),
       "AUDIOPIRX_PLUGIN_CONF_DIR": P("pconf"), "AUDIOPIRX_UNIT_DIR": P("units"),
       "AUDIOPIRX_UPDATE_CONF": P("update"), "AUDIOPIRX_UPDATE_LIB": P("upd"), "AUDIOPIRX_UPDATE_RUN": P("updrun"),
       "AUDIOPIRX_UPDATE_API": "http://127.0.0.1:9", "AUDIOPIRX_UPDATE_RAW": "http://127.0.0.1:9",
       "AUDIOPIRX_WIFI_CONF": P("wifi"), "AUDIOPIRX_WIFI_RUN": P("wifirun"), "AUDIOPIRX_BOOT_CONFIG": P("config.txt"),
       "AUDIOPIRX_SENDSPIN_STATUS_DIR": P("run"), "PYTHONDONTWRITEBYTECODE": "1", "PYTHONIOENCODING": "utf-8"}
ENV.pop("AUDIOPIRX_WEB_PASSWORD", None)
ENV.pop("NOTIFY_SOCKET", None)

with open(os.path.join(ROOT, "tests", "data", "level.json"), encoding="utf-8") as f:
    LEVEL = json.load(f)
stop = threading.Event()


def level_loop():                                       # relevé « frais » : la page le croit vivant
    while not stop.is_set():
        LEVEL["t"] = time.time()
        try:                                             # le moteur joue à la fréquence réglée dans la page
            with open(P("conf"), encoding="utf-8") as f:
                LEVEL["rate"] = int(re.search(r"^RX_RATE=(\d+)", f.read(), re.M).group(1))
        except (OSError, AttributeError):
            pass
        with open(P("level.tmp"), "w", encoding="utf-8") as f:
            json.dump(LEVEL, f)
        try:
            os.replace(P("level.tmp"), P("level"))
        except PermissionError:                          # Windows : la page est en train de le lire ; au tour suivant
            pass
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
A11Y = """(root) => {                      // accessibilité d'un onglet : noms, curseurs, contrastes
  const sec = document.querySelector(root), vis = el => el.getClientRects().length && getComputedStyle(el).visibility !== "hidden";
  const desc = el => `${el.tagName.toLowerCase()}${el.id ? "#" + el.id : ""}${el.className && typeof el.className === "string" ? "." + el.className.trim().split(/\\s+/).slice(0, 2).join(".") : ""}`;
  const txt = el => (el.textContent || "").replace(/\\s+/g, " ").trim();
  const name = el => {
    if ((el.getAttribute("aria-label") || "").trim()) return el.getAttribute("aria-label").trim();
    const lb = el.getAttribute("aria-labelledby");
    if (lb) { const t = lb.split(/\\s+/).map(i => txt(document.getElementById(i) || document.createElement("i"))).join(" ").trim(); if (t) return t; }
    if (el.labels && el.labels.length) { const t = [...el.labels].map(txt).join(" ").trim(); if (t) return t; }
    if (["BUTTON", "A", "SUMMARY"].includes(el.tagName) || el.getAttribute("role") === "button") {
      const t = txt(el) || [...el.querySelectorAll("img[alt]")].map(i => i.alt).join(" ").trim(); if (t) return t; }
    return (el.getAttribute("title") || el.getAttribute("placeholder") || "").trim();
  };
  const noname = [], sliders = {}, badslider = [];
  for (const el of sec.querySelectorAll('button, a[href], summary, input:not([type=hidden]), select, textarea, [role=slider], [role=button], [tabindex]:not([tabindex="-1"])')) {
    if (!vis(el) || el.disabled) continue;
    const n = name(el);
    if (!n) noname.push(desc(el));
    if (el.getAttribute("role") === "slider") {
      sliders[n] = (sliders[n] || 0) + 1;
      if (!["aria-valuemin", "aria-valuemax", "aria-valuenow"].every(a => el.hasAttribute(a))) badslider.push(desc(el) + " " + n);
    }
  }
  const dup = Object.entries(sliders).filter(([, c]) => c > 1).map(([n, c]) => `${n} ×${c}`);
  // contrastes : couleur du texte sur le fond réel (fonds semi-transparents empilés ; dégradé : sa première couleur)
  const rgba = s => { const m = (s || "").match(/rgba?\\(([^)]+)\\)/); if (!m) return null; const v = m[1].split(/[ ,\\/]+/).filter(Boolean).map(Number); return [v[0], v[1], v[2], v.length > 3 ? v[3] : 1]; };
  const over = (a, b) => [0, 1, 2].map(i => a[i] * a[3] + b[i] * (1 - a[3])).concat(1);
  const bgOf = el => {
    const stack = [];
    for (let p = el; p; p = p.parentElement) {
      const cs = getComputedStyle(p);
      let c = rgba(cs.backgroundColor);
      if ((!c || c[3] === 0) && cs.backgroundImage && cs.backgroundImage !== "none") c = rgba(cs.backgroundImage);
      if (c && c[3] > 0) { stack.push(c); if (c[3] >= 1) break; }
    }
    let b = [255, 255, 255, 1];
    for (let i = stack.length - 1; i >= 0; i--) b = over(stack[i], b);
    return b;
  };
  const lum = c => { const f = v => { v /= 255; return v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; }; return 0.2126 * f(c[0]) + 0.7152 * f(c[1]) + 0.0722 * f(c[2]); };
  const low = {};
  for (const el of sec.querySelectorAll("*")) {
    if (!vis(el) || el.closest("svg")) continue;
    if (![...el.childNodes].some(n => n.nodeType === 3 && n.textContent.trim())) continue;
    const cs = getComputedStyle(el), bg = bgOf(el); let fg = rgba(cs.color);
    if (!fg) continue;
    fg = over(fg, bg);
    const L1 = lum(fg), L2 = lum(bg), ratio = (Math.max(L1, L2) + 0.05) / (Math.min(L1, L2) + 0.05);
    const size = parseFloat(cs.fontSize), big = size >= 24 || (size >= 18.66 && +cs.fontWeight >= 700);
    if (ratio < (big ? 3 : 4.5)) {
      const k = `${cs.color} sur ${bg.slice(0, 3).map(Math.round).join(",")} (${ratio.toFixed(2)})`;
      (low[k] = low[k] || []).push(desc(el) + " « " + txt(el).slice(0, 24) + " »");
    }
  }
  return { noname, badslider, dup, low: Object.entries(low).map(([k, v]) => `${k} : ${v.length} × ${v[0]}`) };
}"""
KEYS = """() => {                              // élément qui a le focus clavier : nom, repère visible
  const el = document.activeElement; if (!el || el === document.body) return null;
  const cs = getComputedStyle(el);
  const shadow = c => { const b = getComputedStyle(c).boxShadow; return b && b !== "none"; };
  const ring = (cs.outlineStyle !== "none" && parseFloat(cs.outlineWidth) > 0) || shadow(el)
    || [...el.querySelectorAll(".fcap")].some(shadow);
  return { tag: el.tagName.toLowerCase() + (el.id ? "#" + el.id : "") + (el.dataset.tab ? "[" + el.dataset.tab + "]" : ""), ring };
}"""
CARDS = {"peq": "peqCard", "eq10": "geqCard", "filter": "fltCard", "siren": "sirCard", "synth": "synCard", "bass33": "tbCard", "beat88": "t8Card", "sampler": "smpCard", "delay": "dlyCard", "echo": "fxCard",
         "mixer": "mxrCard"}


CURVE = """() => {                             // courbe du paramétrique : somme à 100 et 1000 Hz (dB), tracés et points
  const P = $("#peqCurve").getAttribute("d").slice(1).split("L").map(p => p.split(" ").map(Number));
  const at = f => Math.round(pyd(P.reduce((a, b) => Math.abs(b[0] - pfx(f)) < Math.abs(a[0] - pfx(f)) ? b : a)[1]) * 10) / 10;
  return { n: P.length, bad: P.flat().some(v => !isFinite(v)), db: [at(100), at(1000)],
    one: $$(".pone").map(p => p.getAttribute("d") ? 1 : 0).join(""), dots: $$(".pdot").map(d => d.getAttribute("class").slice(5)).join() };
}"""
PEQ_FITS = """() => {                          // dessin à l'échelle 1:1, textes dans le cadre
  const r = $("#peqSvg").getBoundingClientRect(), v = $("#peqSvg").viewBox.baseVal;
  return r.height >= 180 && Math.abs(r.width - v.width) < 3
    && $$("#peqSvg text").every(t => { const q = t.getBoundingClientRect(); return q.left >= r.left - 1 && q.right <= r.right + 1; });
}"""
BANDS = """() => $$("[data-bl]").map(e => {       // hauteur de chaque bargraphe, 0 à 100 : 4 bandes, puis 10
  const h = e.getBoundingClientRect().height, m = e.firstElementChild.getBoundingClientRect().height;
  return Math.round(100 - m / h * 100); })"""


def equalisers(page, eq, width):
    """Courbe du paramétrique (bandes, somme, points) et bargraphes des deux égaliseurs, aux deux largeurs."""
    flag = P("run", "bands")
    page.evaluate("""() => setEq({ b1_shelf: 1, b1_gain: 0, b2_gain: 6, b2_freq: 1000, b2_q: 1, b3_gain: -4, b3_freq: 5000, b4_gain: 0 })""")
    page.wait_for_timeout(200)
    a = page.evaluate(CURVE)
    page.evaluate("() => setEq({ b2_byp: 1, b3_kill: 1 })")
    page.wait_for_timeout(200)
    b = page.evaluate(CURVE)
    # à 1 kHz : les +6 dB de la bande 2, moins le peu que la cloche de 5 kHz y retire ; bande 2 hors service : elle seule reste
    check(a["n"] == 201 and not a["bad"] and 5.5 < a["db"][1] <= 6 and abs(a["db"][0]) < .2 and a["one"] == "0110"
          and a["dots"] == ",,," and b["one"] == "0010" and b["db"][1] < 0 and b["dots"] == ",off,kill," and page.evaluate(PEQ_FITS),
          f"courbe du paramétrique ({width} px) : bandes et somme tracées, hors service et kill marqués ({a}, {b})")
    page.evaluate("() => setEq({ b2_byp: 0, b3_kill: 0, b2_gain: 0, b3_gain: 0 })")
    page.wait_for_timeout(200)

    pt = page.locator('.pdot[data-pd="2"] .pt')                    # point glissé : fréquence et gain, sur le serveur aussi
    pt.scroll_into_view_if_needed()
    r = pt.bounding_box()
    x, y = r["x"] + r["width"] / 2, r["y"] + r["height"] / 2
    page.mouse.move(x, y)
    page.mouse.down()
    page.mouse.move(x + 40, y - 40, steps=6)
    mid = page.evaluate(CURVE)["one"]                              # la courbe suit pendant le geste
    page.mouse.up()
    page.wait_for_timeout(300)
    e = eq()
    page.locator('.pdot[data-pd="2"]').focus()
    page.keyboard.press("ArrowDown")
    page.wait_for_timeout(300)
    e2 = eq()
    check(e["b2_freq"] > 1100 and 3 <= e["b2_gain"] <= 12 and mid == "0100" and e2["b2_gain"] == e["b2_gain"] - .5,
          f"point de la bande 2 glissé ({width} px) : {e['b2_freq']:g} Hz, {e['b2_gain']:g} dB, courbe en direct ; "
          f"flèche bas : {e2['b2_gain']:g} dB")

    # bargraphes : à plat sans mesure, à la hauteur du relevé (-66 à -6 dBFS), puis retombée douce
    zero = page.evaluate(BANDS)
    LEVEL.update(bands_zone=2, pbands=[-36, -21, -120, -6], bands=[-66 + 6 * i for i in range(10)])
    try:
        page.wait_for_function("""() => $('[data-bl="p4"] .m').style.height === "0.0%" """, timeout=4000)
    except Exception:                                              # signalé par la vérification qui suit
        pass
    up, title = page.evaluate(BANDS), page.locator('[data-bl="g1"]').get_attribute("title") or ""
    if SHOTS:
        page.evaluate("() => setEq({ b1_gain: 4, b3_gain: -5, b4_gain: 3 })")
        page.wait_for_timeout(500)
        for c in ("peqCard", "geqCard"):
            page.locator("#" + c).screenshot(path=os.path.join(SHOTS, f"{width}-{c}.png"))
        page.evaluate("() => setEq({ b1_gain: 0, b3_gain: 0, b4_gain: 0 })")
    want = [50, 75, 0, 100] + [10 * i for i in range(10)]
    check(not any(zero) and len(up) == 14 and all(abs(u - v) <= 2 for u, v in zip(up, want)) and "zone 2" in title and os.path.exists(flag),
          f"bargraphes des 4 et 10 bandes ({width} px) : hauteur du relevé, zone dite ({up}, « {title} »)")
    LEVEL.update(pbands=[-120] * 4, bands=[-120] * 10)
    seen = []
    for _ in range(80):                                            # 60 dB à 30 dB/s : 2 s, après le relevé suivant (1 s)
        seen.append(page.evaluate(BANDS)[3])
        if not seen[-1]:
            break
        page.wait_for_timeout(60)
    check(seen[-1] == 0 and len([v for v in seen if 5 < v < 95]) >= 5 and seen == sorted(seen, reverse=True)
          and not any(page.evaluate(BANDS)), f"bargraphes ({width} px) : retombée progressive jusqu'à rien ({seen[::6]})")
    for c in ("peqCard", "geqCard"):                               # cartes repliées : plus de demande au moteur
        page.evaluate("c => mixFold($('#' + c), true)", c)
    page.wait_for_timeout(700)
    if os.path.exists(flag):
        os.remove(flag)
    page.wait_for_timeout(1300)
    shut = not os.path.exists(flag)
    for c in ("peqCard", "geqCard"):
        page.evaluate("c => mixFold($('#' + c), false)", c)
    page.wait_for_timeout(1000)
    check(shut and os.path.exists(flag), f"bargraphes ({width} px) : mesure demandée seulement cartes ouvertes")
    for k in ("bands_zone", "pbands", "bands"):
        LEVEL.pop(k, None)
    over = page.evaluate(OVERFLOW)
    check(not over, f"égaliseurs ({width} px) : rien ne dépasse en largeur" + (f" ({'; '.join(over[:4])})" if over else ""))
    page.evaluate("() => setEq({ b2_gain: 0, b2_freq: 400, b3_freq: 2500 })")
    page.wait_for_timeout(200)


# carte Sirène dub : réglages repliés puis ouverts (retenus), courbe à glisser, niveau, son modifié à enregistrer ; rend les écarts
SIREN = r"""async () => {
  const bad = [], el = id => document.getElementById(id), want = (what, ok) => ok || bad.push(what), was = {...EQV}, real = window.api, sent = [];
  const wait = ms => new Promise(r => setTimeout(r, ms));
  window.api = async (u, b) => {               // rien n'atteint le serveur : la relecture des réglages rend ceux de la page
    if (b) sent.push([u, b]);
    return u === "/api/eq" ? {...EQV} : b ? {} : real(u, b); };
  try {
    for (const [set, btn] of [["sirSet", "sirEdit"], ["chipSet", "chipEdit"]]) {
      want(set + " replié au départ", !el(set).offsetParent);
      el(btn).click();
      want(set + " ouvert", !!el(set).offsetParent && el(btn).getAttribute("aria-expanded") === "true");
    }
    want("ouverts : retenus", JSON.parse(localStorage.getItem("audiopirx-sirene")).length === 2);
    const cv = el("sirCurve"), r = cv.getBoundingClientRect(), x = r.left + r.width / 2, y = r.top + r.height / 2;
    const ev = (t, dx, dy) => cv.dispatchEvent(new PointerEvent(t, {bubbles: true, button: 0, pointerId: 1, clientX: x + dx, clientY: y + dy}));
    cv.setPointerCapture = () => {};
    setEq({sir_pitch: 600, sir_rate: 4});
    const d0 = el("sirPath").getAttribute("d");
    ev("pointerdown", 0, 0); ev("pointermove", 3, -3);
    want("toucher la courbe ne change rien", EQV.sir_pitch === 600 && EQV.sir_rate === 4);
    ev("pointermove", 2, -20);
    want("vers le haut : plus aigu, même vitesse", EQV.sir_pitch > 900 && EQV.sir_rate === 4);
    ev("pointermove", -60, -20);
    want("vers la gauche : plus lent", EQV.sir_rate < 4);
    ev("pointerup", -60, -20);
    const end = EQV.sir_rate;
    ev("pointermove", 80, 80);
    want("lâchée : ne suit plus", EQV.sir_rate === end && !dragging);
    want("courbe redessinée", el("sirPath").getAttribute("d") !== d0 && !/NaN/.test(el("sirPath").getAttribute("d")));
    const lv = document.querySelector('[data-ke="chp_level"] input'); lv.value = -30; lv.dispatchEvent(new Event("input"));
    want("niveau au curseur", EQV.chp_level === -30);
    setEq({chp_sel: 2, ...CHIP.snd[1].v});
    want("son tel quel : rien à enregistrer", el("chipSave").disabled);
    setEq({chp_len: EQV.chp_len + 100});
    want("son modifié : à enregistrer, touche marquée", !el("chipSave").disabled && !!document.querySelector('.chpad.edited[data-chip="2"]'));
    await wait(150); sent.length = 0; el("chipSave").click(); await wait(80);
    want("enregistré dans le son choisi", sent.some(([u, b]) => u === "/api/eq" && b.chp_sel === 2 && b.chp_len === CHIP.snd[1].v.chp_len + 100)
      && sent.some(([u, b]) => u === "/api/plugins" && b.command === "chipsave"));
    for (const btn of ["sirEdit", "chipEdit"]) el(btn).click();
    want("repliés de nouveau", el("sirSet").hidden && el("chipSet").hidden && localStorage.getItem("audiopirx-sirene") === "[]");
  } finally {
    await wait(150);
    window.api = real; eqTx.seq++; EQV = was; renderEq();
  }
  return bad.join(", "); }"""


def console(page, errs, width):
    """Console avec tous les plugins de traitement en marche : cartes, gestes et envois, sur le vrai serveur (l'état des
    plugins et la sirène sont simulés : pas de systemd ici)."""
    sent, siren, chip, gone = [], [], [], set()
    page.click('button[data-tab="mix"]')
    page.wait_for_function(
        "() => [...document.querySelectorAll('#mz1 select[data-k=\"zone1_source\"] option')].some(x => x.value === 'vban')")
    options = page.locator('#mz1 select[data-k="zone1_source"] option').evaluate_all("(xs) => xs.map(x => x.value)")
    check("bluetooth" not in options and "vban" in options,
          f"sources arrêtées absentes des choix de zone ({options})")
    with open(P("run", "eq"), "w", encoding="utf-8") as f:         # traitements en service, comme avec leurs plugins en marche
        f.write("MIX_ON=1\nFLT_ON=1\nDLY_ON=1\nFX_ON=1\nSIR_ON=1\n")
    LEVEL["zones"][0]["mixer"] = [-12.0, -20.0, -120.0, -120.0, -120.0, -18.0, -120.0, -30.0]
    pre = {"preset": 1, **{f"p{i}": f"Essai {i}" for i in range(1, 6)}}
    snd = {f"s{i}": f"{n}|wave={i % 6},pitch={200 * i},slide={5 * i - 20},seq={i - 1},rate=14,len={150 * i},hold=40"
           for i, n in enumerate(("Pièce", "Saut", "Laser", "Explosion", "Bonus", "Victoire", "Alarme", "Mon son 8"), 1)}
    page.route("**/api/console", lambda r: r.fulfill(json={k: {"status": {"data": {**pre, **(snd if k == "siren" else {})}}} for k in CARDS if k not in gone}))

    def on_siren(route):
        b = route.request.post_data_json
        if "chip" in b:                                            # son 8 bits : réglages du son renvoyés, comme le serveur
            chip.append((b["chip"], b.get("mode")))
            if b["chip"]:
                chosen.update(chp_sel=b["chip"], chp_pitch=200 * b["chip"])
            route.fulfill(json={"chp_sel": b["chip"], "chp_pitch": 200 * b["chip"]} if b["chip"] else {})
            return
        siren.append((time.monotonic(), b.get("gate"), b.get("mode")))
        route.fulfill(json={"gate": bool(b.get("gate")), "mode": b.get("mode") if b.get("gate") else None, "left": 2})
    page.route("**/api/siren", on_siren)
    syn = {"t": 1, "v": {"cut": 800, "res": 30}, "preset": 1, "names": [f"Son {i}" for i in range(1, 9)], "note": 60, "keys": [60], "engine": "ok", "hint": "",
           "kbd": "MPK mini 2", "kbd_on": True, "own": True, "cc": {"cut": 70}, "learn": None, "last": ""}
    page.route("**/api/synth", lambda r: r.fulfill(json=syn if r.request.method == "GET" else {}))
    acid = {**syn, "v": {"cut": 700, "res": 80, "tempo": 128}, "run": 1, "pat": 2, "len": 16, "steps": [1316, 292, 2352, 36] * 4, "used": [1] * 6 + [0] * 10,
            "play": 2, "plen": 16, "at": 3.5, "age": 0.1}
    page.route("**/api/bass33", lambda r: r.fulfill(json=acid if r.request.method == "GET" else {}))
    t8 = {"t": time.time(), "v": {"tempo": 124, "bdl": 90, "bar": 16, "div": 4, "var": 0}, "prog": 4, "names": [f"Motif {i}" for i in range(1, 17)],
          "steps": [[0x1111] + [0] * 11, [0] * 12], "run": 0, "rec": False, "hits": [0] * 16, "seq": None, "engine": "ok", "hint": "", "kbd": "MPK mini 2",
          "kbd_on": True, "own": True, "cc": {"bdd": 70}, "learn": None, "last": ""}
    t8sent = []

    def on_t8(route):
        if route.request.method != "GET":
            t8sent.append(route.request.post_data_json)
            t8["run"] = t8sent[-1].get("run", t8["run"])
        route.fulfill(json=t8 if route.request.method == "GET" else {})
    page.route("**/api/beat88", on_t8)
    smp = {"t": time.time(), "rev": 1, "v": {"tempo": 90, "swing": 58, "level": -12, "quant": 24, "bars": 2, "keep": 0}, "prog": 1, "names": [f"Séquence {i}" for i in range(1, 17)],
           "sel": 0, "run": 0, "rec": False, "hit": [0] * 17, "undo": False, "seq": None, "wave": [90 - i // 2 for i in range(160)], "engine": "ok", "hint": "", "kbd": "MPK mini 2",
           "kbd_on": True, "own": True, "cc": {"pvol": 70}, "learn": None, "last": "", "pads": [[i % 4, 80, 0, 0, 0, 0, 0, -1] for i in range(64)],
           "events": [[0, 0, 110, 24], [96, 1, 100, 24], [144, 0, 60, 24]], "sounds": [["Grosse caisse", 24000], ["Caisse claire", 12000], ["Charleston fermé", 4800], ["Cymbale", 48000]]}
    ssent, sgets = [], []

    def on_smp(route):
        (sgets if route.request.method == "GET" else ssent).append(route.request.post_data_json if route.request.method != "GET" else 1)
        route.fulfill(json={**smp, "t": time.time()} if route.request.method == "GET" else {})
    page.route("**/api/sampler", on_smp)

    def on_eq(route):                                              # relevé des réglages : le son choisi y est, comme sur le Pi
        if route.request.method != "GET":                          # réglage du son changé dans la page : c'est lui qui compte
            for k in (route.request.post_data_json or {}):
                if k.startswith("chp_"):
                    chosen.pop(k, None)
            return route.continue_()
        if not chosen:
            return route.continue_()
        r = route.fetch()
        route.fulfill(response=r, json={**r.json(), **chosen})
    chosen = {}
    page.route("**/api/eq", on_eq)
    page.on("request", lambda r: r.method == "POST" and r.url.endswith("/api/eq") and sent.append((time.monotonic(), r.post_data_json)))
    eq = lambda: page.evaluate("() => fetch('/api/eq').then(r => r.json())")           # noqa: E731
    dsp = lambda: page.evaluate("() => fetch('/api/zones').then(r => r.json())")      # noqa: E731
    errs.clear()
    page.click('button[data-tab="mix"]')
    page.wait_for_selector("#sirCard", state="visible", timeout=8000)
    page.wait_for_selector('.chpad[data-chip="8"]', state="visible", timeout=8000)
    got = page.evaluate(SIREN)
    check(got == "", f"sirène ({width} px) : réglages repliables, courbe, niveau, enregistrement d'un son" + (f" ({got})" if got else ""))
    page.click("#sirEdit")                                         # réglages dépliés : mesurés avec le reste
    page.click("#chipEdit")
    page.wait_for_timeout(600)
    real = [e for e in errs if "Failed to load resource" not in e]
    text = page.locator("#tab-mix").inner_text()
    bad = [w for w in ("NaN", "undefined", "Infinity") if w in text]
    shown = [c for c in CARDS.values() if page.locator("#" + c).is_visible()]
    if SHOTS:
        page.screenshot(path=os.path.join(SHOTS, f"{width}-console.png"), full_page=True)
    check(len(shown) == len(CARDS) and not bad and not real, f"console complète ({width} px) : {len(shown)} cartes de traitement"
          + (f", à l'écran : {bad}" if bad else "") + (f", erreurs : {real[:3]}" if real else ""))
    over = page.evaluate(OVERFLOW)
    check(not over, f"console complète ({width} px) : rien ne dépasse en largeur" + (f" ({'; '.join(over[:4])})" if over else ""))
    if SHOTS:
        page.locator("#sirCard").screenshot(path=os.path.join(SHOTS, f"{width}-sirene.png"))
    cut = page.evaluate("""() => $$("#sirCard .chpad").filter(b => { const s = b.querySelector("span"), d = b.querySelector("path").getAttribute("d");
        return s.scrollWidth > s.clientWidth + 1 || !d || /NaN|undefined/.test(d); }).map(b => b.textContent)""")
    check(page.locator(".chpad").count() == 8 and not cut, f"sons 8 bits ({width} px) : huit touches, nom entier et forme dessinée"
          + (f" ({cut})" if cut else ""))
    if SHOTS:
        page.locator("#mxrCard").screenshot(path=os.path.join(SHOTS, f"{width}-mixage.png"))
    out = page.evaluate("""() => $$("#mxrCard .mst").flatMap(m => { const a = m.getBoundingClientRect();
        return [...m.querySelectorAll("*")].filter(x => { const r = x.getBoundingClientRect(); return r.width && (r.right > a.right + 1 || r.left < a.left - 1); })
          .map(x => m.id + " " + (x.className || x.tagName)); })""")
    n = [page.locator(s).count() for s in ("#mxrCh .mst", "#mxrRet .mst", "#mxrCh .msnd [role=slider]", "#mxrCard .fd", "#mxrCard .vu")]
    names = page.locator("#mxrCh h3").all_inner_texts()
    check(n == [4, 4, 16, 8, 8] and names == ["Source A", "Source B", "Source C", "Instruments"] and not out,
          f"mixage ({width} px) : quatre voies, seize départs, quatre retours, rien ne sort des tranches ({n}, {names})"
          + (f" ({out[:4]})" if out else ""))
    equalisers(page, eq, width)
    page.locator("#t8Card .t8-go").click()                          # boîte à rythmes : départ, puis un pas posé
    page.locator('#t8Card [data-step="2"]').click()
    page.wait_for_timeout(400)
    if SHOTS:
        page.locator("#t8Card").screenshot(path=os.path.join(SHOTS, f"{width}-beat88.png"))
    check({"run": 1} in t8sent and {"row": [0, "bd", 0x1115]} in t8sent, f"boîte à rythmes ({width} px) : départ et pas envoyés au plugin ({t8sent[-3:]})")
    page.locator("#smpCard .mp-go").first.click()                   # sampler : départ, pad frappé puis relâché, frappe posée dans la grille
    page.locator('#smpCard [data-pad="2"]').click()
    page.locator('#smpCard [data-c="15,4"]').click()
    page.wait_for_timeout(500)
    if SHOTS:
        page.locator("#smpCard").screenshot(path=os.path.join(SHOTS, f"{width}-sampler.png"))
    hits = [c["hit"] for c in ssent if "hit" in c]
    check({"run": 1} in ssent and [h[0] for h in hits] == [2, 2] and hits[0][1] >= 40 and hits[1][1] == 0 and any(c.get("cell", [])[:2] == [0, 4] for c in ssent),
          f"sampler ({width} px) : départ, frappe, relâchement et case envoyés au plugin ({ssent[-6:]})")
    gone.add("sampler")                                            # plugin arrêté : carte absente, plus rien de demandé pour elle
    page.wait_for_selector("#smpCard", state="hidden", timeout=8000)
    page.wait_for_timeout(300)
    sgets.clear()
    page.wait_for_timeout(1500)
    asked = len(sgets)
    gone.clear()
    page.wait_for_selector("#smpCard", state="visible", timeout=8000)
    page.wait_for_timeout(800)                                     # carte revenue : la page ne bouge plus sous la souris
    check(not asked, f"sampler arrêté ({width} px) : carte absente, aucune requête pour elle ({asked})")
    page.evaluate("() => scrollTo(0, 0)")                          # la suite repart du haut : rien sous la barre des onglets
    if width != 1280:
        return
    a = page.evaluate(A11Y, "#tab-mix")
    check(not any(a.values()), "accessibilité, console complète : noms, curseurs, contrastes"
          + (f" ({ {k: v[:6] for k, v in a.items() if v} })" if any(a.values()) else ""))
    curves = page.evaluate("""() => ["#fltCurve", "#fltArea"].map(x => $(x).getAttribute("d").length).concat(
        $$("#dlyTaps line").length, $$("#fxTaps line").length)""")
    check(min(curves) > 1, f"graphiques dessinés (filtre, délai, écho : {curves})")

    # bouton tourné sans arrêt pendant une seconde : les réglages partent pendant le geste, la fin est exacte
    k = page.locator('[data-ke="dly_time"] .knob')
    k.scroll_into_view_if_needed()
    b = k.bounding_box()
    x, y = b["x"] + b["width"] / 2, b["y"] + b["height"] / 2
    sent.clear()
    page.mouse.move(x, y)
    page.mouse.down()
    t0 = time.monotonic()
    for i in range(50):
        page.mouse.move(x, y - 1 - i)
        page.wait_for_timeout(20)
    during = len(sent)
    first = (sent[0][0] - t0) * 1000 if sent else 1e9
    page.mouse.up()
    page.wait_for_timeout(400)
    seen, got = page.evaluate("() => EQV.dly_time"), eq()["dly_time"]
    check(during >= 8 and first < 250 and seen == got and got != 350, f"bouton tourné : {during} envois pendant le geste, le premier "
          f"après {first:.0f} ms, valeur finale {got:g} ms à l'écran comme sur le serveur")

    kill = page.locator('[data-fkill="1"]')                       # kill : appui bref = enclenché, appui long = le temps de l'appui
    kill.click()
    page.wait_for_timeout(150)
    on = eq()["flt_kill"]
    kill.click()
    page.wait_for_timeout(150)
    off = eq()["flt_kill"]
    kill.hover()
    page.mouse.down()
    page.wait_for_timeout(450)
    held = eq()["flt_kill"]
    page.mouse.up()
    page.wait_for_timeout(150)
    check((on, off, held, eq()["flt_kill"]) == (1, 0, 1, 0), "kill : appui bref enclenché, second appui relâché, appui long tenu")

    pt = page.locator('.fdot[data-fd="2"] circle').bounding_box()  # point du second filtre glissé sur la courbe
    page.mouse.move(pt["x"] + pt["width"] / 2, pt["y"] + pt["height"] / 2)
    page.mouse.down()
    page.mouse.move(pt["x"] + 150, pt["y"] - 60, steps=8)
    page.mouse.up()
    page.wait_for_timeout(300)
    e = eq()
    check(e["flt2_freq"] > 300 and e["flt2_res"] > 40 and e["flt_freq"] == 1000, f"point du filtre 2 glissé : {e['flt2_freq']:g} Hz, "
          f"résonance {e['flt2_res']:g} % (filtre 1 inchangé)")

    # mixage : bypass, départ, fader, coupure, mise en service d'un effet, vumètres, routage ; réglages remplacés grisés
    look = lambda: [page.evaluate("() => $('#mxrCard').classList.contains('byp')"),                        # noqa: E731
                    page.evaluate("() => $$('.bymix').map(x => x.dataset.ke).sort().join()")]
    zone_buttons = page.locator("#mxrZones button").evaluate_all("(xs) => xs.map(x => x.textContent)")
    page.click('#mxrZones [data-mxzone="1"]')
    page.wait_for_timeout(500)
    selected_zone = eq().get("mix_zone")
    page.click('#mxrZones [data-mxzone="0"]')
    page.wait_for_timeout(500)
    check(zone_buttons == ["Toutes", "1"] and selected_zone == 1
          and page.locator('#mxrZones [data-mxzone="0"]').get_attribute("aria-pressed") == "true",
          f"mixage : sélecteur de zone, réglage renvoyé au moteur ({zone_buttons}, {selected_zone})")
    st = look()
    page.click("#mxrByp")
    page.focus('[data-ke="mix_b_dly"] [role=slider]')
    for _ in range(5):
        page.keyboard.press("PageUp")
    page.focus('[data-ke="mix_a_level"] [role=slider]')
    page.keyboard.press("Home")
    page.click('[data-mxr="mix_c_mute"]')
    page.click('[data-mxrfx="dly"]')
    page.evaluate("() => setEq({ mix_a_pre: 1, mix_flt_pos: 1, mix_dly_rev: 1 })")
    page.wait_for_timeout(1500)
    e, st = eq(), st + look()
    leds = [page.locator(f'[data-mxrfx="{x}"]').inner_text() for x in ("dly", "echo")]
    check(st == [True, "", False, "dly_mix,echo_level,rev_level"] and leds == ["ON", "BYP"]
          and (e["mix_bypass"], e["mix_a_level"], e["mix_c_mute"], e["dly_bypass"]) == (0, -40, 1, 0) and e["mix_b_dly"] > 0
          and page.locator('[data-mxr="mix_c_mute"]').get_attribute("aria-pressed") == "true"
          and "−∞" in page.locator('[data-ke="mix_a_level"] .kval').inner_text(),
          f"mixage : bypass, départ, fader, coupure et mise en service du délai envoyés ({st}, {leds}, départ {e['mix_b_dly']:g} %)")
    info = page.locator("#mxrInfo").inner_text()
    h = page.evaluate("() => $$('#mxrCard .vu .m').map(x => 100 - parseFloat(x.style.height) > 1)")
    check(info == "Toutes les zones · Départs avant le fader : source A · filtre en série sur le son de la zone · retour du délai dans la réverbération"
          and h == [True, True, False, False, False, True, False, True] and page.locator("#mst-flt .mnote").is_visible(),
          f"mixage : routage écrit en clair, vumètres des voies et des retours ({info} ; {h})")
    notes = page.evaluate("""() => {
      const all = [[EQV, "sir_on"], [SYN, "on"], [TBC, "on"], [T8, "on"]], was = all.map(([o, k]) => o[k]), out = [], n = $("#mst-sir .mnote");
      for (let i = -1; i < all.length; i++) { all.forEach(([o, k], j) => { o[k] = i === j; }); mxrRender(); out.push(n.hidden ? "" : n.textContent); }
      all.forEach(([o, k], j) => { o[k] = was[j]; }); mxrRender();
      return [$("#mst-sir h3").textContent, ...out]; }""")
    check(notes == ["Instruments", "aucun plugin activé", "", "", "", ""], f"mixage : voie des instruments, grisée si aucun de leurs plugins n'est activé ({notes})")
    if SHOTS:
        page.locator("#mxrCard").screenshot(path=os.path.join(SHOTS, "1280-mixage-service.png"))
    r = page.locator('[data-rst="mixer"]')
    r.click()
    r.click()
    page.wait_for_timeout(300)
    e = eq()
    check([e[k] for k in ("mix_b_dly", "mix_a_level", "mix_c_mute", "mix_sir_echo", "mix_bypass", "mix_flt_pos")] == [0, 0, 0, 50, 0, 1],
          "mixage : réglages par défaut, bypass et routage gardés")
    page.click("#mxrByp")
    page.evaluate("() => setEq({ mix_a_pre: 0, mix_flt_pos: 0, mix_dly_rev: 0, dly_bypass: 1 })")
    page.wait_for_timeout(200)

    r = page.locator('[data-rst="filter"]')                        # réglages par défaut : deux appuis
    r.click()
    page.wait_for_timeout(200)
    one = eq()["flt2_freq"]
    r.click()
    page.wait_for_timeout(300)
    e = eq()
    check(one > 300 and e["flt2_freq"] == 150 and e["flt2_res"] == 25, "réglages par défaut : rien au premier appui, remis au second")

    pad = page.locator("#sirPad")                                  # sirène tenue : demande tout de suite, renouvelée, puis relâchée
    pad.hover()
    t0 = time.monotonic()
    page.mouse.down()
    page.wait_for_timeout(1300)
    page.mouse.up()
    page.wait_for_timeout(200)
    g = [(s, m) for _, s, m in siren]
    check(g[0] == (1, "hold") and g.count((1, "hold")) == 2 and g[-1][0] == 0 and siren[0][0] - t0 < 0.25,
          f"sirène : tenue, renouvelée, relâchée ({len(g)} demandes)")
    lit = lambda: page.evaluate("""() => [$("#chipHold").getAttribute("aria-checked"),
        $$('.chpad[aria-pressed="true"]').map(b => b.dataset.chip).join()]""")                             # noqa: E731
    page.click('.chpad[data-chip="2"]')                            # sons 8 bits : joué, maintenu, remplacé, arrêté
    page.wait_for_timeout(300)
    seen = [lit() + page.evaluate("() => [EQV.chp_sel, EQV.chp_pitch]")]
    for sel in ("#chipHold", '.chpad[data-chip="4"]', '.chpad[data-chip="4"]'):
        page.click(sel)
        page.wait_for_timeout(300)
        seen.append(lit())
    check(chip == [(2, "once"), (0, "latch"), (4, "latch"), (0, "stop")]
          and seen == [["false", "", 2, 400], ["true", "2"], ["true", "4"], ["false", ""]],
          f"sons 8 bits : joué, maintenu, remplacé, arrêté ({chip}, {seen})")
    page.evaluate("() => setEq({ chp_pitch: 1000, chp_seq: 4 })")
    page.wait_for_timeout(300)
    check(eq()["chp_pitch"] == 1000 and page.locator("#chipSave").is_enabled(), "son 8 bits modifié : envoyé, bouton d'enregistrement actif")
    led = page.locator('#mz1 [data-sat]')                          # LED de saturation de la zone 1, éteinte au départ
    zi, seen = LEVEL["zones"][0], []
    seen.append((led.get_attribute("data-s") or "", led.locator("i.on, i.hold").count()))
    for k, v in (("held", 3), ("sat", [7, 0])):
        zi[k] = v
        try:
            page.wait_for_selector('#mz1 [data-sat] i.' + ("hold" if k == "held" else "on"), timeout=4000)
        except Exception:                                          # signalée par la vérification qui suit
            pass
        seen.append((led.get_attribute("data-s"), led.locator("i.on" if k == "sat" else "i.hold").count()))
    page.wait_for_timeout(2200)
    seen.append((led.get_attribute("data-s"), led.locator("i.on, i.hold").count()))
    zi.update(held=0, sat=[0, 0])
    check(seen == [("", 0), ("lim", 2), ("sat", 1), ("", 0)], f"LED de saturation : orange (limiteur), rouge à gauche seule, puis éteinte {seen}")
    lz = page.locator("#mz1 [data-limz]")
    page.click("#mz1 [data-eqz]")                      # traitements de la zone éteints : le limiteur se règle quand même
    lz.click()
    page.wait_for_timeout(300)
    d = dsp()
    check(d["zone1_lim"] == 1 and d["zone1_eq"] == 0 and lz.get_attribute("aria-checked") == "true",
          "limiteur de la zone 1 : allumé depuis sa carte, traitements éteints")
    lz.click()
    page.click("#mz1 [data-eqz]")
    # lecture / pause d'un lecteur Sendspin (Music Assistant) : bouton de la tranche dont la source est ce lecteur
    pp = page.locator("#mz1 .dsrc [data-pp]").first
    hid = pp.is_hidden()
    with open(P("run", "audiopirx-sendspin2.json"), "w", encoding="utf-8") as f:
        json.dump({"t": time.time(), "name": "AudioPiRx 2", "connected": True, "server": "Music Assistant",
                   "playback": "playing", "can_play": True, "can_pause": True}, f)
    page.select_option('#mz1 select[data-k="zone1_source"]', "sendspin2")
    page.wait_for_timeout(2500)
    seen = (pp.is_visible(), pp.is_enabled(), pp.get_attribute("aria-pressed"), "pause" in (pp.get_attribute("title") or "").lower())
    pp.click()
    page.wait_for_timeout(300)
    try:
        with open(P("run", "sendspin2-cmd"), encoding="utf-8") as f:
            cmd = f.read()
    except OSError:
        cmd = ""
    check(hid and seen == (True, True, "true", True) and "toggle" in cmd and not os.path.exists(P("run", "sendspin-cmd")),
          f"lecture / pause : bouton absent sans source Sendspin, puis « pause » du lecteur 2 seul ({hid}, {seen}, {cmd.strip()!r})")
    page.select_option('#mz1 select[data-k="zone1_source"]', "auto")
    page.wait_for_timeout(300)


TABS = [("mix", "Console"), ("statut", "Statut"), ("sortie", "Sortie & zones"), ("plugins", "Plugins"),
        ("systeme", "Système")]
try:
    with sync_playwright() as pw:
        browser = pw.chromium.launch(channel=os.environ.get("AUDIOPIRX_BROWSER") or None)   # « msedge » : navigateur déjà installé
        for width, label in SIZES:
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
                if tab == "sortie":                             # fréquence de sortie : 96 kHz, puis retour
                    got = []
                    for hz in (96000, 48000):
                        page.click(f'#dacRateSeg button[data-hz="{hz}"]')
                        page.wait_for_selector(f'#dacRateSeg button.on[data-hz="{hz}"][aria-pressed="true"]:not([disabled])', timeout=15000)
                        got.append(re.search(r"^RX_RATE=(\d+)", open(P("conf"), encoding="utf-8").read(), re.M).group(1))
                    check(got == ["96000", "48000"] and not [e for e in errs if "Failed to load resource" not in e],
                          f"fréquence de sortie ({width} px) : choisie dans la page, réglage écrit ({got})")
                if tab == "plugins":
                    im = page.evaluate("""() => Promise.all($$("#plugCat .plimg").map(i => { i.scrollIntoView();
                        return i.decode().then(() => i.naturalWidth, () => 0); }))""")
                    groups = page.evaluate('() => $$("#plugCat .plgrp").map(x => x.textContent)')
                    want = sum(os.path.isfile(os.path.join(ROOT, "plugins", d, "image.svg")) for d in os.listdir(os.path.join(ROOT, "plugins")))
                    check(len(im) == want and all(im) and len(groups) >= 3, f"catalogue ({width} px) : {len(im)} illustrations affichées, "
                          f"{len(groups)} catégories")
                    fixture = {"id": "choices-test", "name": "Choix de zone", "version": "1.0.0",
                               "description": "", "category": "stream", "author": "test", "api": [], "dsp": [], "apt": [],
                               "settings": [{"key": "ZONE", "label": "Zone", "type": "text", "choices": True,
                                             "default": "2", "help": ""}],
                               "conf": {"ZONE": "2"}, "status": {"text": "Prêt", "ok": True, "items": [],
                                                                   "choices": {"ZONE": [["1", "Zone 1"], ["2", "Zone 2"]]}},
                               "service": {"UnitFileState": "enabled", "ActiveState": "active"}, "actions": [],
                               "missing_apt": [], "missing": []}
                    page.evaluate("""async fixture => {
                      const original = window.fetch;
                      let inject = true;
                      window.fetch = async (input, init) => {
                        const response = await original(input, init);
                        const url = new URL(typeof input === "string" ? input : input.url, location.href);
                        if (inject && url.pathname === "/api/plugins") {
                          inject = false;
                          const data = await response.json();
                          data.plugins.push(fixture);
                          return new Response(JSON.stringify(data), {headers: {"Content-Type": "application/json"}});
                        }
                        return response;
                      };
                      try { await loadPlugins(); } finally { window.fetch = original; }
                    }""", fixture)
                    options = page.locator('#pl-choices-test select[name="ZONE"] option').evaluate_all(
                        "(xs) => xs.map(x => [x.value, x.textContent, x.selected])")
                    check(options == [["1", "Zone 1", False], ["2", "Zone 2", True]],
                          f"réglage plugin : choix d'état transmis au menu ({options})")
                if width == 1280:
                    a = page.evaluate(A11Y, f"#tab-{tab}")
                    for k, what in (("noname", "éléments actifs nommés"), ("badslider", "curseurs avec bornes et valeur"),
                                    ("dup", "curseurs au nom unique"), ("low", "contrastes WCAG AA (4,5:1 ; 3:1 grand texte)")):
                        check(not a[k], f"accessibilité, onglet {title} : {what}"
                              + (f" ({len(a[k])} : {' | '.join(a[k][:8])})" if a[k] else ""))
                if width == 360:
                    over = page.evaluate(OVERFLOW)
                    check(not over, f"téléphone, onglet {title} : rien ne dépasse en largeur"
                          + (f" ({'; '.join(over[:4])})" if over else ""))
            if width == 1280:                                  # clavier : Tab depuis le haut de la page
                page.reload(wait_until="load")                 # point de départ du Tab : le haut de la page
                page.wait_for_timeout(1500)
                seen = []
                for _ in range(60):
                    page.keyboard.press("Tab")
                    f = page.evaluate(KEYS)
                    if f:
                        seen.append(f)
                tabs_reached = {x["tag"][x["tag"].index("["):] for x in seen if "[" in x["tag"]}
                noring = sorted({x["tag"] for x in seen if not x["ring"]})
                want = {f"[{t}]" for t, _ in TABS}
                check(want <= tabs_reached and not noring, f"clavier : {len(seen)} arrêts à la touche Tab, chaque onglet "
                      f"atteint, repère visible" + (f" (manquent {sorted(want - tabs_reached)})" if want - tabs_reached else "")
                      + (f" (sans repère : {noring[:6]})" if noring else "")
                      + (f" ; premiers arrêts : {[x['tag'] for x in seen[:14]]}" if want - tabs_reached else ""))
                page.focus('button[data-tab="mix"]')           # flèches entre les onglets
                page.keyboard.press("ArrowRight")
                page.wait_for_timeout(400)
                check(page.locator("#tab-statut").is_visible() and page.evaluate(
                      "() => document.activeElement.dataset.tab") == "statut", "clavier : flèche droite, onglet suivant")
            console(page, errs, width)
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
