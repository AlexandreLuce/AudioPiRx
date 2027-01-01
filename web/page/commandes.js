/* ---------- widgets de la console (repris d'AudioPiTx) : boutons rotatifs, faders, vumètres */
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const A0 = -135, A1 = 135;
const polar = (r, a) => { const t = (a - 90) * Math.PI / 180; return [50 + r * Math.cos(t), 50 + r * Math.sin(t)]; };
function arc(r, a0, a1) {
  if (a1 - a0 < 0.5) return "";
  const [x0, y0] = polar(r, a0), [x1, y1] = polar(r, a1);
  return `M${x0.toFixed(2)} ${y0.toFixed(2)}A${r} ${r} 0 ${a1 - a0 > 180 ? 1 : 0} 1 ${x1.toFixed(2)} ${y1.toFixed(2)}`;
}
function ticks(zeroAt) {
  let s = "";
  for (let i = 0; i <= 10; i++) {
    const a = A0 + i * 27, [x0, y0] = polar(47, a), [x1, y1] = polar(50, a);
    s += `<line class="tk" x1="${x0.toFixed(1)}" y1="${y0.toFixed(1)}" x2="${x1.toFixed(1)}" y2="${y1.toFixed(1)}"/>`;
  }
  if (zeroAt !== null) {
    const [x0, y0] = polar(45, zeroAt), [x1, y1] = polar(51, zeroAt);
    s += `<line class="tk z" x1="${x0.toFixed(1)}" y1="${y0.toFixed(1)}" x2="${x1.toFixed(1)}" y2="${y1.toFixed(1)}"/>`;
  }
  return s;
}
let dragging = false;                       // un réglage est tenu : l'état relu du Pi ne le remplace pas
const fmtDb = v => [(v > 0 ? "+" : v < 0 ? "−" : "") + Math.abs(v).toFixed(1), "dB"];
const fmtLvl = v => v <= -60 ? ["−∞", "dB"] : fmtDb(v);
const fmtHz = v => v >= 1000 ? [(v / 1000).toLocaleString("fr-FR", { maximumFractionDigits: v >= 10000 ? 1 : 2 }), "kHz"] : [String(Math.round(v)), "Hz"];
const snapHz = v => { const s = v < 100 ? 1 : v < 1000 ? 5 : v < 10000 ? 50 : 100; return Math.round(v / s) * s; };
const snapQ = v => v < 1 ? Math.round(v * 100) / 100 : Math.round(v * 20) / 20;

