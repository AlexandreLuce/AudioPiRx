/* ---------- courbes : même calcul que le moteur (engine/dsp.h), filtre en arbre compris */
const FS = () => (ST?.engine?.rate) || 48000;
function design(t, f, q) {
  const fs = FS(), w = 2 * Math.PI * f / fs, cw = Math.cos(w), al = Math.sin(w) / (2 * q), a0 = 1 + al;
  const b = t === "HP" ? [(1 + cw) / 2 / a0, -(1 + cw) / a0, (1 + cw) / 2 / a0] : t === "LP" ? [(1 - cw) / 2 / a0, (1 - cw) / a0, (1 - cw) / 2 / a0] : [(1 - al) / a0, -2 * cw / a0, 1];
  return [...b, -2 * cw / a0, (1 - al) / a0];
}
function ap1(f) { const t = Math.tan(Math.PI * f / FS()), a = (t - 1) / (t + 1); return [a, 1, 0, a, 0]; }
function plan(i) {
  const o = out(i), slope = +DSP.xo_slope, nbq = { 12: 1, 24: 2, 48: 4 }[slope];
  if (o.src === "off") return { c: [], sign: 0 };
  const F = [...new Set(Array.from({ length: nch() }, (_, j) => out(j)).filter(b => b.src === o.src && b.zone === o.zone).flatMap(b => [b.hp, b.lp]).filter(x => x > 0))].sort((a, b) => a - b);
  const secs = []; let sign = 1;
  for (const f of F) {
    let t;
    if (o.hp && f <= o.hp * (1 + 1e-6)) t = "HP"; else if (o.lp && Math.abs(f - o.lp) < 1e-6 * f) t = "LP"; else if (o.lp && f > o.lp) t = "AP"; else continue;
    if (t === "HP" && slope === 12) sign = -sign;
    if (t === "AP" && nbq === 1) { secs.push(["AP1", f]); continue; }
    for (let m = 0; m < (t === "AP" ? nbq / 2 : nbq); m++) secs.push([t, f]);
  }
  if (o.sub) secs.push(["SUB", o.sub]);
  const c = []; let rank = 0;
  secs.forEach(([t, f], j) => {
    if (j && (t !== secs[j - 1][0] || f !== secs[j - 1][1])) rank = 0;
    if (t === "AP1") { c.push(ap1(f)); return; }
    const q = t === "SUB" ? Math.SQRT1_2 : slope === 12 ? 0.5 : slope === 24 ? Math.SQRT1_2 : [0.5411961, 1.30656296][rank & 1];
    c.push(design(t === "SUB" ? "HP" : t, f, q)); rank++;
  });
  return { c, sign: sign * Math.pow(10, o.gain / 20) * (o.inv ? -1 : 1) };
}
function H(p, f) {           // réponse complexe d'une voie à f (sans le retard)
  const w = 2 * Math.PI * f / FS(), zr = Math.cos(w), zi = -Math.sin(w), z2r = zr * zr - zi * zi, z2i = 2 * zr * zi;
  let re = p.sign, im = 0;
  for (const [b0, b1, b2, a1, a2] of p.c) {
    const nr = b0 + b1 * zr + b2 * z2r, ni = b1 * zi + b2 * z2i, dr = 1 + a1 * zr + a2 * z2r, di = a1 * zi + a2 * z2i, dd = dr * dr + di * di;
    const hr = (nr * dr + ni * di) / dd, hi = (ni * dr - nr * di) / dd, r2 = re * hr - im * hi; im = re * hi + im * hr; re = r2;
  }
  return [re, im];
}
function draw() {
  const cv = $("#cv"); if (!DSP || cv.offsetParent === null) return;
  const g = cv.getContext("2d"), W = cv.width, Hh = cv.height;
  const x = f => Math.log(f / 20) / Math.log(1000) * W, y = db => (9 - db) / 57 * Hh;
  g.clearRect(0, 0, W, Hh); g.lineWidth = 1; g.strokeStyle = "#1f2a35"; g.fillStyle = "#5b6b7a"; g.font = "17px system-ui";
  for (const f of [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000]) { g.beginPath(); g.moveTo(x(f), 0); g.lineTo(x(f), Hh); g.stroke(); g.fillText(f >= 1000 ? f / 1000 + "k" : f, x(f) + 3, Hh - 6); }
  for (const db of [6, 0, -12, -24, -36]) { g.beginPath(); g.moveTo(0, y(db)); g.lineTo(W, y(db)); g.stroke(); if (db !== 6) g.fillText(db + " dB", 4, y(db) - 4); }
  const plans = Array.from({ length: nch() }, (_, i) => plan(i)), groups = {}, leg = [];
  const curve = (col, fn, w, dash) => { g.strokeStyle = col; g.lineWidth = w; g.setLineDash(dash || []); g.beginPath(); for (let k = 0; k <= 300; k++) { const f = 20 * Math.pow(1000, k / 300), v = Math.max(-48, fn(f)); k ? g.lineTo(x(f), y(v)) : g.moveTo(x(f), y(v)); } g.stroke(); g.setLineDash([]); };
  const db = ([r, i]) => 10 * Math.log10(r * r + i * i + 1e-12);
  plans.forEach((p, i) => {
    if (!p.c.length && out(i).src === "off") return;
    curve(OCOL[i], f => db(H(p, f)), 2.5);
    const o = out(i), key = `${o.zone}${o.src}`; (groups[key] = groups[key] || []).push(i);
    leg.push(`<b style="color:${OCOL[i]}">${esc(o.name || chanLabel(i))}</b>`);
  });
  for (const ids of Object.values(groups)) if (ids.length > 1)
    curve("#e6edf3", f => db(ids.map(i => H(plans[i], f)).reduce((a, b) => [a[0] + b[0], a[1] + b[1]], [0, 0])), 1.5, [6, 5]);
  $("#legend").innerHTML = leg.join(" · ") + (Object.values(groups).some(v => v.length > 1) ? " · <b>pointillés</b> : somme des voies d'une même entrée (sans les retards)" : "");
}
