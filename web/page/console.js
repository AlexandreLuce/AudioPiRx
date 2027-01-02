/* ---------- Mixage : une carte par zone (sources A, B et C avec correcteurs, master), égaliseurs ;
   cartes déplaçables (poignée), repliables (titre) ; ordre et cartes repliées retenus dans ce navigateur */
const MIXP = $("#tab-mix"), MIX_KEY = "audiopirx-mixage";
const MIX_IDS = ["mz1", "mz2", "mz3", "mz4", "peqCard", "geqCard", "fltCard", "sirCard", "synCard", "tbCard", "t8Card", "smpCard", "dlyCard", "fxCard", "mxrCard"];
const MIX_ST = { order: [], folded: [], hidden: [] };         // hidden : zones masquées dans la console (1 à 4)
try {
  const j = JSON.parse(localStorage.getItem(MIX_KEY) || "{}");
  for (const k of ["order", "folded"]) if (Array.isArray(j[k])) MIX_ST[k] = j[k].filter(id => MIX_IDS.includes(id));
  if (Array.isArray(j.hidden)) MIX_ST.hidden = j.hidden.filter(z => z >= 1 && z <= NZ);
} catch (_) {}
const mixSave = () => { try { localStorage.setItem(MIX_KEY, JSON.stringify(MIX_ST)); } catch (_) {} };
let MUTEV = {};
try { MUTEV = JSON.parse(localStorage.getItem("audiopirx-sourdine") || "{}"); } catch (_) {}
const GRIP = `<button class="grip" type="button" title="Glisser pour déplacer la carte" aria-label="Déplacer la carte (flèches haut et bas)"><svg viewBox="0 0 8 14" fill="currentColor" aria-hidden="true">${[2, 7, 12].map(y => `<circle cx="2" cy="${y}" r="1.3"/><circle cx="6" cy="${y}" r="1.3"/>`).join("")}</svg></button>`;
const FOLD = `<button class="cfold" type="button"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m6 9 6 6 6-6"/></svg></button>`;
function showFold(c, f) {
  c.classList.toggle("folded", f);
  const b = c.querySelector(".cfold");
  b.setAttribute("aria-expanded", !f); b.setAttribute("aria-label", f ? "Déplier la carte" : "Réduire la carte");
  c.querySelector("h2").title = f ? "Déplier" : "Réduire";
}
function cardDeco(c) {
  const h = c.querySelector("h2");
  if (h.querySelector(".grip")) return;
  h.insertAdjacentHTML("afterbegin", GRIP + FOLD);
  h.classList.add("ctog");
  showFold(c, MIX_ST.folded.includes(c.id));
}
function mixFold(c, f) { showFold(c, f); MIX_ST.folded = MIX_ST.folded.filter(id => id !== c.id).concat(f ? [c.id] : []); mixSave(); }
function mixOrder() {                     // cartes dans l'ordre retenu ; une carte absente du réglage : à sa place par défaut
  const o = [...MIX_ST.order];
  MIX_IDS.forEach((id, i) => {
    if (o.includes(id)) return;
    const prev = MIX_IDS.slice(0, i).reverse().find(p => o.includes(p));
    o.splice(prev ? o.indexOf(prev) + 1 : 0, 0, id);
  });
  o.forEach(id => { const c = document.getElementById(id); if (c) MIXP.append(c); });
  MIXP.prepend($("#mixBar"));
}
/* zones affichées : une pastille par zone ; masquer une zone ne change rien au son */
function zoneShow() {
  const nz = DSP ? DSP.zones : 0, zs = ST?.engine?.zones || [];
  const h = Array.from({ length: nz }, (_, i) => {
    const z = i + 1, zi = zs[i] || {}, on = !MIX_ST.hidden.includes(z);
    const now = [zi.source, zi.mix, zi.mix2].filter(Boolean).map(x => SRC_LABEL[x] || x).join(" + ") || "silence";
    return `<button class="zchip" type="button" data-zs="${z}" aria-pressed="${on}" style="--z:${ZCOL[i]}" title="${on ? "Masquer" : "Afficher"} la zone ${z} dans la console">Zone ${z} <small>${esc(now)}</small></button>`;
  }).join("");
  if ($("#zSel").innerHTML !== h) $("#zSel").innerHTML = h;     // redessinées seulement si elles changent (clic gardé)
  $("#zAll").hidden = !MIX_ST.hidden.some(z => z <= nz);
  for (let z = 1; z <= NZ; z++) { const c = document.getElementById("mz" + z); if (c) c.hidden = MIX_ST.hidden.includes(z); }
}
MIXP.addEventListener("click", e => {
  const b = e.target.closest("[data-zs]");
  if (!b) return;
  const z = +b.dataset.zs;
  MIX_ST.hidden = MIX_ST.hidden.includes(z) ? MIX_ST.hidden.filter(x => x !== z) : MIX_ST.hidden.concat([z]);
  mixSave(); zoneShow();
});
$("#zAll").onclick = () => { MIX_ST.hidden = []; mixSave(); zoneShow(); };
const mixCards = () => [...MIXP.children].filter(c => MIX_IDS.includes(c.id) && c.offsetParent);
const REDUCED = matchMedia("(prefers-reduced-motion: reduce)");
let cdrag = null;
// Range les cartes V autour de la carte c, qui reste en place dans le document (sa poignée garde le pointeur)
function mixPlace(c, V) {
  const y0 = new Map(V.map(x => { x.getAnimations().forEach(a => a.finish()); return [x, x.offsetTop]; })), i = V.indexOf(c);
  V.slice(0, i).forEach(x => c.before(x));
  V.slice(i + 1).reverse().forEach(x => c.after(x));
  MIX_ST.order = [...MIXP.children].map(x => x.id).filter(id => MIX_IDS.includes(id));
  mixSave();
  if (REDUCED.matches) return;
  for (const x of V) {
    const dy = y0.get(x) - x.offsetTop;
    if (dy && !(cdrag && x === cdrag.c)) x.animate([{ transform: `translateY(${dy}px)` }, { transform: "none" }], { duration: 160, easing: "ease-out" });
  }
}
// Glisser : passé 5 px, les cartes se réduisent à leur titre et la carte saisie suit le pointeur
function dragTrack() {
  const d = cdrag, c = d.c, base = c.getBoundingClientRect().top - d.tr - c.offsetTop;
  const top = d.y - d.off - base, mid = top + c.offsetHeight / 2;
  const V = mixCards(), others = V.filter(x => x !== c);
  let k = others.findIndex(x => mid < x.offsetTop + x.offsetHeight / 2);
  if (k < 0) k = others.length;
  if (V.indexOf(c) !== k) { others.splice(k, 0, c); mixPlace(c, others); }
  d.tr = top - c.offsetTop;
  c.style.transform = `translateY(${d.tr}px)`;
}
function dragScroll() {
  if (!cdrag || !cdrag.on) return;
  const y = cdrag.y, v = y < 90 ? (y - 90) / 4 : y > innerHeight - 50 ? (y - innerHeight + 50) / 4 : 0;
  if (v) { window.scrollBy(0, clamp(v, -20, 20)); dragTrack(); }
  requestAnimationFrame(dragScroll);
}
MIXP.addEventListener("click", e => {
  const h = e.target.closest("h2.ctog");
  if (h && !e.target.closest(".grip")) mixFold(h.closest(".card"), !h.closest(".card").classList.contains("folded"));
});
MIXP.addEventListener("pointerdown", e => {
  const g = e.target.closest(".grip");
  if (!g || e.button) return;
  e.preventDefault();
  g.setPointerCapture(e.pointerId);
  cdrag = { g, c: g.closest(".card"), y0: e.clientY, y: e.clientY, tr: 0, on: false };
});
MIXP.addEventListener("pointermove", e => {
  const d = cdrag;
  if (!d || !d.g.hasPointerCapture(e.pointerId)) return;
  d.y = e.clientY;
  if (!d.on) {
    if (Math.abs(d.y - d.y0) < 5) return;
    const gt = d.g.getBoundingClientRect().top;
    d.on = true;
    MIXP.classList.add("sorting"); d.c.classList.add("drag"); document.body.classList.add("grabbing");
    window.scrollBy(0, d.g.getBoundingClientRect().top - gt);
    d.off = d.y0 - gt + d.g.getBoundingClientRect().top - d.c.getBoundingClientRect().top;
    requestAnimationFrame(dragScroll);
  }
  dragTrack();
});
function dragEnd() {
  const d = cdrag;
  cdrag = null;
  if (!d || !d.on) return;
  const gt = d.g.getBoundingClientRect().top;
  d.c.style.transform = "";
  MIXP.classList.remove("sorting"); d.c.classList.remove("drag"); document.body.classList.remove("grabbing");
  window.scrollBy(0, d.g.getBoundingClientRect().top - gt);
}
for (const ev of ["pointerup", "pointercancel", "lostpointercapture"]) MIXP.addEventListener(ev, dragEnd);
MIXP.addEventListener("keydown", e => {
  const g = e.target.closest(".grip"), up = e.key === "ArrowUp";
  if (!g || (!up && e.key !== "ArrowDown")) return;
  e.preventDefault();
  const c = g.closest(".card"), V = mixCards(), i = V.indexOf(c), j = i + (up ? -1 : 1);
  if (j < 0 || j >= V.length) return;
  V.splice(i, 1); V.splice(j, 0, c);
  mixPlace(c, V);
  c.scrollIntoView({ block: "nearest", behavior: REDUCED.matches ? "auto" : "smooth" });
});

