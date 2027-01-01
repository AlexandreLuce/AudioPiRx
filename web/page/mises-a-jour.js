/* ---------- mises à jour (comme AudioPiTx) */
let UPD = null, upT = 0, upWas = null, upHint = null;
const upDate = t => t ? new Date(typeof t === "number" ? t * 1000 : t).toLocaleString("fr-FR", { dateStyle: "medium", timeStyle: "short" }) : "—";
const upComp = m => m ? Object.entries(m.components || {}).filter(([k]) => ["page", "engine"].includes(k)).map(([k, v]) => `${m.names?.[k] || k} ${v}`).join(" · ") : "";
function upRender() {
  const u = UPD; if (!u) return;
  const inst = u.installed || {}, l = u.latest, j = u.job, run = j?.state === "running";
  const ups = (u.changes || []).filter(c => c.kind !== "down");
  const rows = [["Installé", esc(`AudioPiRx ${inst.release || "?"} · ${upComp(inst)}`)],
    ["Dernière version publiée", l ? `${esc(l.name)}${l.prerelease ? " (préversion)" : ""} · ${esc(upDate(l.published))}${l.url ? ` · <a href="${esc(l.url)}" target="_blank" rel="noopener">notes</a>` : ""}` : "—"],
    ...(u.previous ? [["Version précédente gardée", esc(`AudioPiRx ${u.previous.release || "?"} · ${upComp(u.previous)}`)]] : []),
    ["Dernière vérification", u.checked ? esc(upDate(u.checked)) + (u.error ? ` <span class="b bwarn">${esc(u.error)}</span>` : "")
      : (u.enabled ? "dans les 2 min qui suivent le démarrage" : "jamais (vérification désactivée)")],
    ["Jeton GitHub", u.token ? "donné (dépôt privé)" : "aucun : nécessaire tant que le dépôt est privé"],
    ...(l ? [["Vérification de l'archive", {
      signed: '<span class="b bok">signée</span> empreinte SHA-256 signée, vérifiée avant l\'installation',
      sha256: '<span class="b bok">SHA-256</span> empreinte publiée avec la version, vérifiée avant l\'installation',
      none: '<span class="b bwarn">aucune</span> version publiée sans empreinte : archive de GitHub installée sans vérification',
      refused: '<span class="b bwarn">refusée</span> version sans empreinte signée : une clé de signature est installée sur ce Pi',
    }[u.integrity] || "—"]] : [])];
  $("#upKv").innerHTML = kvHtml(rows);
  const b = $("#upB");
  b.className = "b " + (run ? "bwarn" : u.available ? "bok" : "bmut");
  b.textContent = run ? "installation…" : u.available ? "nouvelle version" : l ? "à jour" : "—";
  $("#pUpd").hidden = !u.available && !run;
  $("#pUpd span").textContent = run ? "Mise à jour en cours…" : "Mise à jour";
  const nw = $("#upNew");
  nw.hidden = !u.available;
  if (u.available) nw.innerHTML = `<b>${esc(l?.name || "Nouvelle version")}</b> : ${ups.length ? ups.map(c => `${esc(c.name)} ${esc(c.local || "absent")} → <b>${esc(c.remote)}</b>`).join(", ") : "nouveau numéro de version"}.`
    + (ups.some(c => c.id.startsWith("plugin:")) ? " Les plugins installés se mettent à jour ensuite dans l'onglet Plugins." : "")
    + (l?.body ? `<details><summary>Notes de version</summary><pre class="upnotes">${esc(l.body)}</pre></details>` : "");
  const jb = $("#upJob");
  jb.hidden = !j;
  if (j) {
    const what = j.action === "rollback" ? "Réinstallation de la version précédente" : "Installation de la mise à jour";
    jb.className = "upbox" + (j.state === "error" ? " err" : "");
    jb.innerHTML = (run ? `${what} : ${esc(j.step || "…")}` : j.state === "ok" ? `${what} : terminé${j.finished ? " (" + esc(upDate(j.finished)) + ")" : ""}.`
      : `${what} : <b>échec</b> — ${esc(j.error || "")}`)
      + (j.log ? `<details${j.state === "error" ? " open" : ""}><summary>Journal</summary><pre class="upnotes">${esc(j.log)}</pre></details>` : "");
  }
  $("#upInstall").hidden = !u.available || run || u.integrity === "refused";
  $("#upBack").hidden = !u.previous || run;
  $("#upCheck").disabled = run;
  $("#upAuto").checked = !!u.enabled;
}
async function upLoad() {
  clearTimeout(upT);
  try {
    UPD = await api("/api/update");
    const run = UPD.job?.state === "running";
    if (upWas === "running" && !run && UPD.job) {           // installation finie : la page a peut-être changé
      if (UPD.job.state === "ok") setTimeout(() => location.reload(), 2500);
      else alert("Mise à jour : échec. " + (UPD.job.error || ""));
    }
    upWas = UPD.job?.state || null;
    upRender();
    if (run) upT = setTimeout(upLoad, 2000);
  } catch (e) {
    if (upWas === "running") { $("#upJob").hidden = false; $("#upJob").textContent = "Installation : redémarrage de la page…"; upT = setTimeout(upLoad, 3000); }
  }
}
function upFromStatus(h) {                                  // indice du relevé de statut : rafraîchit la carte s'il change
  const k = JSON.stringify(h || null);
  if (k !== upHint) { upHint = k; upLoad(); }
}
$("#upCheck").onclick = async () => {
  const b = $("#upCheck"); b.disabled = true; b.textContent = "Vérification…";
  try { UPD = await api("/api/update", { action: "check" }); upRender(); } catch (e) { alert(e.message); }
  b.disabled = false; b.textContent = "Vérifier maintenant";
};
$("#upAuto").onchange = async ev => {
  try { UPD = await api("/api/update", { action: "settings", enabled: ev.target.checked }); upRender(); } catch (e) { alert(e.message); }
};
async function upStart(action, msg) {
  if (!confirm(msg)) return;
  try { UPD = await api("/api/update", { action }); upWas = "running"; upRender(); upT = setTimeout(upLoad, 1500); } catch (e) { alert(e.message); }
}
$("#upInstall").onclick = () => upStart("install", `Installer ${UPD?.latest?.name || "la nouvelle version"} ? Le son est coupé une à deux minutes pendant l'installation ; les réglages sont gardés.`);
$("#upBack").onclick = () => upStart("rollback", `Réinstaller la version précédente (${upComp(UPD?.previous)}) ? Le son est coupé une à deux minutes ; les réglages sont gardés.`);

