/* interrupteur de direct : appui bref = enclenché jusqu'au prochain appui ; appui long (0,3 s ou plus) = le temps de l'appui */
function momentary(btn, key) {
  let t0 = 0, was = 0;
  btn.addEventListener("pointerdown", e => {
    if (e.button || !EQV) return;
    btn.setPointerCapture(e.pointerId); e.preventDefault(); btn.focus();
    t0 = performance.now(); was = EQV[key] ? 1 : 0;
    if (!was) setEq({ [key]: 1 });
  });
  const up = () => { if (!t0) return; const long = performance.now() - t0 >= 300; t0 = 0; if (was || long) setEq({ [key]: 0 }); };
  btn.addEventListener("pointerup", up); btn.addEventListener("pointercancel", up);
  btn.addEventListener("contextmenu", e => e.preventDefault());                    // appui long sur un écran tactile
  btn.addEventListener("keydown", e => { if (e.key === " " || e.key === "Enter") { e.preventDefault(); if (!e.repeat) setEq({ [key]: EQV[key] ? 0 : 1 }); } });
}
for (const u of FU) {
  const box = $(`.fu[data-fu="${u.n}"]`), p = u.p, flip = k => setEq({ [p + k]: EQV[p + k] ? 0 : 1 });
  FXK(p + "freq", { label: "Fréquence", aria: `Fréquence du filtre ${u.n}`, min: 20, max: 20000, log: true, def: u.n === 1 ? 1000 : 150, snap: snapHz, fmt: fmtHz });
  FXK(p + "res", { label: "Résonance", aria: `Résonance du filtre ${u.n}`, small: true, min: 0, max: 100, step: 1, def: 25, fmt: fmtPct });
  FXK(p + "gain", { label: "Gain", aria: `Gain du filtre ${u.n}`, small: true, min: -24, max: 12, step: .5, def: 0, bip: true, fmt: fmtDb });
  box.querySelector("[data-fbyp]").onclick = () => flip("bypass");
  box.querySelectorAll("[data-ftype]").forEach(b => b.onclick = () => setEq({ [p + "type"]: +b.dataset.ftype }));
  box.querySelectorAll("[data-fslope]").forEach(b => b.onclick = () => setEq({ [p + "slope"]: +b.dataset.fslope }));
  momentary(box.querySelector("[data-fkill]"), p + "kill");
}
{                                          // glisser un point ; appui hors des points : le plus proche vient sous le doigt
  const svg = $("#fltSvg");
  let cur = null;
  const at = e => { const r = svg.getBoundingClientRect(); return [(e.clientX - r.left) / r.width * FW, (e.clientY - r.top) / r.height * FH]; };
  const move = e => {
    const [x, y] = at(e), f = snapHz(clamp(FL * Math.pow(FR / FL, (x - FPL) / (FW - FPL - FPR)), FL, FR)), r = Math.round(clamp((FH - FPB - y) / (FH - FPT - FPB) * 100, 0, 100));
    if (f !== EQV[cur.p + "freq"] || r !== EQV[cur.p + "res"]) setEq({ [cur.p + "freq"]: f, [cur.p + "res"]: r });
  };
  svg.addEventListener("pointerdown", e => {
    if (e.button || !EQV) return;
    const [x, y] = at(e), d = u => Math.hypot(fx2(EQV[u.p + "freq"]) - x, fry(EQV[u.p + "res"]) - y) + (EQV[u.p + "bypass"] ? 40 : 0);   // à égalité, le filtre en service
    cur = d(FU[0]) <= d(FU[1]) ? FU[0] : FU[1];
    svg.setPointerCapture(e.pointerId); dragging = true; e.preventDefault(); move(e);
  });
  svg.addEventListener("pointermove", e => { if (cur && svg.hasPointerCapture(e.pointerId)) move(e); });
  const end = () => { cur = null; dragging = false; };
  svg.addEventListener("pointerup", end); svg.addEventListener("pointercancel", end);
}
