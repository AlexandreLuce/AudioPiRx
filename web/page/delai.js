/* ---------- délai analogique : son direct et répétitions selon le mélange (cos / sin), au-dessus de -60 dB */
let DW = 640, DH = 150, dlySpan = 0;
new ResizeObserver(() => {
  const w = Math.round($("#dlySvg").clientWidth);
  if (!w || w === DW) return;
  DW = w; DH = clamp(Math.round(w * .2), 130, 180);
  $("#dlySvg").setAttribute("viewBox", `0 0 ${DW} ${DH}`);
  dlySpan = 0; SEEN.dly = "";
  if (EQV?.dly_time) drawDly();
}).observe($("#dlySvg"));
FXK("dly_mix", { label: "Mélange", aria: "Mélange du délai : 0 % son direct seul, 50 % à parts égales, 100 % répétitions seules", min: 0, max: 100, step: 1, def: 30, fmt: fmtPct });
FXK("dly_time", { label: "Temps", aria: "Temps du délai", small: true, min: 10, max: 2000, log: true, def: 350, snap: v => { const s = v < 100 ? 1 : v < 1000 ? 5 : 10; return Math.round(v / s) * s; }, fmt: fmtMs });
FXK("dly_fb", { label: "Répétitions", aria: "Répétitions du délai : au-delà de 100 %, auto-oscillation tenue par la saturation", small: true, min: 0, max: 110, step: 1, def: 35, fmt: fmtPct });
FXK("dly_tone", { label: "Tonalité", aria: "Tonalité du délai (passe-bas)", small: true, min: 500, max: 20000, log: true, def: 4500, snap: snapHz, fmt: fmtHz });
FXK("dly_low", { label: "Coupe-bas", aria: "Coupe-bas du délai (passe-haut)", small: true, min: 20, max: 1000, log: true, def: 80, snap: snapHz, fmt: fmtHz });
FXK("dly_drive", { label: "Saturation", aria: "Saturation du délai", small: true, min: 0, max: 100, step: 1, def: 20, fmt: fmtPct });
FXK("dly_mod", { label: "Modulation", aria: "Modulation du temps du délai (pleurage de la bande, chorus du BBD)", small: true, min: 0, max: 100, step: 1, def: 20, fmt: fmtPct });
$("#dlyByp").onclick = () => setEq({ dly_bypass: EQV.dly_bypass ? 0 : 1 });
$$("[data-dmode]").forEach(b => b.onclick = () => setEq({ dly_mode: +b.dataset.dmode }));
function drawDly() {
  const E = EQV;
  if (!fresh("dly", keysOf("dly_"))) return;
  const T = E.dly_time / 1000, fb = E.dly_fb / 100, a = E.dly_mix * Math.PI / 200, dry = Math.cos(a), wet = Math.sin(a), held = fb >= 1;
  const lead = wet > 1e-6 ? 20 * Math.log10(wet) : -Infinity;
  const n = lead < XDB ? 0 : held ? Infinity : fb <= 0 ? 1 : Math.min(200, 1 + Math.floor((lead - XDB) / (-20 * Math.log10(fb))));
  const need = Math.max(held ? Math.min(8 * T, 8) : n * T, .3), span = [.5, 1, 2, 3, 5, 8, 12, 20].find(v => v >= need * 1.05) || 20;
  const tx = t => XL + t / span * (DW - XL - XR), dy = db => XT + Math.max(XDB, Math.min(0, db)) / XDB * (DH - XT - XB);
  if (span !== dlySpan) {
    dlySpan = span;
    let g = "";
    const step = span <= 1 ? .1 : span <= 3 ? .5 : span <= 8 ? 1 : 2;
    for (let t = 0; t <= span + 1e-9; t += step) {
      const x = tx(t).toFixed(1);
      g += `<line class="gl" x1="${x}" x2="${x}" y1="${XT}" y2="${DH - XB}"/><text x="${x}" y="${DH - 6}" text-anchor="${t ? t >= span - 1e-9 ? "end" : "middle" : "start"}">${t.toLocaleString("fr-FR", { maximumFractionDigits: 1 }) + (t ? "" : " s")}</text>`;
    }
    for (const d of [0, -20, -40, -60]) { const y = dy(d).toFixed(1); g += `<line class="gl${d ? "" : " z"}" x1="${XL}" x2="${DW - XR}" y1="${y}" y2="${y}"/><text x="${XL - 6}" y="${y}" text-anchor="end" dominant-baseline="central">${d}</text>`; }
    $("#dlyGrid").innerHTML = g;
  }
  const y0 = dy(XDB).toFixed(1);
  let taps = dry > 1e-6 ? `<line class="d" x1="${tx(0).toFixed(1)}" x2="${tx(0).toFixed(1)}" y1="${y0}" y2="${dy(20 * Math.log10(dry)).toFixed(1)}"><title>Son direct</title></line>` : "";
  for (let k = 1; k <= n && k * T <= span; k++) {
    const db = lead + (held ? 0 : (k - 1) * 20 * Math.log10(Math.max(fb, 1e-9))), x = tx(k * T).toFixed(1);
    taps += `<line${held ? ' class="h"' : ""} x1="${x}" x2="${x}" y1="${y0}" y2="${dy(db).toFixed(1)}"/>`;
  }
  $("#dlyTaps").innerHTML = taps;
  // en direct : le tempo (pour le caler sur la musique) et les alertes ; le reste se lit sur le graphique
  const bw = 819.2 / T, bpm = Math.round(60000 / E.dly_time), parts = bpm >= 30 && bpm <= 300 ? [`${bpm} BPM`] : [];   // BBD : 4096 étages
  if (E.dly_mode && bw < E.dly_tone) parts.push(`aigus limités à ${fmtHz(snapHz(bw)).join(" ")} par le temps`);
  const osc = held && E.dly_mix > 0;
  if (osc) parts.push("auto-oscillation : les répétitions ne s'éteignent plus");
  $("#dlyInfo").textContent = parts.join(" · ");
  $("#dlyInfo").classList.toggle("warn", osc);
}

