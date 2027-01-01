/* ---------- synthé (plugin) : carte présente tant qu'il est en marche. Façade : la même que la page du plugin
 * (AP-Plugins, plugins/synth/panneau.js) ; réglages et touches passent par /api/synth ; état relu deux fois par seconde, carte visible */
const SYN = { on: false, t: 0 };
const synMoog = Moog($("#synBox"), { pre: $("#synPre"), fail: e => toast("Synthé", e.message, "err"),
  send: c => api("/api/synth", c).then(() => { if (!c.keys && !c.set && !("bend" in c)) synPoll(120); return null; }) });
function synRender(p) {
  const was = SYN.on;
  SYN.on = !!p;
  $("#synWeb").hidden = !p?.web_port;
  if (p?.web_port) $("#synWeb").href = `${location.protocol}//${location.hostname}:${p.web_port}/`;
  if (was !== SYN.on) synPoll(0);
}
function synPoll(ms) {
  clearTimeout(SYN.t);
  SYN.t = setTimeout(async () => {
    if (!SYN.on) return;                    // relancé par synRender
    if (!document.hidden && !$("#tab-mix").hidden && !$("#synCard").classList.contains("folded")) try { synMoog.update(await api("/api/synth")); } catch (_) { /* plugin en cours de redémarrage */ }
    synPoll(500);
  }, ms);
}
{
  const b = $("#synRst");
  let t = 0;
  const arm = on => { clearTimeout(t); b.classList.toggle("arm", on); if (on) t = setTimeout(() => arm(false), 3000); };
  b.onclick = () => { if (!b.classList.contains("arm")) return arm(true); arm(false); synMoog.push({ reset: 1 }); };
}

