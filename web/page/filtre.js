/* ---------- filtre double, sirène, délai, écho et réverbération (plugins), appliqués aux mêmes zones que les égaliseurs */
const fmtPct = v => [String(Math.round(v)), "%"];
const fmtMs = v => v >= 1000 ? [nf(v / 1000, 2), "s"] : [String(Math.round(v)), "ms"];
const fmtS = v => [nf(v, v < 10 ? 2 : 1), "s"];
const SEEN = {};                          // un graphique n'est redessiné que si ses réglages ont changé
const fresh = (k, v) => { v = JSON.stringify(v); if (SEEN[k] === v) return false; SEEN[k] = v; return true; };
const keysOf = (...pre) => Object.keys(EQV).filter(k => pre.some(p => k.startsWith(p))).map(k => EQV[k]);
const FXK = (k, o) => KE[k] = Knob(keHost(k), Object.assign({ change: v => setEq({ [k]: v }) }, o));
FXK("echo_level", { label: "Niveau", aria: "Niveau de l'écho", min: 0, max: 100, step: 1, def: 20, fmt: fmtPct });
FXK("echo_time", { label: "Temps", aria: "Temps de l'écho", small: true, min: 10, max: 2000, log: true, def: 350, snap: v => Math.round(v), fmt: fmtMs });
FXK("echo_fb", { label: "Répétitions", aria: "Répétitions de l'écho", small: true, min: 0, max: 95, step: 1, def: 30, fmt: fmtPct });
FXK("echo_tone", { label: "Tonalité", aria: "Tonalité de l'écho", small: true, min: 500, max: 20000, log: true, def: 6000, snap: snapHz, fmt: fmtHz });
FXK("rev_level", { label: "Niveau", aria: "Niveau de la réverbération", min: 0, max: 100, step: 1, def: 25, fmt: fmtPct });
FXK("rev_size", { label: "Taille", aria: "Taille de la réverbération", small: true, min: 0, max: 100, step: 1, def: 60, fmt: fmtPct });
FXK("rev_time", { label: "Durée", aria: "Durée de la réverbération", small: true, min: .2, max: 10, log: true, def: 2, snap: v => Math.round(v * 10) / 10, fmt: fmtS });
FXK("rev_damp", { label: "Amortis.", aria: "Amortissement de la réverbération", small: true, min: 0, max: 100, step: 1, def: 40, fmt: fmtPct });
FXK("rev_pre", { label: "Pré-délai", aria: "Pré-délai de la réverbération", small: true, min: 0, max: 250, step: 1, def: 20, fmt: v => [String(Math.round(v)), "ms"] });
$("#fxByp").onclick = () => setEq({ fx_bypass: EQV.fx_bypass ? 0 : 1 });
$$("[data-eping]").forEach(b => b.onclick = () => setEq({ echo_ping: +b.dataset.eping }));
function tapTempo(sel, key) {              // moyenne des derniers intervalles entre deux appuis
  let taps = [];
  const b = $(sel);
  b.onclick = () => {
    const t = performance.now();
    if (taps.length && t - taps[taps.length - 1] > 2500) taps = [];
    taps.push(t); if (taps.length > 6) taps.shift();
    b.setAttribute("aria-pressed", "true"); setTimeout(() => b.setAttribute("aria-pressed", "false"), 90);
    if (taps.length >= 2) setEq({ [key]: clamp(Math.round((taps[taps.length - 1] - taps[0]) / (taps.length - 1)), 10, 2000) });
  };
}
tapTempo("#fxTap", "echo_time"); tapTempo("#dlyTap", "dly_time");
/* Filtre double : mêmes formules que le moteur (fx.h), réponse d'un filtre à variables d'état trapézoïdal = celle des
 * filtres du « Audio EQ Cookbook » ; un kill remplace le filtre par son complément */
