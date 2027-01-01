/* ---------- sirène dub : pad à tenir (demande renouvelée chaque seconde : le Pi la relâche seul si la page disparaît), maintien,
 * courbe à glisser, réglages repliés (comme AudioPiTx) */
const SIR = { held: false, latch: false, t: 0, lt: -1e9, n: 0, busy: Promise.resolve() };   // lt : dernier geste ici ; n : envois en attente
const fmtSt = v => [(v > 0 ? "+" : v < 0 ? "−" : "") + Math.abs(v), "dt"];
const snapRate = v => v < 1 ? Math.round(v * 100) / 100 : v < 10 ? Math.round(v * 10) / 10 : Math.round(v);
function sirSend(body) {                   // dans l'ordre d'appui, jamais deux à la fois
  SIR.n++;
  return SIR.busy = SIR.busy.then(() => api("/api/siren", body)).then(r => { SIR.latch = r.mode === "latch"; sirLive(); },
    e => { SIR.latch = false; toast("Sirène", e.message, "err"); }).finally(() => SIR.n--);
}
function sirPress(on) {
  if (on === SIR.held) return;
  SIR.held = on; SIR.lt = performance.now();
  clearInterval(SIR.t);
  if (on) {
    SIR.latch = false;
    sirSend({ gate: 1, mode: "hold" });
    SIR.t = setInterval(() => SIR.held && !SIR.n && sirSend({ gate: 1, mode: "hold" }), 1000);    // réseau lent : pas d'empilement
  } else sirSend({ gate: 0 });
  sirLive();
}
const FXS = (k, o) => KE[k] = Slide(keHost(k), { change: v => setEq({ [k]: v }), ...o });      // niveau : un curseur
FXK("sir_pitch", { label: "Hauteur", aria: "Hauteur de la sirène", min: 30, max: 5000, log: true, def: 600, small: true, snap: snapHz, fmt: fmtHz });
FXS("sir_level", { aria: "Niveau de la sirène (crête, dBFS)", min: -60, max: -3, step: .5, def: -18, fmt: fmtDb });
FXK("sir_tone", { label: "Tonalité", aria: "Tonalité de la sirène (passe-bas)", small: true, min: 200, max: 20000, log: true, def: 6000, snap: snapHz, fmt: fmtHz });
FXK("sir_rate", { label: "Vitesse", aria: "Vitesse de la modulation de la sirène", small: true, min: .05, max: 40, log: true, def: 4,
  snap: snapRate, fmt: v => [nf(v, v < 1 ? 2 : v < 10 ? 1 : 0), "Hz"] });
