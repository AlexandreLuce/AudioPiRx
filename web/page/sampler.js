/* ---------- sampler (plugin) : carte présente tant qu'il est en marche. Façade : la même que la page du plugin
 * (AP-Plugins, plugins/sampler/panneau.js) ; commandes par /api/sampler ; état relu deux fois par seconde, carte visible */
const SMP = { on: false, t: 0 };
const smpBox = Mpc($("#smpBox"), { fail: e => toast("Sampler", e.message, "err"),
  send: c => api("/api/sampler", c).then(() => { if (!c.set && !c.pad && !c.hit && !c.cell && !("sel" in c)) smpPoll(120); return null; }) });
function smpRender(p) {
  const was = SMP.on;
  SMP.on = !!p;
  $("#smpWeb").hidden = !p?.web_port;
  if (p?.web_port) $("#smpWeb").href = `${location.protocol}//${location.hostname}:${p.web_port}/`;
  if (was !== SMP.on) smpPoll(0);
}
function smpPoll(ms) {
  clearTimeout(SMP.t);
  SMP.t = setTimeout(async () => {
    if (!SMP.on) return;                    // relancé par smpRender
    if (!document.hidden && !$("#tab-mix").hidden && !$("#smpCard").classList.contains("folded")) try { smpBox.update(await api("/api/sampler")); } catch (_) { /* plugin en cours de redémarrage */ }
    smpPoll(500);
  }, ms);
}