const FW = 640, FH = 200, FL = 20, FR = 20000, FDB = [-36, 24], FPL = 34, FPR = 10, FPT = 12, FPB = 22, FU = [{ n: 1, p: "flt_" }, { n: 2, p: "flt2_" }];
const outRate = () => LV?.rate || ST?.engine?.rate || 48000;
const fx2 = f => FPL + Math.log(f / FL) / Math.log(FR / FL) * (FW - FPL - FPR), fy = db => FPT + (FDB[1] - clamp(db, FDB[0], FDB[1])) / (FDB[1] - FDB[0]) * (FH - FPT - FPB);
const fry = r => FH - FPB - r / 100 * (FH - FPT - FPB);        // résonance -> hauteur du point
function fltQ(t, sl, r) {                  // Q de chaque étage selon la résonance (0 à 100 %)
  const u = r / 100, q1 = Math.SQRT1_2 * Math.pow(12 / Math.SQRT1_2, u);
  return t !== 2 && sl ? [0.5411961, 1.306563 * Math.pow(12 / 1.306563, u)] : sl ? [q1, q1] : [q1];
}
function magDb([b0, b1, b2, a1, a2], w) {  // module d'un filtre du second ordre à la pulsation w
  const c1 = Math.cos(w), s1 = Math.sin(w), c2 = Math.cos(2 * w), s2 = Math.sin(2 * w);
  const nr = b0 + b1 * c1 + b2 * c2, ni = b1 * s1 + b2 * s2, dr = 1 + a1 * c1 + a2 * c2, di = a1 * s1 + a2 * s2;
  return 10 * Math.log10(Math.max((nr * nr + ni * ni) / (dr * dr + di * di), 1e-12));
}
function fltCoef(t, fs, f, q) {
  const w = 2 * Math.PI * Math.min(f, fs * .45) / fs, c = Math.cos(w), al = Math.sin(w) / (2 * q), a0 = 1 + al;
  const b = t === 0 ? [(1 - c) / 2, 1 - c, (1 - c) / 2] : t === 1 ? [(1 + c) / 2, -(1 + c), (1 + c) / 2] : t === 2 ? [al, 0, -al] : [1, -2 * c, 1];   // 3 : réjecteur
  return [b[0] / a0, b[1] / a0, b[2] / a0, -2 * c / a0, (1 - al) / a0];
}
function fuDb(u, fs) {                     // fonction : fréquence -> réponse du filtre u (dB, gain et kill compris)
  const g = k => EQV[u.p + k], t = g("type") | 0;
  if (g("bypass")) return () => 0;
  const kt = t === 2 ? 3 : 1 - t;          // kill : passe-bas <-> passe-haut (Butterworth), passe-bande -> réjecteur
  const C = !g("kill") ? fltQ(t, g("slope"), g("res")).map(q => fltCoef(t, fs, g("freq"), q))
    : t === 2 ? [fltCoef(3, fs, g("freq"), fltQ(2, 0, g("res"))[0])] : fltQ(kt, g("slope"), 0).map(q => fltCoef(kt, fs, g("freq"), q));
  return f => { const w = 2 * Math.PI * Math.min(f, fs * .499) / fs; return C.reduce((x, c) => x + magDb(c, w), 0) + g("gain"); };
}
$("#fltGrid").innerHTML = [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000].map(f => `<line class="gl" x1="${fx2(f)}" x2="${fx2(f)}" y1="${FPT}" y2="${FH - FPB}"/><text x="${fx2(f)}" y="${FH - 7}" text-anchor="${f === 20 ? "start" : f === 20000 ? "end" : "middle"}">${f >= 1000 ? f / 1000 + "k" : f}</text>`).join("")
  + [-36, -24, -12, 0, 12, 24].map(d => `<line class="gl${d ? "" : " z"}" x1="${FPL}" x2="${FW - FPR}" y1="${fy(d)}" y2="${fy(d)}"/><text x="${FPL - 6}" y="${fy(d)}" text-anchor="end" dominant-baseline="central">${d > 0 ? "+" + d : d}</text>`).join("");