function Knob(host, o) {
  let lg = Math.log(o.max / o.min);
  const toP = v => o.log ? Math.log(v / o.min) / lg : (v - o.min) / (o.max - o.min);
  const ang = v => A0 + toP(v) * (A1 - A0);
  host.innerHTML = `<div class="kw${o.small ? " s" : ""}"><div class="knob${o.small ? " sm" : ""}" tabindex="0" role="slider" aria-label="${esc(o.aria || o.label)}"
      aria-valuemin="${o.min}" aria-valuemax="${o.max}"><svg viewBox="0 0 100 100" aria-hidden="true">${ticks(o.bip ? ang(0) : null)}
      <path class="trk" d="${arc(40, A0, A1)}"/><path class="val"/></svg><div class="cap"><i></i></div></div>
    <div class="kval"><span></span><em></em></div><small class="klab">${esc(o.label)}</small></div>`;
  const k = host.querySelector(".knob"), val = k.querySelector(".val"), cap = k.querySelector(".cap"), num = host.querySelector(".kval span"), unit = host.querySelector(".kval em");
  const snap = v => clamp(o.log ? (o.snap ? o.snap(v) : v) : Math.round(v / o.step) * o.step, o.min, o.max);
  const fromP = p => snap(o.log ? o.min * Math.exp(clamp(p, 0, 1) * lg) : o.min + clamp(p, 0, 1) * (o.max - o.min));
  let v = o.def, drag = null;
  function draw() {
    const a = ang(v), z = o.bip ? ang(0) : A0;
    val.setAttribute("d", arc(40, Math.min(z, a), Math.max(z, a)));
    cap.style.transform = `rotate(${a}deg)`;
    const [n, u] = o.fmt(v);
    num.textContent = n; unit.textContent = u;
    k.setAttribute("aria-valuenow", v); k.setAttribute("aria-valuetext", n + " " + u);
  }
  function user(nv) { nv = snap(nv); if (nv !== v) { v = nv; draw(); o.change(v); } }
  k.addEventListener("pointerdown", e => { k.setPointerCapture(e.pointerId); drag = { y: e.clientY, p: toP(v) }; dragging = true; e.preventDefault(); k.focus(); });
  k.addEventListener("pointermove", e => {
    if (!drag || !k.hasPointerCapture(e.pointerId)) return;
    user(fromP(drag.p + (drag.y - e.clientY) / (e.shiftKey ? 900 : 180)));
  });
  const end = () => { drag = null; dragging = false; };
  k.addEventListener("pointerup", end);
  k.addEventListener("pointercancel", end);
  k.addEventListener("wheel", e => {
    e.preventDefault();
    const d = e.deltaY < 0 ? 1 : -1;
    user(o.log ? fromP(toP(v) + d * (e.shiftKey ? .005 : .025)) : v + d * o.step * (e.shiftKey ? 1 : 2));
  }, { passive: false });
  k.addEventListener("keydown", e => {
    if (e.key === "Home" || e.key === "End") { e.preventDefault(); user(e.key === "Home" ? o.min : o.max); return; }
    const d = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1, PageUp: 5, PageDown: -5 }[e.key];
    if (!d) return;
    e.preventDefault();
    user(o.log ? fromP(toP(v) + d * (e.shiftKey ? .005 : .02)) : v + d * o.step);
  });
  k.addEventListener("dblclick", () => user(o.def));
  draw();
  return {
    set(nv) { nv = snap(nv); if (!drag && nv !== v) { v = nv; draw(); } },
    range(a, b) { if (a === o.min && b === o.max) return; o.min = a; o.max = b; lg = Math.log(b / a); k.setAttribute("aria-valuemax", b); v = snap(v); draw(); },
  };
}

// Curseur de niveau (icône et réglette) : même usage qu'un bouton rotatif, double-clic : valeur par défaut
function Slide(host, o) {
  host.innerHTML = `<label class="vol"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M4 9.5v5h3.5L13 19V5L7.5 9.5z"/><path d="M16.2 9a4.2 4.2 0 0 1 0 6"/></svg>
    <input type="range" min="${o.min}" max="${o.max}" step="${o.step}" aria-label="${esc(o.aria)}"></label>`;
  const el = host.querySelector("input");
  let v = null, held = false;
  const show = nv => { v = nv; el.value = nv; el.title = o.fmt(nv).join(" "); el.setAttribute("aria-valuetext", el.title); };
  const user = nv => { show(nv); o.change(nv); };
  el.oninput = () => user(+el.value);
  el.ondblclick = () => user(o.def);
  el.addEventListener("pointerdown", () => { held = dragging = true; });
  for (const ev of ["pointerup", "pointercancel", "change"]) el.addEventListener(ev, () => { if (held) held = dragging = false; });
  show(o.def);
  return {set(nv) { if (!held && nv !== v) show(nv); }};
}

