/* Wi-Fi (Pi avec Wi-Fi et NetworkManager) */
let WF = null, wfT = 0, wfScanList = [], wfBusy = false;
const sigTxt = v => typeof v === "number" ? `${v} %` : "";
const WST = { connected: "connecté", disconnected: "déconnecté", unavailable: "indisponible", connecting: "connexion…" };
function fillForm(f, v) { for (const [k, x] of Object.entries(v)) { const el = f.elements[k]; if (el) el.value = x ?? ""; } }
function markClean(f) { f.classList.remove("dirty"); f.querySelector("button[type=submit]").disabled = true; }
function wfRender(w) {
  WF = w;
  $("#wfCard").hidden = !w.available;
  if (!w.available) return;
  const wd = w.watchdog || {}, ap = w.ap || {}, rd = w.radio || { on: true, wanted: true }, b = $("#wfB");
  if (!wfBusy) wfSwitch(!!rd.wanted);
  if (!rd.wanted && !rd.rescue) { b.className = "b bwarn"; b.textContent = rd.off_left_s ? `coupé, revient dans ${dur(rd.off_left_s)}` : "coupé"; }
  else if (w.ap_active) { b.className = "b bwarn"; b.textContent = "point d'accès ouvert"; }
  else if (w.ssid) { b.className = "b bok"; b.textContent = w.ssid + (typeof w.signal === "number" ? ` · ${w.signal} %` : ""); }
  else if (w.ethernet) { b.className = "b bmut"; b.textContent = "Ethernet seul"; }
  else { b.className = "b bbad"; b.textContent = "hors réseau"; }
  const st = (w.state || "").split(" ")[0];
  $("#wfKv").innerHTML = kvHtml([
    ["Interface", `${esc(w.device)} · ${esc(WST[st] || w.state)}`],
    ["Réseau", w.ap_active ? `point d'accès « ${esc(ap.ssid)} »` : w.ssid ? `${esc(w.ssid)} <span class="sig">${sigTxt(w.signal)}${w.channel ? " · canal " + esc(w.channel) : ""}</span>` : "—"],
    ["Adresse", esc(w.ip || "—")],
    ["Ethernet", w.ethernet ? '<span class="b bok">branché</span>' : '<span class="b">non branché</span>'],
    ["Pays", esc(w.country ? (w.countries[w.country] || w.country) + " (" + w.country + ")" : "non réglé")],
  ]);
  const job = w.job, jb = $("#wfJob");
  jb.hidden = !job || Date.now() / 1000 - job.t > 120;
  if (job) { jb.className = "upbox " + (job.state === "error" ? "err" : job.state === "ok" ? "ok" : ""); jb.textContent = job.msg; }
  $("#wfKnown").innerHTML = w.known.length ? w.known.map(n => `<div class="wnet${n.active ? " on" : ""}">
      <div class="rinfo"><b>${esc(n.ssid)}</b><small>${n.active ? "connecté" : n.autoconnect ? "connexion automatique" : "manuel"}${n.hidden ? " · masqué" : ""}</small></div>
      <div class="acts">${n.active ? '<span class="b bok">Connecté</span>' : `<button class="btn sm" type="button" data-wfgo="${esc(n.uuid)}">Se connecter</button>`}
      <button class="btn sm danger" type="button" data-wfdel="${esc(n.uuid)}" data-ssid="${esc(n.ssid)}">Oublier</button></div></div>`).join("")
    : '<p class="hint">Aucun réseau Wi-Fi enregistré.</p>';
  const f = $("#wfAp");
  if (!f.classList.contains("dirty")) {
    $("#apDelay").innerHTML = (ap.delays || [120]).map(d => `<option value="${d}">${d / 60} min sans réseau</option>`).join("");
    fillForm(f, { enabled: ap.enabled ? "1" : "0", ssid: ap.ssid, password: ap.password, delay: String(ap.delay) });
  }
  const box = $("#wfApBox");
  if (w.ap_active) {
    box.className = "upbox ok";
    box.innerHTML = `Point d'accès <b>${esc(ap.ssid)}</b> ouvert${wd.ap_reason === "secours" ? " (secours : aucun réseau)" : ""} · ${wd.ap_clients ?? 0} appareil(s) connecté(s) · page : <code>http://${esc(ap.address)}</code>`
      + (wd.next_retry_s != null && !wd.ap_clients ? ` · réseaux connus retentés dans ${dur(wd.next_retry_s)}` : "");
  } else {
    box.className = "upbox";
    box.innerHTML = !ap.enabled ? "Secours désactivé : sans réseau, le Pi reste injoignable jusqu'au retour d'un réseau connu."
      : w.online ? `Réseau présent : le point d'accès <b>${esc(ap.ssid)}</b> s'ouvrira après ${dur(ap.delay)} sans réseau.`
      : `Aucun réseau depuis ${dur(wd.offline_s)} : ouverture du point d'accès après ${dur(ap.delay)}.`;
    if (!rd.wanted && !rd.rescue) box.innerHTML = rd.off_left_s ? `Wi-Fi coupé : il revient seul dans ${dur(rd.off_left_s)}.`
      : "Wi-Fi coupé : sans Ethernet pendant 3 min, il se rallume seul en secours.";
    if (rd.rescue) box.innerHTML = WF_RESCUE + (ap.enabled ? " Sans réseau connu, le point d'accès s'ouvre." : "");
    if (wd.msg) box.innerHTML += `<br><span style="color:#fca5a5">${esc(wd.msg)}</span>`;
  }
  if (rd.rescue && w.ap_active) box.innerHTML += "<br>" + WF_RESCUE;
  $("#apUp").hidden = w.ap_active || (!rd.wanted && !rd.rescue);
  $("#apDown").hidden = $("#apRetry").hidden = !w.ap_active;
  const sel = $("#wfCountry");
  if (!sel.options.length) sel.innerHTML = '<option value="">—</option>' + Object.entries(w.countries).sort((a, b) => a[1].localeCompare(b[1], "fr")).map(([c, n]) => `<option value="${c}">${esc(n)} (${c})</option>`).join("");
  if (document.activeElement !== sel) sel.value = w.country || "";
  $$(".hn").forEach(e => e.textContent = w.hostname || "audiopirx");
}
const WF_RESCUE = "Wi-Fi réglé sur Arrêt, rallumé en secours faute d'Ethernet : il se recoupera au retour de l'Ethernet.";
function wfSwitch(on) { const b = $("#wfEn"); b.setAttribute("aria-checked", on); b.querySelector("span").textContent = on ? "Marche" : "Arrêt"; }
$("#wfEn").onclick = async () => {
  const b = $("#wfEn"), on = b.getAttribute("aria-checked") !== "true", body = { action: "radio", on: on ? 1 : 0 };
  if (!on && !WF?.ethernet) {               // seule connexion : coupé pour un temps seulement
    const m = prompt("Le Wi-Fi est la seule connexion du Pi : cette page sera injoignable pendant la coupure.\nCouper le Wi-Fi pendant combien de minutes (1 à 60) ? Il revient seul ensuite.", "5");
    if (m === null) return;
    body.minutes = Math.round(+m);
    if (!(body.minutes >= 1 && body.minutes <= 60)) return toast("Wi-Fi", "Durée : 1 à 60 minutes", "err");
  } else if (!on && !confirm("Couper le Wi-Fi ? Le Pi reste joignable par l'Ethernet. Sans Ethernet pendant 3 min, le Wi-Fi se rallume seul en secours, puis se recoupe au retour de l'Ethernet.")) return;
  wfBusy = b.disabled = true; wfSwitch(on);
  await wfCmd(body, on ? "Wi-Fi rallumé" : "Wi-Fi coupé", on ? "Connexion aux réseaux connus en cours." : body.minutes ? `Il revient seul dans ${body.minutes} min.` : "");
  wfBusy = b.disabled = false;
};
async function wfPoll() {
  clearTimeout(wfT);
  if (CUR !== "systeme") return;
  try { wfRender(await api("/api/wifi")); } catch (_) {}
  wfT = setTimeout(wfPoll, document.hidden ? 15000 : 5000);
}
function sysTab(t) {                        // Statut : mesures du Pi ; Système : tout, avec le journal et le Wi-Fi
  const on = t === "systeme" || t === "statut";
  if (on && !sysOn) { sysN = 0; sysOn = true; sysPoll(); } else if (on && t === "systeme") { sysN = 0; sysPoll(); }
  if (!on) { sysOn = false; clearTimeout(sysT); }
  if (t === "systeme") { wfPoll(); bkWatch(); upLoad(); loadAccess(); } else clearTimeout(wfT);
}
async function wfCmd(body, okTitle, okDetail) {
  try { await api("/api/wifi", body); if (okTitle) toast(okTitle, okDetail || "", "ok"); } catch (e) { toast("Wi-Fi : refusé", e.message, "err"); }
  setTimeout(wfPoll, 1500);
}
$("#wfScanBtn").onclick = async () => {
  const b = $("#wfScanBtn"); b.disabled = true; b.textContent = "Recherche…";
  try {
    wfScanList = (await api("/api/wifi/scan")).networks;
    const known = new Set((WF?.known || []).map(n => n.ssid));
    $("#wfScan").innerHTML = wfScanList.length ? '<div class="ssec"><span>Réseaux à portée</span></div>' + wfScanList.map(n => `<button class="wnet" type="button" data-wfpick="${esc(n.ssid)}">
        <div class="rinfo"><b>${esc(n.ssid)}</b><small>${esc(n.security || "ouvert")} · canal ${esc(n.channel)}${known.has(n.ssid) ? " · déjà enregistré" : ""}</small></div>
        <span class="sig">${sigTxt(n.signal)}</span></button>`).join("") : '<p class="hint">Aucun réseau trouvé.</p>';
  } catch (e) { toast("Recherche impossible", e.message, "err"); }
  b.textContent = "Rechercher les réseaux"; b.disabled = false;
};
$("#wfScan").onclick = e => {
  const p = e.target.closest("[data-wfpick]"); if (!p) return;
  $("#wfSsid").value = p.dataset.wfpick; $("#wfHidden").checked = false; $("#wfPsk").value = ""; $("#wfPsk").focus();
};
$("#wfKnown").onclick = e => {
  const g = e.target.closest("[data-wfgo]"), d = e.target.closest("[data-wfdel]");
  if (g && confirm("Se connecter à ce réseau ? Le Pi quitte son réseau actuel ; s'il n'y arrive pas, il y revient. Sa nouvelle adresse peut être différente."))
    wfCmd({ action: "connect", uuid: g.dataset.wfgo }, "Connexion lancée", "Si le Pi change de réseau, la page sera à sa nouvelle adresse.");
  if (d && confirm(`Oublier le réseau « ${d.dataset.ssid} » ? Le Pi ne s'y connectera plus.` + (WF?.ssid === d.dataset.ssid ? " C'est le réseau en cours : le Pi le quitte aussitôt." : "")))
    wfCmd({ action: "forget", uuid: d.dataset.wfdel }, "Réseau oublié", d.dataset.ssid);
};
async function wfSave(connect) {
  const ssid = $("#wfSsid").value.trim(), psk = $("#wfPsk").value;
  if (!ssid) return $("#wfSsid").focus();
  if (psk && (psk.length < 8 || psk.length > 64)) return toast("Mot de passe Wi-Fi", "8 à 63 caractères", "err");
  if (connect && !confirm(`Se connecter à « ${ssid} » maintenant ? Le Pi quitte son réseau actuel ; s'il n'y arrive pas, il y revient. Sa nouvelle adresse sera différente.`)) return;
  try {
    await api("/api/wifi", { action: "save", ssid, psk, hidden: $("#wfHidden").checked, connect });
    toast(connect ? "Connexion lancée" : "Réseau enregistré", ssid, "ok");
    $("#wfPsk").value = "";
  } catch (e) { toast("Wi-Fi : refusé", e.message, "err"); }
  setTimeout(wfPoll, 1500);
}
$("#wfAdd").onsubmit = e => { e.preventDefault(); wfSave(false); };
$("#wfSaveGo").onclick = () => wfSave(true);
const apF = $("#wfAp");
apF.addEventListener("input", () => { apF.classList.add("dirty"); apF.querySelector("button[type=submit]").disabled = false; });
apF.addEventListener("reset", e => { e.preventDefault(); markClean(apF); if (WF) wfRender(WF); });
apF.onsubmit = async e => {
  e.preventDefault();
  try { await api("/api/wifi", { action: "ap", ...Object.fromEntries(new FormData(apF)) }); markClean(apF); toast("Point d'accès de secours", "Réglages enregistrés.", "ok"); }
  catch (err) { toast("Réglage refusé", err.message, "err"); }
  setTimeout(wfPoll, 1500);
};
$$(".pwshow").forEach(b => b.onclick = () => { const i = b.parentElement.querySelector("input"); i.type = i.type === "password" ? "text" : "password"; });
$("#apUp").onclick = () => confirm("Ouvrir le point d'accès maintenant ? Le Pi quitte son réseau Wi-Fi : la page restera joignable par Ethernet s'il est branché, sinon en se connectant au point d'accès.")
  && wfCmd({ action: "ap_up" }, "Ouverture du point d'accès", "Réseau « " + (WF?.ap?.ssid || "") + " », page http://10.42.0.1");
$("#apDown").onclick = () => wfCmd({ action: "ap_down" }, "Fermeture du point d'accès", "Le Pi rejoint ses réseaux connus.");
$("#apRetry").onclick = () => wfCmd({ action: "retry" }, "Réseaux connus retentés", "Le point d'accès se ferme le temps de l'essai (environ 1 min).");
$("#wfCountryBtn").onclick = () => { const c = $("#wfCountry").value; if (c) wfCmd({ action: "country", country: c }, "Pays Wi-Fi réglé", c); };