function drawFlt() {
  const fs = outRate();
  if (!fresh("flt", [fs, keysOf("flt_", "flt2_")])) return;
  const N = 200, D = FU.map(u => fuDb(u, fs)), sum = [], one = [[], []];
  for (let i = 0; i <= N; i++) {
    const f = FL * Math.pow(FR / FL, i / N), a = D[0](f), b = D[1](f), x = fx2(f).toFixed(1);
    sum.push(x + " " + fy(a + b).toFixed(1)); one[0].push(x + " " + fy(a).toFixed(1)); one[1].push(x + " " + fy(b).toFixed(1));
  }
  $("#fltCurve").setAttribute("d", "M" + sum.join("L"));
  $("#fltArea").setAttribute("d", `M${FPL} ${fy(FDB[0])}L${sum.join("L")}L${FW - FPR} ${fy(FDB[0])}Z`);
  const both = !EQV.flt_bypass && !EQV.flt2_bypass;            // courbe de chaque filtre : seulement s'ils agissent tous les deux
  FU.forEach((u, i) => {
    $(`#fltSvg [data-fc="${u.n}"]`).setAttribute("d", both ? "M" + one[i].join("L") : "");
    const g = $(`#fltSvg [data-fd="${u.n}"]`), f = Math.min(EQV[u.p + "freq"], fs * .45), x = fx2(f).toFixed(1), y = fry(EQV[u.p + "res"]).toFixed(1), l = g.querySelector("line");
    const c = g.querySelector("circle"), t = g.querySelector("text"), yc = fy(D[0](f) + D[1](f)).toFixed(1);
    c.setAttribute("cx", x); c.setAttribute("cy", y); t.setAttribute("x", x); t.setAttribute("y", y);
    for (const [k, v] of [["x1", x], ["x2", x], ["y1", yc], ["y2", y]]) l.setAttribute(k, v);
    g.classList.toggle("off", !!EQV[u.p + "bypass"]); g.classList.toggle("kill", !!EQV[u.p + "kill"] && !EQV[u.p + "bypass"]);
  });
}
/* Courbe de l'égaliseur paramétrique : réponse de chaque bande et leur somme (gain de sortie à part). Même calcul que
 * le moteur (eq_h2, engine/eqfit.h) : courbe analogique, que ses filtres suivent à 0,5 dB près au pire. Dessin à
 * l'échelle 1:1 de la largeur affichée : textes et points gardent leur taille sur un téléphone. */
