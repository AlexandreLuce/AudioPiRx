/* ---------- boîte à rythmes Beat88 (plugin) : carte présente tant qu'elle est en marche. Façade : la même que la page du plugin
 * (AP-Plugins, plugins/beat88/panneau.js) ; commandes par /api/beat88 ; état relu deux fois par seconde, carte visible */
const T8 = { on: false, t: 0 };
const t8Box = Beat88($("#t8Box"), { fail: e => toast("Boîte à rythmes Beat88", e.message, "err"),
  send: c => api("/api/beat88", c).then(() => { if (!c.set && !c.row && !c.hit) t8Poll(120); return null; }) });
function t8Render(p) {
  const was = T8.on;
  T8.on = !!p;
  $("#t8Web").hidden = !p?.web_port;
  if (p?.web_port) $("#t8Web").href = `${location.protocol}//${location.hostname}:${p.web_port}/`;
  if (was !== T8.on) t8Poll(0);
}
function t8Poll(ms) {
  clearTimeout(T8.t);
  T8.t = setTimeout(async () => {
    if (!T8.on) return;                     // relancé par t8Render
    if (!document.hidden && !$("#tab-mix").hidden && !$("#t8Card").classList.contains("folded")) try { t8Box.update(await api("/api/beat88")); } catch (_) { /* plugin en cours de redémarrage */ }
    t8Poll(500);
  }, ms);
}

