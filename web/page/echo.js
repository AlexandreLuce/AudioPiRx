/* Réponse dans le temps de l'écho et de la réverbération (comme AudioPiTx) : son direct, répétitions au-dessus de
 * -60 dB, enveloppe de la traîne (pointillés : aigus, plus courts selon l'amortissement) */
let XW = 640, XH = 150, fxSpan = 0;
const XL = 34, XR = 10, XT = 10, XB = 20, XDB = -60;
new ResizeObserver(() => {
  const w = Math.round($("#fxSvg").clientWidth);
  if (!w || w === XW) return;
  XW = w; XH = clamp(Math.round(w * 0.22), 140, 200);
  $("#fxSvg").setAttribute("viewBox", `0 0 ${XW} ${XH}`);
  fxSpan = 0;
  if (EQV && EQV.echo_time) drawFx();
}).observe($("#fxSvg"));
function fxRepeats() {
  const l = EQV.echo_level / 100, fb = EQV.echo_fb / 100;
  if (l <= 0) return 0;
  const lead = 20 * Math.log10(l);
  if (lead < XDB) return 0;
  return fb <= 0 ? 1 : Math.min(200, 1 + Math.floor((lead - XDB) / (-20 * Math.log10(fb))));
}
function drawFx() {
  const E = EQV, n = fxRepeats(), hf = E.rev_time * (1 - 0.92 * E.rev_damp / 100);
  const need = Math.max(n * E.echo_time / 1000, E.rev_level > 0 ? E.rev_pre / 1000 + E.rev_time : 0, 0.3);
  const span = [0.5, 1, 2, 3, 5, 8, 12, 20].find(v => v >= need * 1.05) || 20;
  const tx = t => XL + t / span * (XW - XL - XR), dyx = db => XT + Math.max(XDB, Math.min(0, db)) / XDB * (XH - XT - XB);
  if (span !== fxSpan) {
    fxSpan = span;
    let g = "";
    const step = span <= 1 ? 0.1 : span <= 3 ? 0.5 : span <= 8 ? 1 : 2;
    for (let t = 0; t <= span + 1e-9; t += step) {
      const x = tx(t).toFixed(1), lab = t.toLocaleString("fr-FR", { maximumFractionDigits: 1 }) + (t ? "" : " s");
      g += `<line class="gl" x1="${x}" x2="${x}" y1="${XT}" y2="${XH - XB}"/><text x="${x}" y="${XH - 6}" text-anchor="${t ? t >= span - 1e-9 ? "end" : "middle" : "start"}">${lab}</text>`;
    }
    for (const d of [0, -20, -40, -60]) {
      const y = dyx(d).toFixed(1);
      g += `<line class="gl${d ? "" : " z"}" x1="${XL}" x2="${XW - XR}" y1="${y}" y2="${y}"/><text x="${XL - 6}" y="${y}" text-anchor="end" dominant-baseline="central">${d}</text>`;
    }
    $("#fxGrid").innerHTML = g;
  }
  const y0 = dyx(XDB).toFixed(1);
  let taps = `<line class="d" x1="${tx(0).toFixed(1)}" x2="${tx(0).toFixed(1)}" y1="${y0}" y2="${dyx(0).toFixed(1)}"><title>Son direct</title></line>`;
  for (let k = 1; k <= n && k * E.echo_time / 1000 <= span; k++) {
    const db = 20 * Math.log10(E.echo_level / 100) + (k - 1) * 20 * Math.log10(Math.max(E.echo_fb / 100, 1e-9));
    const x = tx(k * E.echo_time / 1000).toFixed(1), side = E.echo_ping ? (k % 2 ? "l" : "r") : "l";
    taps += `<line class="${side}" x1="${x}" x2="${x}" y1="${y0}" y2="${dyx(db).toFixed(1)}"/>`;
  }
  $("#fxTaps").innerHTML = taps;
  if (E.rev_level > 0) {
    const a = E.rev_pre / 1000, top = 20 * Math.log10(E.rev_level / 100) - 6;
    const xe = t => tx(Math.min(span, t)).toFixed(1), at = (T, t) => dyx(top + (XDB - top) * Math.min(1, (t - a) / T)).toFixed(1);
    $("#fxRev").setAttribute("d", `M${xe(a)} ${y0}L${xe(a)} ${dyx(top).toFixed(1)}L${xe(a + E.rev_time)} ${at(E.rev_time, Math.min(span, a + E.rev_time))}L${xe(a + E.rev_time)} ${y0}Z`);
    $("#fxRevHf").setAttribute("d", E.rev_damp > 0 ? `M${xe(a)} ${dyx(top).toFixed(1)}L${xe(a + hf)} ${at(hf, Math.min(span, a + hf))}` : "");
  } else { $("#fxRev").setAttribute("d", ""); $("#fxRevHf").setAttribute("d", ""); }
}