let PW = 760, PH = 220;
const PXL = 34, PXR = 10, PXT = 12, PXB = 22, PDB = 15, PKILL = -40;
const pfx = f => PXL + Math.log(f / FL) / Math.log(FR / FL) * (PW - PXL - PXR), pfy = db => PXT + (PDB - db) / (2 * PDB) * (PH - PXT - PXB);
const pxf = x => FL * Math.pow(FR / FL, (x - PXL) / (PW - PXL - PXR)), pyd = y => PDB - (y - PXT) / (PH - PXT - PXB) * 2 * PDB;
function peqDb(type, f0, db, q, f) {       // gain (dB) d'une bande à la fréquence f : "pk" cloche, "ls" et "hs" plateaux
  if (!db) return 0;
  const A = Math.pow(10, db / 40), x2 = (f / f0) * (f / f0);
  if (type === "pk") {
    const e = (1 - x2) * (1 - x2);
    return 10 * Math.log10((e + x2 * A * A / (q * q)) / (e + x2 / (A * A * q * q)));
  }
  const e = A * x2 / (q * q), n = (A - x2) * (A - x2) + e, m = (1 - A * x2) * (1 - A * x2) + e;
  return db / 2 + 10 * Math.log10(type === "ls" ? n / m : m / n);
}
$("#peqOne").innerHTML = PBANDS.map(b => `<path class="pone" data-pc="${b.i}" stroke="${b.color}"/>`).join("");
$("#peqDots").innerHTML = PBANDS.map(b => `<g class="pdot" data-pd="${b.i}" tabindex="0" role="button" aria-label="Point de la bande ${b.i} (${b.name}) : glisser, ou flèches, pour régler la fréquence et le gain"><circle class="hit" r="18"/><circle class="pt" r="10" fill="${b.color}"/><text dominant-baseline="central" text-anchor="middle">${b.i}</text></g>`).join("");
function peqGrid() {
  $("#peqGrid").innerHTML = [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000].map(f => `<line class="gl" x1="${pfx(f)}" x2="${pfx(f)}" y1="${PXT}" y2="${PH - PXB}"/><text x="${pfx(f)}" y="${PH - 7}" text-anchor="${f === 20 ? "start" : f === 20000 ? "end" : "middle"}">${f === 10000 && PW < 420 ? "" : f >= 1000 ? f / 1000 + "k" : f}</text>`).join("")
    + [-12, -6, 0, 6, 12].map(d => `<line class="gl${d ? "" : " z"}" x1="${PXL}" x2="${PW - PXR}" y1="${pfy(d)}" y2="${pfy(d)}"/><text x="${PXL - 6}" y="${pfy(d)}" text-anchor="end" dominant-baseline="central">${d > 0 ? "+" + d : d}</text>`).join("");
  $("#peqCg").setAttribute("x2", PW - PXR); $("#peqAg").setAttribute("y2", PH - PXB);
}
peqGrid();
function drawPeq() {
  const fs = outRate();
  if (!fresh("peq", [PW, PH, fs, PBANDS.map(b => ["gain", "freq", "q", "kill", "byp", "shelf"].map(k => EQV[`b${b.i}_${k}`]))])) return;
  const N = 200, sum = [], one = PBANDS.map(() => []), y = db => pfy(clamp(db, -PDB, PDB)).toFixed(1);   // un kill (-40 dB) reste au bas de la grille
  const C = PBANDS.map(b => {
    const g = k => EQV[`b${b.i}_${k}`];
    return [b.side && g("shelf") ? (b.i === 1 ? "ls" : "hs") : "pk", Math.min(g("freq"), fs * .45), g("byp") ? 0 : g("kill") ? PKILL : g("gain"), g("q")];
  });
  for (let i = 0; i <= N; i++) {
    const f = FL * Math.pow(FR / FL, i / N), x = pfx(f).toFixed(1), d = C.map(c => peqDb(...c, f));
    d.forEach((v, j) => one[j].push(x + " " + y(v)));
    sum.push(x + " " + y(d.reduce((a, v) => a + v, 0)));
  }
  $("#peqCurve").setAttribute("d", "M" + sum.join("L"));
  $("#peqArea").setAttribute("d", `M${PXL} ${pfy(0)}L${sum.join("L")}L${PW - PXR} ${pfy(0)}Z`);
  PBANDS.forEach((b, j) => {
    const g = $(`[data-pd="${b.i}"]`);
    $(`[data-pc="${b.i}"]`).setAttribute("d", C[j][2] ? "M" + one[j].join("L") : "");      // bande neutre ou hors service : rien
    g.setAttribute("transform", `translate(${pfx(EQV[`b${b.i}_freq`]).toFixed(1)} ${pfy(EQV[`b${b.i}_gain`]).toFixed(1)})`);
    g.classList.toggle("off", !!EQV[`b${b.i}_byp`]); g.classList.toggle("kill", !!EQV[`b${b.i}_kill`] && !EQV[`b${b.i}_byp`]);
  });
}
new ResizeObserver(() => {
  const w = Math.round($("#peqSvg").clientWidth);
  if (!w || w === PW) return;
  PW = w; PH = clamp(Math.round(w * .24), 190, 250);
  $("#peqSvg").setAttribute("viewBox", `0 0 ${PW} ${PH}`);
  peqGrid();
  if (EQV) drawPeq();
}).observe($("#peqSvg"));
for (const b of PBANDS) {                  // point d'une bande : glisser, molette (gain ; Maj : largeur Q), flèches
  const h = $(`[data-pd="${b.i}"]`), F = `b${b.i}_freq`, G = `b${b.i}_gain`, Q = `b${b.i}_q`;
  const put = (f, g) => { f = snapHz(clamp(f, b.lo, b.hi)); g = clamp(Math.round(g * 2) / 2, -12, 12); if (f !== EQV[F] || g !== EQV[G]) setEq({ [F]: f, [G]: g }); };
  let off = null;                          // écart entre le doigt et le centre du point : il ne saute pas à l'appui
  const at = e => { const r = $("#peqSvg").getBoundingClientRect(); return [(e.clientX - r.left) / r.width * PW, (e.clientY - r.top) / r.height * PH]; };
  h.addEventListener("pointerdown", e => {
    if (e.button || !EQV) return;
    const [x, y] = at(e);
    off = [x - pfx(EQV[F]), y - pfy(EQV[G])];
    h.setPointerCapture(e.pointerId); dragging = true; e.preventDefault(); h.focus({ preventScroll: true });
  });
  h.addEventListener("pointermove", e => { if (off && h.hasPointerCapture(e.pointerId)) { const [x, y] = at(e); put(pxf(x - off[0]), pyd(y - off[1])); } });
  const end = () => { off = null; dragging = false; };
  h.addEventListener("pointerup", end); h.addEventListener("pointercancel", end);
  h.addEventListener("wheel", e => {
    if (!EQV) return;
    e.preventDefault();
    const d = e.deltaY < 0 ? 1 : -1;
    if (e.shiftKey) setEq({ [Q]: clamp(snapQ(EQV[Q] * Math.pow(1.1, d)), .3, b.side && EQV[`b${b.i}_shelf`] ? 2 : 5) });
    else put(EQV[F], EQV[G] + d * .5);
  }, { passive: false });
  h.addEventListener("keydown", e => {
    const m = { ArrowUp: [0, .5], ArrowDown: [0, -.5], ArrowRight: [1, 0], ArrowLeft: [-1, 0] }[e.key];
    if (!m || !EQV) return;
    e.preventDefault();
    put(EQV[F] * Math.pow(1.06, m[0]), EQV[G] + m[1]);
  });
}
