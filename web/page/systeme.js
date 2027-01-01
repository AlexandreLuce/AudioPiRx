/* ---------- Système (comme AudioPiTx) : moteur, Raspberry Pi, services, Wi-Fi, sauvegarde, DAC, journal */
function toast(title, detail, kind) {
  const t = document.createElement("div");
  t.className = "toast " + (kind || "");
  t.innerHTML = `<b>${esc(title)}</b>${detail ? `<span>${esc(detail)}</span>` : ""}`;
  $("#toasts").appendChild(t);
  setTimeout(() => t.remove(), kind === "err" ? 7000 : 4000);
}
const dur = s => { if (s == null) return "—"; s = Math.max(0, Math.round(s)); const d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
  return d ? `${d} j ${h} h` : h ? `${h} h ${m} min` : m ? `${m} min${s % 60 && m < 5 ? " " + s % 60 + " s" : ""}` : `${s} s`; };
const kvHtml = rows => rows.map(([k, v]) => `<tr><td>${k}</td><td>${v}</td></tr>`).join("");
const SVC_TXT = { active: "en marche", inactive: "arrêté", failed: "en échec", activating: "démarrage…", deactivating: "arrêt…" };
const badge = st => `<span class="b ${st === "active" ? "bok" : st === "failed" ? "bbad" : st === "activating" ? "bwarn" : ""}">${esc(SVC_TXT[st] || st || "absent")}</span>`;
let SYS = null, sysT = 0, sysOn = false, sysN = 0;
async function sysPoll() {
  clearTimeout(sysT);
  if (!sysOn) return;
  try { SYS = await api("/api/system" + (CUR === "systeme" && sysN++ % 2 === 0 ? "?log=1" : "")); renderSys(); renderPi(); } catch (_) {}
  sysT = setTimeout(sysPoll, document.hidden ? 15000 : 3000);
}
function renderSys() {
  const S = SYS, e = S.engine || {}, h = S.host || {}, L = S.level;
  if (h.model) PIMODEL = h.model;
  $("#sSvc").innerHTML = kvHtml([
    ["État", badge(e.ActiveState) + (e.SubState ? ` <span class="muted">${esc(e.SubState)}</span>` : "")],
    ["Programme", L ? `audiopirx-engine ${esc(L.version)}` : "—"],
    ["PID", esc(+e.MainPID ? e.MainPID : "—")],
    ["Processeur", e.cpu == null ? "—" : `${nf(e.cpu, 1)} % d'un cœur` + (h.cpus ? ` <span class="muted">(${nf(e.cpu / h.cpus, 1)} % du Pi)</span>` : "")],
    ["Démarré le", esc(e.ActiveEnterTimestamp || "—")],
    ["Redémarrages auto.", esc(e.NRestarts ?? "—")],
  ]);
  const th = h.throttled, thTxt = th == null ? "—" : (th & 1) ? '<span class="b bbad">sous-tension en cours</span>'
    : (th & 0x50000) ? '<span class="b bwarn">sous-tension constatée depuis le démarrage</span>' : '<span class="b bok">correcte</span>';
  $("#sHost").innerHTML = kvHtml([
    ["Modèle", esc(h.model)], ["Système", esc(h.os)], ["Noyau", esc(h.kernel)],
    ["Nom · adresse", `${esc(h.hostname)} · ${esc(h.ip || "—")}`],
    ["Allumé depuis", dur(h.uptime_s)],
    ["Température", h.temp_c == null ? "—" : `${nf(h.temp_c, 1)} °C` + (h.temp_c >= 80 ? ' <span class="b bwarn">chaud</span>' : "")],
    ["Charge (1, 5, 15 min)", esc((h.load || []).join(" · ")) + (h.cpus ? ` <span class="muted">sur ${h.cpus} cœurs</span>` : "")],
    ["Mémoire disponible", `${h.mem_avail_mb} / ${h.mem_total_mb} Mo`],
    ["Carte SD libre", `${nf(h.disk_free_gb, 1)} / ${nf(h.disk_total_gb, 1)} Go`],
    ["Alimentation", thTxt],
  ]);
  const sv = S.services || [], bad = sv.filter(v => v.ActiveState === "failed").length, run = sv.filter(v => v.ActiveState === "active").length;
  const sb = $("#sSvcB"); sb.className = "b " + (bad ? "bbad" : "bok"); sb.textContent = bad ? `${bad} en échec` : `${run} en marche`;
  $("#sSvcs").innerHTML = "<tr><th>Service</th><th>État</th><th>Au démarrage</th><th>Redémarrages</th></tr>" + (S.services || []).map(v =>
    `<tr><td>${esc(v.unit)}</td><td>${badge(v.ActiveState)}</td><td>${v.UnitFileState === "enabled" ? "oui" : v.UnitFileState ? "non" : "—"}</td><td>${esc(v.NRestarts || "0")}</td></tr>`).join("");
  $("#sDac").textContent = (S.dac || []).length ? S.dac.map(x => `[${x.card}]\n${x.hw_params}`).join("\n\n") : "Aucune sortie ouverte (moteur audio arrêté ?).";
  const dac = L?.dac || {}, zs = (L?.zones || []).filter(z => z.on);
  $("#sEng").innerHTML = L ? kvHtml([
    ["Fréquence", `${nf(L.rate / 1000, 1)} kHz · ${L.channels} voies`],
    ["DAC", `${esc(dac.dev)} · ${esc(dac.fmt)}`],
    ["Tampon", `${dac.buffer} trames · période ${dac.period} (${nf(dac.period / L.rate * 1000, 2)} ms) · retard ${nf(L.latency_ms, 1)} ms`],
    ["Zones", zs.map(z => `${z.zone} : ${esc([z.source, z.mix, z.mix2].filter(Boolean).map(x => SRC_LABEL[x] || x).join(" + ") || "silence")}`).join(" · ") || "—"],
    ["Incidents", `DAC ${dac.xrun} · écrêtages ${L.clips}`],
    ["Son intact", L.bitperfect ? '<span class="b bok">au bit près</span>' : '<span class="muted">traité (niveaux, correcteurs, égaliseurs ou matrice)</span>'],
  ]) : kvHtml([["État", "moteur audio arrêté"]]);
  if ("log" in S) {
    const lg = $("#sLog"), atEnd = lg.scrollHeight - lg.scrollTop - lg.clientHeight < 30;
    if (lg.textContent !== (S.log || "—")) { lg.textContent = S.log || "—"; if (atEnd) lg.scrollTop = lg.scrollHeight; }
  }
}
function renderPi() {                       // onglet Statut : mesures du Raspberry Pi
  const S = SYS; if (!S) return;
  const h = S.host || {}, en = S.engine || {}, cpu = en.cpu;
  const bar = (id, p, c) => { const i = $(id); i.style.width = Math.max(0, Math.min(100, p)) + "%"; i.style.background = c; };
  $("#mCpu").innerHTML = cpu == null ? "—" : `${nf(cpu, 1)}<small>%</small>`;
  $("#mCpuD").textContent = cpu == null ? (en.ActiveState === "active" ? "mesure en cours…" : "moteur audio arrêté") : `d'un cœur · charge du Pi ${esc((h.load || [])[0] ?? "—")} sur ${h.cpus || "?"} cœurs`;
  bar("#mCpuB", cpu || 0, cpu > 70 ? "var(--warn)" : "var(--acc)");
  const t = h.temp_c;
  $("#mTemp").innerHTML = t == null ? "—" : `${nf(t, 1)}<small>°C</small>`;
  $("#mTempD").textContent = t == null ? "capteur absent" : t >= 80 ? "chaud : le Pi ralentit vers 85 °C" : t >= 70 ? "tiède" : "normale";
  bar("#mTempB", t == null ? 0 : (t - 30) / 55 * 100, t >= 80 ? "var(--bad)" : t >= 70 ? "var(--warn)" : "var(--ok)");
  $("#mUp").textContent = dur(h.uptime_s);
  $("#mUpD").textContent = h.mem_avail_mb != null ? `mémoire libre ${h.mem_avail_mb} / ${h.mem_total_mb} Mo` : "—";
  $("#stPi").textContent = [h.model, h.ip].filter(Boolean).join(" · ");
}
const SVC_DONE = { start: "Moteur audio démarré", stop: "Moteur audio arrêté", restart: "Moteur audio redémarré" };
$$("[data-svc]").forEach(b => b.onclick = async () => {
  if (b.dataset.svc === "stop" && !confirm("Arrêter le moteur audio ? Le son de toutes les zones est coupé jusqu'à son redémarrage.")) return;
  try { await api("/api/service", { action: b.dataset.svc }); toast(SVC_DONE[b.dataset.svc], "", "ok"); } catch (e) { toast("Commande refusée", e.message, "err"); }
  setTimeout(sysPoll, 800);
});
/* arrêt et redémarrage du Pi : bouton de l'en-tête ou de la carte Raspberry Pi, confirmés dans une boîte de dialogue */
const dlg = $("#dlg");
function askPower(only) {
  $("#dlgT").textContent = only === "reboot" ? "Redémarrer le Raspberry Pi ?" : only === "poweroff" ? "Éteindre le Raspberry Pi ?" : "Éteindre ou redémarrer le Raspberry Pi ?";
  $("#dlgReboot").hidden = only === "poweroff";
  $("#dlgOff").hidden = only === "reboot";
  $("#dlgP2").hidden = only === "reboot";
  dlg.showModal();
  $("#dlgNo").focus();
}
$("#pwrBtn").onclick = () => askPower();
$$("[data-power]").forEach(b => b.onclick = () => askPower(b.dataset.power));
$("#dlgNo").onclick = () => dlg.close();
$("#dlgReboot").onclick = () => power("reboot");
$("#dlgOff").onclick = () => power("poweroff");
async function power(action) {
  dlg.close();
  const reboot = action === "reboot";
  try { await api("/api/power", { action }); } catch (e) { toast("Commande refusée", e.message, "err"); return; }
  const halt = $("#halt");
  halt.hidden = false; halt.className = "wait";
  $("#haltT").textContent = reboot ? "Redémarrage du Raspberry Pi…" : "Arrêt du Raspberry Pi…";
  $("#haltP").textContent = reboot ? "La page se rechargera d'elle-même dès que le Pi aura redémarré (environ une minute)." : "Fermeture du système en cours : ne coupez pas encore l'alimentation.";
  let down = false;
  const t0 = Date.now();
  const check = async () => {
    let up = false;
    try { up = (await fetch("/api/eq", { cache: "no-store", signal: AbortSignal.timeout(2500) })).ok; } catch (_) {}
    if (!up) down = true;
    if (reboot && down && up) return location.reload();
    if (!reboot && down && Date.now() - t0 > 15000) {
      halt.className = "off"; $("#haltT").textContent = "Raspberry Pi éteint";
      $("#haltP").textContent = "Vous pouvez couper l'alimentation. Pour le rallumer : la remettre.";
      return;
    }
    setTimeout(check, 2000);
  };
  setTimeout(check, 3000);
}

