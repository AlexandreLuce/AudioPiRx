/* Sauvegarde de la configuration */
$("#bkExport").onclick = () => {
  const a = document.createElement("a");
  a.href = "/api/backup/export" + ($("#bkSecrets").checked ? "?secrets=1" : "");
  document.body.appendChild(a); a.click(); a.remove();
};
let bkData = null, bkT = 0;
$("#bkFile").onchange = async () => {
  const f = $("#bkFile").files[0]; $("#bkFile").value = "";
  if (!f) return;
  const box = $("#bkSum"); $("#bkRep").hidden = true;
  try {
    bkData = JSON.parse(await f.text());
    if (bkData.audiopirx !== "configuration") throw new Error("ce fichier n'est pas une sauvegarde AudioPiRx");
  } catch (e) { bkData = null; box.hidden = false; box.className = "upbox err"; box.textContent = "Fichier illisible : " + e.message; return; }
  const d = bkData, parts = [];
  if (d.sources) parts.push("Sources en marche : " + (Object.entries(d.sources).filter(([, on]) => on).map(([id]) => SRC_LABEL[id] || id).join(", ") || "aucune"));
  if (d.dsp) parts.push(`Zones et mixage (${d.dsp.zones} zone${d.dsp.zones > 1 ? "s" : ""}), matrice de sortie` + (d.from?.channels ? ` (${esc(d.from.channels)} voies)` : ""));
  if (d.eq) parts.push("Égaliseurs, filtre et effets");
  if (d.wifi) parts.push(`Wi-Fi : point d'accès de secours, ${(d.wifi.networks || []).length} réseau(x) connu(s)`);
  if ((d.plugins || []).length) parts.push("Plugins : " + d.plugins.map(p => esc(p.name || p.id) + (p.enabled ? " (en marche)" : "")).join(", "));
  box.hidden = false; box.className = "upbox";
  box.innerHTML = `Sauvegarde de <b>${esc(d.from?.hostname || "?")}</b> (${esc(d.from?.model || "?")}), ${esc((d.exported || "").replace("T", " ").slice(0, 16))}, page ${esc(d.version || "?")} · ${d.secrets ? "avec" : "<b>sans</b>"} les mots de passe
    <ul>${parts.map(p => `<li>${p}</li>`).join("")}</ul>
    <div class="uprow"><button class="btn" type="button" id="bkNo">Annuler</button><button class="btn pri" type="button" id="bkGo">Restaurer sur ce Pi</button></div>`;
  $("#bkNo").onclick = () => { bkData = null; box.hidden = true; };
  $("#bkGo").onclick = bkRestore;
};
async function bkRestore() {
  if (!bkData || !confirm("Remplacer la configuration de ce Pi par celle du fichier ? Les sources changées redémarrent (coupure de quelques secondes).")) return;
  $("#bkGo").disabled = true;
  try {
    const r = await api("/api/backup/import", bkData);
    const ul = $("#bkRep");
    ul.innerHTML = r.report.map(([lvl, msg]) => `<li class="${esc(lvl)}">${esc(msg)}</li>`).join("");
    ul.hidden = false; $("#bkSum").hidden = true; bkData = null;
    toast("Configuration restaurée", "Détail ci-dessous.", "ok");
    DSP = null; dspTx.pend = {}; mixSig = "";
    bkWatch();
  } catch (e) { toast("Restauration refusée", e.message, "err"); $("#bkGo").disabled = false; }
  setTimeout(poll, 800); setTimeout(pollEq, 1000); setTimeout(wfPoll, 2000);
}
$("#bkFactory").onclick = async () => {
  if (!confirm("Revenir aux réglages d'usine ? Sources, zones, matrice, égaliseurs et effets sont remis à zéro et les plugins retirés (carte son, Wi-Fi et accès à la page gardés). Les sources changées redémarrent. Pour pouvoir y revenir, exporter d'abord la configuration.")) return;
  let current;
  try { ACC = await api("/api/session"); } catch (_) {}
  if (ACC?.mode === "password") {
    current = prompt("Mot de passe de la page, pour revenir aux réglages d'usine :");
    if (current == null) return;
  }
  $("#bkFactory").disabled = true;
  try {
    const r = await api("/api/backup/factory", { confirm: "usine", current });
    const ul = $("#bkRep");
    ul.innerHTML = r.report.map(([lvl, msg]) => `<li class="${esc(lvl)}">${esc(msg)}</li>`).join("");
    ul.hidden = false;
    toast("Réglages d'usine", "Détail ci-dessous.", "ok");
    DSP = null; dspTx.pend = {}; mixSig = "";
  } catch (e) { toast("Réglages d'usine refusés", e.message, "err"); }
  $("#bkFactory").disabled = false;
  setTimeout(poll, 800); setTimeout(pollEq, 1000); setTimeout(loadPlugins, 1200);
};
async function bkWatch() {
  clearTimeout(bkT);
  try {
    const j = await api("/api/backup");
    if (j.state === "running") { bkT = setTimeout(bkWatch, 3000); return; }
    if (j.state === "ok" && j.log && j.log.length && !$("#bkRep").hidden)
      $("#bkRep").insertAdjacentHTML("beforeend", j.log.map(m => `<li class="info">${esc(m)}</li>`).join(""));
  } catch (_) {}
}