/* tranches des zones : sources A, B, C, chacune avec son niveau et son correcteur ; master */
const VOL_TAPER = [[-80, 0], [-60, .07], [-40, .24], [-30, .37], [-20, .54], [-10, .76], [0, 1]];
const DECKS = [{ s: "a", src: "source", title: "Source", none: null }, { s: "b", src: "mix_source", on: "mix_b_on", title: "Source 2" },
  { s: "c", src: "mix2_source", on: "mix_c_on", title: "Source 3" }];
const TONEK = [["bass", "Graves"], ["mid", "Médiums"], ["treble", "Aigus"]];
const ZW = {};                           // widgets de chaque zone
const SAT_TIP = "Rouge : le son de la zone a dépassé la pleine échelle (mélange des sources, traitements ou voies de sortie). Orange : le limiteur a retenu des crêtes qui auraient saturé. Baisser le niveau des sources, les gains ou les effets.";
const SAT_MS = 1500, SATV = {};          // LED tenue 1,5 s ; derniers compteurs du moteur, par zone
function satRender(z, zi, pid) {         // compteurs depuis le démarrage du moteur : allumée quand ils avancent
  const el = $(`#mz${z} [data-sat]`), t = performance.now(), n = [...(zi.sat || [0, 0]), zi.held || 0];
  const s = SATV[z]?.pid === pid ? SATV[z] : SATV[z] = { pid, n, t: [-1e9, -1e9, -1e9] };
  n.forEach((v, i) => { if (v > s.n[i]) s.t[i] = t; });
  s.n = n;
  const on = s.t.map(x => t - x < SAT_MS), st = on[0] || on[1] ? "sat" : on[2] ? "lim" : "";
  el.querySelectorAll("i").forEach((l, i) => { l.className = on[i] ? "on" : on[2] ? "hold" : ""; });
  if (el.dataset.s === st) return;
  el.dataset.s = st;
  el.setAttribute("aria-label", "Saturation : " + (st === "sat" ? "le son dépasse la pleine échelle" : st === "lim" ? "crêtes retenues par le limiteur" : "aucune"));
}
/* Bouton lecture / pause d'une source Sendspin : il pilote le lecteur de Music Assistant qui porte cette source */
const PP_ICON = { play: '<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M7 4.5v15l12.5-7.5z"/></svg>',
  pause: '<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M6 4.5h4.2v15H6zM13.8 4.5H18v15h-4.2z"/></svg>' };
