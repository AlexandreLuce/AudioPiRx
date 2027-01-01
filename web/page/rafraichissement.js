/* ---------- rafraîchissement */
let lastOut = "";
async function poll() {
  try {
    const n = dspTx.seq, t0 = performance.now();
    ST = await api("/api/status");
    RTT = [...RTT.slice(-4), performance.now() - t0];
    if (!DSP || (!dspTx.run && n === dspTx.seq)) DSP = ST.dsp;       // relevé demandé avant un geste : son état est déjà ancien
    renderStatus();
    renderMix();
    if (!$("#tab-sortie").hidden) {
      const sig = JSON.stringify(DSP) + JSON.stringify((ST.engine?.zones || []).map(z => z.source)) + ST.channels + JSON.stringify(ST.extra || []);
      if (sig !== lastOut) { lastOut = sig; renderOut(); }
      else renderMatrix();
      if (DAC) dacExtras();                     /* état des cartes supplémentaires relevé par le moteur */
    }
  } catch (e) {
    $("#sub").textContent = "page web injoignable : " + e.message;
    RTT = []; $("#pHealth").hidden = true;       /* dernier état connu : peut-être faux */
    const pn = $("#pNet"); pn.hidden = false; pn.title = "La page ne joint plus le Pi";
    pn.querySelector(".dot").className = "dot bad"; setHtml(pn.querySelector("span"), "<b>Pi injoignable</b>");
  }
}
const CARDS = [["peq", "#peqCard"], ["eq10", "#geqCard"], ["filter", "#fltCard"], ["siren", "#sirCard"], ["synth", "#synCard"], ["bass33", "#tbCard"], ["beat88", "#t8Card"], ["sampler", "#smpCard"], ["delay", "#dlyCard"], ["echo", "#fxCard"], ["mixer", "#mxrCard"]];
async function pollEq() {
  try {
    const C = await api("/api/console");
    for (const [pid, id] of CARDS) {
      $(id).hidden = !C[pid];
      const st = PRE[pid] || (PRE[pid] = { arm: false, t: 0, d: null, on: false }), dd = C[pid]?.status?.data;
      st.on = !!C[pid]; st.d = dd && typeof dd.preset === "number" ? dd : null;
      presetRender(pid);
    }
    chipRender(C.siren?.status?.data); synRender(C.synth); tbRender(C.bass33); t8Render(C.beat88); smpRender(C.sampler); mpkRender(C.midi);
    const n = eqTx.seq, e = await api("/api/eq");
    if (!eqTx.run && n === eqTx.seq) { EQV = e; renderEq(); limRender(); }     // aucun geste pendant la lecture
  } catch (e) { /* page web en cours de redémarrage */ }
}