FXK("sir_depth", { label: "Profondeur", aria: "Profondeur de la modulation de la sirène, en demi-tons de part et d'autre", small: true, min: 0, max: 24, step: .5, def: 5, fmt: v => ["±" + nf(v, v % 1 ? 1 : 0), "dt"] });
FXK("sir_attack", { label: "Attaque", aria: "Attaque de la sirène", small: true, min: 1, max: 2000, log: true, def: 5, snap: v => Math.round(v), fmt: fmtMs });
FXK("sir_release", { label: "Relâchement", aria: "Relâchement de la sirène (−60 dB au bout de ce temps)", small: true, min: 5, max: 8000, log: true, def: 600, snap: v => v < 100 ? Math.round(v) : Math.round(v / 10) * 10, fmt: fmtMs });
FXK("sir_sweep", { label: "Glissé", aria: "Glissé de hauteur de la sirène pendant le relâchement, en demi-tons", small: true, min: -36, max: 36, step: 1, def: -12, bip: true, fmt: fmtSt });
$$("[data-swave]").forEach(b => b.onclick = () => setEq({ sir_wave: +b.dataset.swave }));
$$("[data-slfo]").forEach(b => b.onclick = () => setEq({ sir_lfo: +b.dataset.slfo }));
{
  const pad = $("#sirPad"), key = e => e.key === " " || e.key === "Enter";
  pad.addEventListener("pointerdown", e => { if (e.button) return; pad.setPointerCapture(e.pointerId); e.preventDefault(); pad.focus(); sirPress(true); });
  for (const ev of ["pointerup", "pointercancel", "lostpointercapture", "blur"]) pad.addEventListener(ev, () => sirPress(false));
  pad.addEventListener("contextmenu", e => e.preventDefault());
  pad.addEventListener("keydown", e => { if (key(e)) { e.preventDefault(); if (!e.repeat) sirPress(true); } });
  pad.addEventListener("keyup", e => { if (key(e)) { e.preventDefault(); sirPress(false); } });
  // courbe : glisser règle la hauteur (vertical) et la vitesse (horizontal) ; un axe ne bouge qu'après 6 px
  const cv = $("#sirCurve");
  let g = null;
  cv.addEventListener("pointerdown", e => { if (e.button || !EQV) return; cv.setPointerCapture(e.pointerId); e.preventDefault();
    g = {x: e.clientX, y: e.clientY, p: EQV.sir_pitch, r: EQV.sir_rate, h: false, v: false}; dragging = true; });
  cv.addEventListener("pointermove", e => {
    if (!g) return;
    const x = e.clientX - g.x, y = g.y - e.clientY, z = {};
    g.h = g.h || Math.abs(x) > 6; g.v = g.v || Math.abs(y) > 6;
    if (g.v) z.sir_pitch = clamp(snapHz(g.p * Math.pow(5000 / 30, y / cv.clientHeight / SIR_Y)), 30, 5000);
    if (g.h) z.sir_rate = clamp(snapRate(g.r * Math.pow(800, x / cv.clientWidth)), 0.05, 40);
    for (const k in z) if (z[k] === EQV[k]) delete z[k];
    if (Object.keys(z).length) setEq(z);
  });
  for (const ev of ["pointerup", "pointercancel", "lostpointercapture"]) cv.addEventListener(ev, () => { if (g) { g = null; dragging = false; } });
  $("#sirHold").onclick = () => { SIR.latch = !SIR.latch; SIR.lt = performance.now(); sirLive(); sirSend(SIR.latch ? { gate: 1, mode: "latch" } : { gate: 0 }); };
}
/* Réglages de la sirène et du son 8 bits : repliés par défaut, ouverts d'une icône ; retenus dans ce navigateur */
const SET_KEY = "audiopirx-sirene", SETS = {sirSet: "sirEdit", chipSet: "chipEdit"};
let setOpen = [];
try { setOpen = JSON.parse(localStorage.getItem(SET_KEY) || "[]").filter(id => id in SETS); } catch (_) {}
function showSet(id, on) {
  $("#" + id).hidden = !on;
  $("#" + SETS[id]).setAttribute("aria-expanded", on);
}
for (const id in SETS) {
  showSet(id, setOpen.includes(id));
  $("#" + SETS[id]).onclick = () => {
    const on = $("#" + id).hidden;
    showSet(id, on);
    setOpen = setOpen.filter(x => x !== id).concat(on ? [id] : []);
    try { localStorage.setItem(SET_KEY, JSON.stringify(setOpen)); } catch (_) {}
  };
}
/* Hauteur dans le temps : 1,5 s tenue, puis le relâchement avec son glissé (à son échelle) ; formes du moteur (sir_lfo_at).
 * L'enveloppe se lit à l'opacité du trait : attaque, puis extinction */
const SIR_Y = 0.8;                                       // part de la hauteur de la courbe pour 30 Hz à 5 kHz
const SIR_LFO = [p => Math.sin(2 * Math.PI * p), p => p < 0.5 ? 4 * p - 1 : 3 - 4 * p, p => p < 0.5 ? 1 : -1, p => 2 * p - 1, p => 1 - 2 * p];
function sirCurve() {
  const T = 1.5, rel = EQV.sir_release / 1000, off = 600 * clamp(T / (T + rel), 0.55, 0.85), lfo = SIR_LFO[EQV.sir_lfo] || SIR_LFO[1], oct = Math.log2(5000 / 30);
  const pts = [], y0 = Math.log2(EQV.sir_pitch / 30);
  for (let x = 0; x <= 600; x++) {
    const u = Math.max(0, (x - off) / (600 - off)), t = x < off ? x / off * T : T + u * rel, p = t * EQV.sir_rate;
    const y = 50 + 100 * SIR_Y * (0.5 - (y0 + (EQV.sir_depth * lfo(p - Math.floor(p)) + u * EQV.sir_sweep) / 12) / oct);
    pts.push(x + " " + clamp(y, 2, 98).toFixed(1));
  }
  $("#sirPath").setAttribute("d", "M" + pts.join("L"));
  const st = $$("#sirGrad stop");
  st[1].setAttribute("offset", (Math.min(1, EQV.sir_attack / 1000 / T) * off / 600).toFixed(3));
  st[2].setAttribute("offset", (off / 600).toFixed(3));
  const hz = $("#sirHz");
  hz.textContent = fmtHz(EQV.sir_pitch).join(" ");
  hz.classList.toggle("low", y0 > oct / 2);              // hors du chemin de la courbe
}
/* ---------- sons 8 bits (même plugin) : huit touches, un son par appui ; réglages du son en cours. Les sons mémorisés viennent de
 * l'état du plugin (« nom|wave=2,pitch=880,… ») ; le Pi les joue lui-même (/api/siren) */