function ppRender(b, sid) {
  const ss = sid ? sendspinOf(sid) : null;
  b.hidden = !sid;
  if (!sid) return;
  const playing = ss?.playback === "playing", can = !!ss?.connected && (playing ? ss.can_pause : ss.can_play);
  const who = `${SRC_LABEL[sid]}${ss?.name ? ` (lecteur « ${ss.name} » de Music Assistant)` : ""}`;
  const tip = !ss ? `${SRC_LABEL[sid]} : lecteur arrêté (onglet Statut)` : !ss.connected ? `${who} : aucun serveur Music Assistant connecté`
    : !can ? `${who} : rien à lire dans sa file` : `${playing ? "Mettre en pause" : "Lire"} ${who}`;
  const sig = [sid, playing, can, tip].join("|");
  b.disabled = !can;
  if (b.dataset.sig === sig) return;
  b.dataset.sig = sig; b.dataset.pp = sid;
  b.innerHTML = PP_ICON[playing ? "pause" : "play"];
  b.title = tip;
  b.setAttribute("aria-label", tip); b.setAttribute("aria-pressed", playing);
}
let mixSig = "";
// Limiteur d'une zone ; Pi 2 : sans crêtes vraies (True Peak), pour ménager son processeur
function limTitle() {
  const pi2 = /^Raspberry Pi 2 /.test(PIMODEL), u = pi2 ? "dBFS" : "dBTP";
  return `Limiteur de la zone : retient les crêtes à −1 ${u}, ${pi2 ? "" : "y compris celles qui naissent entre deux échantillons (True Peak ; pas à 88,2 kHz ou plus avec plusieurs zones traitées), "}traitements en service ou non. Retard ajouté : moins de 2 ms. Éteint, il protège encore un son traité contre la saturation, à −0,1 ${u}, et ne touche pas à un son non traité`;
}
function zoneCard(z, ids) {
  const k = `zone${z}_`, opt = (list, lab) => list.map(p => `<option value="${p}">${esc(lab(p))}</option>`).join("");
  const deck = D => `<div class="deck d${D.s}" data-deck="${D.s}"><h3><b>${D.s.toUpperCase()}</b>${D.title}<small data-now="${D.s}"></small>${D.on
      ? `<button class="led" type="button" role="switch" data-on="${D.on}" title="Source ${D.s.toUpperCase()} en service ou hors service (son choix est gardé)"></button>` : ""}</h3>
    <div class="dsrc"><select data-k="${k}${D.src}" aria-label="Source ${D.s.toUpperCase()} de la zone ${z}">${D.on
      ? opt(["none", ...ids], p => p === "none" ? "Aucune" : SRC_LABEL[p] || p) : opt(["auto", ...ids], p => p === "auto" ? "Auto : la dernière qui joue" : SRC_LABEL[p] || p)}</select>
      <button class="pp" type="button" data-pp hidden aria-pressed="false"></button></div>
    <div class="dk"><div data-w="${D.s}"></div><div class="vus">${vuHtml(1, true)}</div></div>
    <div class="tone">${TONEK.map(([b]) => `<div data-w="${D.s}_${b}"></div>`).join("")}</div></div>`;
  return `<div class="card zcard" id="mz${z}" style="--z:${ZCOL[z - 1]}">
    <div class="chead"><h2><span class="zn">Zone ${z}</span></h2>
      <div class="tools"><span class="b bwarn" data-lim hidden title="Réduction en cours du limiteur dans cette zone"></span><span class="b bmut" data-lat title="Retard ajouté par AudioPiRx : réserve de la source + tampon du DAC"></span>
        <button class="sw go" type="button" role="switch" aria-checked="false" data-eqz="${z}" title="Traitements de la zone : égaliseurs, filtres, sirène, délai, écho et réverbération (plugins). Éteint : son inchangé"><i></i>Traitements</button>
        <button class="sw go" type="button" role="switch" aria-checked="false" data-limz="${z}" title="${limTitle()}"><i></i>Limiteur</button></div></div>
    <div class="mixer">${DECKS.map(deck).join("")}
      <div class="master"><h3>Master</h3>
        <div><div class="satl" data-sat role="img" aria-label="Saturation : aucune" title="${SAT_TIP}"><i></i><i></i></div>
        <div class="mrow"><div data-w="vol"></div><div><div class="vus">${vuHtml(2)}</div><div class="vlab"><span>G</span><span>D</span></div></div></div></div>
        <button class="kill" type="button" data-mute="${z}" aria-pressed="false" title="Coupe la zone ; un second appui remet le volume">Mute</button></div>
    </div></div>`;
}
function buildMix() {
  const d = DSP, ids = ST.sources.filter(x => x.enabled).map(x => x.id);
  for (let z = 1; z <= NZ; z++) { const c = document.getElementById("mz" + z); if (c) c.remove(); delete ZW[z]; }
  $("#peqCard").insertAdjacentHTML("beforebegin", Array.from({ length: d.zones }, (_, i) => zoneCard(i + 1, ids)).join(""));
  for (let z = 1; z <= d.zones; z++) {
    const c = $("#mz" + z), k = `zone${z}_`, w = n => c.querySelector(`[data-w="${n}"]`), W = ZW[z] = {};
    for (const D of DECKS) {
      const lk = `${k}mix_${D.s}_db`;
      W[D.s] = Knob(w(D.s), { label: "Niveau " + D.s.toUpperCase(), min: -60, max: 0, step: .5, def: 0, fmt: fmtLvl, change: v => setDsp({ [lk]: v <= -60 ? -80 : v }) });
      for (const [b, lab] of TONEK) {
        const tk = `${k}${D.s}_${b}_db`;
        W[`${D.s}_${b}`] = Knob(w(`${D.s}_${b}`), { label: lab, aria: `${lab} de la source ${D.s.toUpperCase()}, zone ${z}`, small: true, min: -12, max: 12, step: .5, def: 0, bip: true, fmt: fmtDb, change: v => setDsp({ [tk]: v }) });
      }
    }
    W.vol = Fader(w("vol"), { label: "Volume", min: -80, max: 0, step: .5, def: 0, taper: VOL_TAPER, marks: [0, -10, -20, -30, -40, -60, -80],
      markFmt: m => m <= -80 ? "∞" : m, fmt: v => v <= -80 ? ["−∞", "dB"] : fmtDb(v), change: v => setDsp({ [k + "volume_db"]: v }) });
    c.querySelectorAll("select[data-k]").forEach(el => { el.value = d[el.dataset.k]; el.onchange = () => setDsp({ [el.dataset.k]: el.value }); });
    c.querySelectorAll("[data-on]").forEach(el => el.onclick = () => setDsp({ [k + el.dataset.on]: DSP[k + el.dataset.on] ? 0 : 1 }));
    c.querySelectorAll("[data-pp]").forEach(el => el.onclick = async () => {      // lecture / pause du lecteur, dans Music Assistant
      el.disabled = true;
      try { await api("/api/sendspin", { cmd: "toggle", id: el.dataset.pp }); } catch (err) { toast("Music Assistant", err.message, "err"); }
      setTimeout(poll, 200); setTimeout(poll, 700);
    });
    c.querySelector("[data-eqz]").onclick = () => setDsp({ [k + "eq"]: DSP[k + "eq"] ? 0 : 1 });
    c.querySelector("[data-limz]").onclick = () => setDsp({ [k + "lim"]: DSP[k + "lim"] ? 0 : 1 });
    c.querySelector("[data-mute]").onclick = () => {
      const v = DSP[k + "volume_db"];
      if (v > -80) { MUTEV[z] = v; setDsp({ [k + "volume_db"]: -80 }); } else setDsp({ [k + "volume_db"]: MUTEV[z] ?? -20 });
      try { localStorage.setItem("audiopirx-sourdine", JSON.stringify(MUTEV)); } catch (_) {}
    };
    cardDeco(c);
  }
  mixOrder();
}
function renderMix() {
  if (!ST || !DSP || $("#tab-mix").hidden) return;
  const d = DSP, ids = ST.sources.filter(x => x.enabled).map(x => x.id), sig = JSON.stringify([d.zones, ids]);
  if (sig !== mixSig && !dragging) { mixSig = sig; buildMix(); }
  const zs = ST.engine?.zones || [];
  for (let z = 1; z <= d.zones; z++) {
    const c = $("#mz" + z), W = ZW[z], k = `zone${z}_`, zi = zs[z - 1] || {}, vol = d[k + "volume_db"];
    if (!c || !W) continue;
    c.querySelectorAll("select[data-k]").forEach(el => {
      const selected = d[el.dataset.k], isSource = el.dataset.k.endsWith("_source");
      if (document.activeElement !== el) el.value = d[el.dataset.k];
      el.title = isSource && selected !== "auto" && selected !== "none" && !ids.includes(selected)
        ? "Cette source est arrêtée ; réactivez-la dans l’onglet Statut pour la choisir" : "";
    });
    const now = (id, want) => id ? SRC_LABEL[id] || id : want && want !== "auto" && want !== "none" ? "en attente" : "";
    const playing = { a: zi.source, b: zi.mix, c: zi.mix2 };
    for (const D of DECKS) {
      W[D.s].set(Math.max(-60, d[`${k}mix_${D.s}_db`]));
      for (const [b] of TONEK) W[`${D.s}_${b}`].set(d[`${k}${D.s}_${b}_db`] || 0);
      const el = c.querySelector(`[data-deck="${D.s}"]`), want = d[k + D.src], on = D.on ? !!d[k + D.on] : true;
      el.classList.toggle("off", !on || want === "none");
      el.classList.toggle("dis", !on);
      if (D.on) { const led = el.querySelector("[data-on]"); led.setAttribute("aria-checked", on); led.textContent = on ? "ON" : "OFF"; }
      el.querySelector(`[data-now="${D.s}"]`).textContent = !on ? "hors service" : now(playing[D.s], want) || (D.on ? "" : "silence");
      ppRender(el.querySelector("[data-pp]"), isSendspin(want) ? want : isSendspin(playing[D.s]) ? playing[D.s] : "");
    }
    W.vol.set(vol);
    c.querySelector("[data-eqz]").setAttribute("aria-checked", !!d[k + "eq"]);
    c.querySelector("[data-limz]").setAttribute("aria-checked", !!d[k + "lim"]);
    c.querySelector("[data-limz]").title = limTitle();
    c.querySelector("[data-mute]").setAttribute("aria-pressed", vol <= -80);
    const outs = Array.from({ length: nch() }, (_, i) => i).filter(i => d[`out${i + 1}_zone`] === z && d[`out${i + 1}_src`] !== "off").length;
    const lat = c.querySelector("[data-lat]");
    lat.textContent = !outs ? "aucune voie du DAC" : zi.source || zi.mix || zi.mix2 ? `${nf(zi.latency_ms || 0, 0)} ms · ${outs} voie${outs > 1 ? "s" : ""}` : `silence · ${outs} voie${outs > 1 ? "s" : ""}`;
    lat.className = "b " + (outs ? "bmut" : "bwarn");
    lat.title = outs ? "Retard ajouté par AudioPiRx (réserve de la source + tampon du DAC) et voies du DAC de la zone" : "Cette zone n'alimente aucune voie : la relier à une voie dans la matrice (onglet Sortie)";
  }
  zoneShow();
  mixMeters();
  if (EQV) renderEq();
}
let LV = null, LVT = 0;                    // dernier relevé, et son heure
function mixMeters() {
  const e = LV || ST?.engine, zs = e?.zones || [], es = {};
  (e?.sources || []).forEach(x => es[x.name] = x);
  const pk = id => id && es[id] && es[id].state === "sound" && es[id].peak !== undefined ? es[id].peak : -120;
  for (let z = 1; z <= (DSP?.zones || 0); z++) {
    const c = $("#mz" + z), zi = zs[z - 1] || {};
    if (!c) continue;
    const v = c.querySelectorAll(".vu");
    vuSet(v[0], pk(zi.source)); vuSet(v[1], pk(zi.mix)); vuSet(v[2], pk(zi.mix2));
    vuSet(v[3], zi.in ? zi.in[0][0] : -120); vuSet(v[4], zi.in ? zi.in[1][0] : -120);
    satRender(z, zi, e?.pid);
  }
  $("#fxLive").classList.toggle("on", zs.some(zi => zi.fx) && !!EQV?.fx_bypass);   // bypass, traîne qui s'éteint
  $("#dlyLive").classList.toggle("on", zs.some(zi => zi.dly) && !!EQV?.dly_bypass);
  sirLive();
  mxrMeters(zs);
  limRender();
}
async function pollLevel() {              // vumètres de la console, 8 fois par seconde tant qu'elle est affichée
  if ($("#tab-mix").hidden || document.hidden) return;
  const bands = bandsShown();
  try { LV = await api("/api/level" + (bands ? "?bands=1" : "")); LVT = performance.now(); mixMeters(); } catch (_) { /* moteur arrêté */ }
  if (bands) bandsRun();
}