/* Fader : vertical (console, loi en dB : o.taper [[valeur, position 0 à 1]…]) ou horizontal (o.h : crossfader) */
function Fader(host, o) {
  const T = o.taper || [[o.min, 0], [o.max, 1]];
  const toP = v => { v = clamp(v, o.min, o.max); for (let i = 1; i < T.length; i++) if (v <= T[i][0]) { const [a, pa] = T[i - 1], [b, pb] = T[i]; return pa + (v - a) / (b - a) * (pb - pa); } return 1; };
  const fromP = p => { p = clamp(p, 0, 1); for (let i = 1; i < T.length; i++) if (p <= T[i][1]) { const [a, pa] = T[i - 1], [b, pb] = T[i]; return a + (p - pa) / (pb - pa) * (b - a); } return o.max; };
  const snap = v => clamp(Math.round(v / o.step) * o.step, o.min, o.max);
  host.innerHTML = `<div class="fw"><div class="fd ${o.h ? "h" : "v"}${o.small ? " sm" : ""}" tabindex="0" role="slider" aria-label="${esc(o.aria || o.label)}"
      aria-orientation="${o.h ? "horizontal" : "vertical"}" aria-valuemin="${o.min}" aria-valuemax="${o.max}">
      <div class="fscale">${(o.marks || []).map(m => `<span style="--m:${toP(m).toFixed(4)}">${o.markFmt ? o.markFmt(m) : m}</span>`).join("")}</div>
      <div class="ftrk"><i class="ffill"></i></div>${o.h ? '<i class="fmid"></i>' : ""}<div class="fcap"></div></div>
    ${o.h ? "" : '<div class="kval"><span></span><em></em></div>'}${o.label ? `<small class="klab">${esc(o.label)}</small>` : ""}</div>`;
  const f = host.querySelector(".fd"), fill = f.querySelector(".ffill"), num = host.querySelector(".kval span"), unit = host.querySelector(".kval em");
  const capH = () => o.h ? 48 : o.small ? 32 : 44;
  let v = o.def, drag = null;
  function draw() {
    const p = toP(v);
    f.style.setProperty("--p", p.toFixed(4));
    if (o.h) { const c = toP(o.fill0 ?? o.min); fill.style.left = Math.min(p, c) * 100 + "%"; fill.style.width = Math.abs(p - c) * 100 + "%"; }
    else if (o.fill0 !== undefined) { const c = toP(o.fill0); fill.style.bottom = Math.min(p, c) * 100 + "%"; fill.style.height = Math.abs(p - c) * 100 + "%"; }
    else fill.style.height = p * 100 + "%";
    const [n, u] = o.fmt(v);
    if (num) { num.textContent = n; unit.textContent = u; }
    f.setAttribute("aria-valuenow", v); f.setAttribute("aria-valuetext", n + " " + u);
  }
  function user(nv) { nv = snap(nv); if (nv !== v) { v = nv; draw(); o.change(v); } }
  const travel = () => { const r = f.getBoundingClientRect(); return (o.h ? r.width : r.height) - capH(); };
  const posOf = e => {
    const r = f.getBoundingClientRect(), c = capH();
    return o.h ? (e.clientX - r.left - c / 2) / (r.width - c) : 1 - (e.clientY - r.top - c / 2) / (r.height - c);
  };
  f.addEventListener("pointerdown", e => {
    f.setPointerCapture(e.pointerId); e.preventDefault(); f.focus(); dragging = true;
    const p = posOf(e), cur = toP(v), half = capH() / 2 / travel();
    drag = { off: Math.abs(p - cur) <= half ? p - cur : 0 };     // saisi par le capuchon : il ne saute pas
    if (Math.abs(p - cur) > half) user(fromP(p));
  });
  f.addEventListener("pointermove", e => { if (drag && f.hasPointerCapture(e.pointerId)) user(fromP(posOf(e) - drag.off)); });
  const end = () => { drag = null; dragging = false; };
  f.addEventListener("pointerup", end);
  f.addEventListener("pointercancel", end);
  f.addEventListener("wheel", e => { e.preventDefault(); user(fromP(toP(v) + (e.deltaY < 0 ? 1 : -1) * (e.shiftKey ? .005 : .02))); }, { passive: false });
  f.addEventListener("keydown", e => {
    if (e.key === "Home" || e.key === "End") { e.preventDefault(); user(e.key === "Home" ? o.min : o.max); return; }
    const d = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1, PageUp: 5, PageDown: -5 }[e.key];
    if (!d) return;
    e.preventDefault();
    user(fromP(toP(v) + d * (e.shiftKey ? .004 : .02)));
  });
  f.addEventListener("dblclick", () => user(o.def));
  draw();
  return { set(nv) { nv = snap(nv); if (!drag && nv !== v) { v = nv; draw(); } } };
}