const CHIP = { snd: [], on: false, lt: -1e9 };           // snd : [{name, v}] ; on : son maintenu ; lt : dernier geste
const CHK = ["wave", "pitch", "slide", "seq", "rate", "len", "hold"];
const CHW = [["Impulsion 12,5 %", "M1 10V2h2v8h9V2h2v8h8"], ["Impulsion 25 %", "M1 10V2h3v8h8V2h3v8h7"], ["Carré", "M1 10V2h5.5v8H12V2h5.5v8H23"],
  ["Triangle en marches", "M1 10h2V8h2V6h2V4h2V2h4v2h2v2h2v2h2v2h3"], ["Bruit", "M1 7h1V3h2v7h1V5h3V2h1v6h2V4h1v6h3V3h1v5h2V2h1v7h2V5h2"],
  ["Bruit métallique", "M1 10V2h1v8h2V4h1v6h1V2h2v8h1V2h1v8h2V4h1v6h1V2h2v8h1V2h1v8h2V4h1v6h1V2h1"]];
const CHQ = [["Une note", [0]], ["Deux notes", [0, 7]], ["Montée", [0, 4, 7, 12, 16, 19, 24]], ["Chute", [0, -4, -7, -12]],
  ["Fanfare", [0, null, 0, 0, 4, 4, 7, 7, null, 4, 12]], ["Arpège en boucle", [0, 4, 7, 0, 4, 7], 1], ["Octaves en boucle", [0, 12, 0, 12, 0, 12], 1],
  ["Ordinateur, en boucle", [0, 12, -5, 7, 3, 15, -9, 10], 1]];     // motifs du moteur (CHP_SEQ), null : silence ; 1 : en boucle
function chipSounds(d) {
  const out = [];
  for (let i = 1; d && typeof d["s" + i] === "string"; i++) {
    const s = d["s" + i], p = s.lastIndexOf("|"), v = Object.fromEntries(s.slice(p + 1).split(",").map(x => x.split("=")));
    out.push({ name: s.slice(0, p), v: Object.fromEntries(CHK.map(k => ["chp_" + k, +v[k]])) });
  }
  return out;
}
const chipDesc = v => [(CHW[v.chp_wave] || CHW[2])[0], fmtHz(v.chp_pitch).join(" "), (CHQ[v.chp_seq] || CHQ[0])[0], fmtMs(v.chp_len).join(" ")].join(" · ");
const chipSame = v => CHK.every(k => Math.abs(v["chp_" + k] - EQV["chp_" + k]) <= 0.06);
function chipSend(n, mode = CHIP.on ? "latch" : "once") {   // après les réglages en attente, dans l'ordre d'appui
  CHIP.lt = performance.now();
  SIR.busy = SIR.busy.then(async () => {
    if (mode !== "stop") for (let i = 0; i < 50 && eqTx.run; i++) await new Promise(ok => setTimeout(ok, 20));
    const v = await api("/api/siren", { chip: n, mode });
    CHIP.lt = performance.now();
    if (n) { eqTx.seq++; Object.assign(EQV, v); renderEq(); }      // seq : une lecture des réglages partie avant ne compte plus
  }).catch(e => { CHIP.on = false; sirLive(); toast("Son 8 bits", e.message, "err"); });
}
function chipHold(on) {
  CHIP.on = on;
  chipSend(0, on ? "latch" : "stop");
  sirLive();
}
function chipPad(n) {                      // maintenu : le même son l'arrête, un autre prend sa place
  if (CHIP.on && n === EQV.chp_sel) chipHold(false);
  else chipSend(n);
}
async function chipSave() {                // réglages en cours rangés dans le son choisi
  const n = EQV.chp_sel;
  try {
    await api("/api/eq", { ...Object.fromEntries(CHK.map(k => ["chp_" + k, EQV["chp_" + k]])), chp_sel: n });
    await api("/api/plugins", { action: "command", id: "siren", command: "chipsave" });
    toast("Son 8 bits", `son ${n} enregistré`, "ok");
  } catch (e) { return toast("Son 8 bits", e.message, "err"); }
  setTimeout(pollEq, 400);
}
/* Forme d'un son sur sa touche : sa hauteur du début à la fin (motif et glissé), ou un souffle pour les bruits */
function chipShape(v) {
  if (v.chp_wave > 3) return "M" + [3, 15, 4, 14, 6, 13, 8, 12, 10, 11].map((y, i) => (3 + i * 4.2).toFixed(1) + " " + y).join("L");
  const [, a, loop] = CHQ[v.chp_seq] || CHQ[0], n = Math.max(0.01, v.chp_len * v.chp_rate / 1000);     // n : durée en notes
  const k = Math.min(loop ? 8 : a.length, Math.ceil(n)), end = loop ? Math.min(n, 8) : n, P = [];      // hors boucle, la dernière note est tenue
  for (let i = 0; i < k; i++) {
    const s = a[i % a.length], t0 = i / end, t1 = i === k - 1 ? 1 : Math.min(1, (i + 1) / end);
    if (s !== null) P.push([t0, s + v.chp_slide * t0], [t1, s + v.chp_slide * t1]);
  }
  const ys = P.map(p => p[1]), lo = Math.min(...ys), hi = Math.max(...ys), sp = Math.max(7, hi - lo);
  return "M" + P.map(([t, s]) => `${(3 + t * 38).toFixed(1)} ${(9 + ((lo + hi) / 2 - s) / sp * 13).toFixed(1)}`).join("L");
}
function chipRender(d) {                   // plugin arrêté, ou d'avant la version 1.1 : pas de sons 8 bits
  const snd = chipSounds(d), box = $("#chipPads");
  $("#chip").hidden = !snd.length;
  if (JSON.stringify(snd) === JSON.stringify(CHIP.snd)) return;
  CHIP.snd = snd;
  if (box.childElementCount !== snd.length) {
    box.innerHTML = snd.map((_, i) => `<button class="chpad" type="button" data-chip="${i + 1}"><svg viewBox="0 0 44 18" aria-hidden="true"><path/></svg><span></span></button>`).join("");
    for (const b of box.children) {
      const go = () => EQV && chipPad(+b.dataset.chip);
      b.addEventListener("pointerdown", e => { if (!e.button) { e.preventDefault(); b.focus({ preventScroll: true }); go(); } });   // son dès l'appui
      b.addEventListener("keydown", e => { if (e.key === " " || e.key === "Enter") { e.preventDefault(); if (!e.repeat) go(); } });
    }
  }
  if (EQV) chipDraw();
}
function chipDraw() {
  for (const b of $("#chipPads").children) {
    const n = +b.dataset.chip, s = CHIP.snd[n - 1], cur = n === EQV.chp_sel;
    if (b.dataset.name !== s.name) { b.dataset.name = s.name; b.querySelector("span").textContent = s.name; }
    const d = chipShape(s.v), path = b.querySelector("path");
    if (path.getAttribute("d") !== d) path.setAttribute("d", d);
    b.setAttribute("aria-current", cur);
    b.classList.toggle("edited", cur && !chipSame(s.v));
    const t = `${s.name} · ${chipDesc(s.v)}`;
    if (b.dataset.tip !== t) { b.dataset.tip = t; b.title = t; }
  }
  const cur = CHIP.snd[EQV.chp_sel - 1], ok = !cur || chipSame(cur.v), sv = $("#chipSave");
  sv.disabled = ok;
  if (sv.dataset.ok !== String(ok)) { sv.dataset.ok = ok; sv.textContent = ok ? "Son enregistré" : "Enregistrer le son"; }
  for (const b of $$("[data-cwave]")) b.setAttribute("aria-pressed", +b.dataset.cwave === EQV.chp_wave);
  for (const b of $$("[data-cseq]")) b.setAttribute("aria-pressed", +b.dataset.cseq === EQV.chp_seq);
}
{
  const ico = p => `<svg viewBox="0 0 24 12" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linejoin="round" aria-hidden="true"><path d="${p}"/></svg>`;
  const notes = a => {
    const lo = Math.min(...a), w = 22 / a.length, k = 9 / Math.max(12, Math.max(...a) - lo);
    return a.map((s, i) => s === null ? "" : `M${(1 + i * w).toFixed(1)} ${(10.5 - (s - lo) * k).toFixed(1)}h${Math.max(1, w - 1).toFixed(1)}`).join("");
  };
  const btn = (k, i, t, p) => `<button type="button" data-${k}="${i}" title="${t}" aria-label="${t}">${ico(p)}</button>`;
  $("#chipWave").innerHTML = CHW.map(([t, p], i) => btn("cwave", i, t, p)).join("");
  $("#chipSeq").innerHTML = CHQ.map(([t, a], i) => btn("cseq", i, t, notes(a))).join("");
  $$("[data-cwave]").forEach(b => b.onclick = () => setEq({ chp_wave: +b.dataset.cwave }));
  $$("[data-cseq]").forEach(b => b.onclick = () => setEq({ chp_seq: +b.dataset.cseq }));
  $("#chipPlay").onclick = () => chipSend(0);
  $("#chipHold").onclick = () => chipHold(!CHIP.on);
  $("#chipSave").onclick = chipSave;
}
FXS("chp_level", { aria: "Niveau des sons 8 bits (crête, dBFS)", min: -60, max: -3, step: .5, def: -18, fmt: fmtDb });
FXK("chp_pitch", { label: "Hauteur", aria: "Hauteur du son 8 bits, au départ", small: true, min: 30, max: 5000, log: true, def: 880, snap: snapHz, fmt: fmtHz });
FXK("chp_slide", { label: "Glissé", aria: "Glissé de la hauteur jusqu'à la fin du son 8 bits, en demi-tons", small: true, min: -48, max: 48, step: 1, def: 0, bip: true, fmt: fmtSt });
FXK("chp_rate", { label: "Vitesse", aria: "Vitesse du motif du son 8 bits, en notes par seconde", small: true, min: 1, max: 40, log: true, def: 14, snap: v => v < 10 ? Math.round(v * 2) / 2 : Math.round(v), fmt: v => [nf(v, v % 1 ? 1 : 0), "/s"] });
FXK("chp_len", { label: "Durée", aria: "Durée du son 8 bits", small: true, min: 20, max: 3000, log: true, def: 450, snap: v => v < 100 ? Math.round(v) : Math.round(v / 10) * 10, fmt: fmtMs });
FXK("chp_hold", { label: "Tenue", aria: "Tenue du son 8 bits à plein niveau avant la descente, en pourcentage de la durée", small: true, min: 0, max: 100, step: 5, def: 15, fmt: fmtPct });
function sirLive() {                       // sirène qui sonne : relevé du moteur, ou appui en cours
  const gate = !!LV?.siren, calm = performance.now() - SIR.lt > 1000 && !SIR.n;
  if (calm && !SIR.held && LV && "siren" in LV) SIR.latch = gate;          // déclenchée ou arrêtée ailleurs (MIDI, autre page) : vue comme maintenue
  $("#sirPad").setAttribute("aria-pressed", SIR.held || SIR.latch);
  $("#sirCard").classList.toggle("live", SIR.held || SIR.latch);
  $("#sirLive").hidden = !(SIR.held || SIR.latch || CHIP.on || (LV?.zones || []).some(z => z.sir));
  $("#sirHold").setAttribute("aria-checked", SIR.latch);
  if (LV?.eq && "chp_gate" in LV.eq && performance.now() - CHIP.lt > 1000) CHIP.on = !!LV.eq.chp_gate;   // son maintenu ou arrêté ailleurs : suivi de même
  $("#chipHold").setAttribute("aria-checked", CHIP.on);
  for (const b of $("#chipPads").children) b.setAttribute("aria-pressed", CHIP.on && +b.dataset.chip === EQV?.chp_sel);
}

