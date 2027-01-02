/* ---------- accès : mot de passe choisi à la première ouverture, puis demandé sur chaque nouvel appareil */
let GATE = null, STARTED = false;
function gate(mode) {
  if (GATE === mode && !$("#gate").hidden) return;
  GATE = mode;
  const first = mode === "unset";
  $("#gateT").textContent = first ? "Bienvenue sur AudioPiRx" : "Mot de passe";
  $("#gateP").textContent = first ? "Choisissez un mot de passe pour cette page (8 caractères au moins) : sans lui, tout appareil du réseau local peut régler le son, installer des plugins et éteindre le Pi."
                                  : "Cette page est protégée. Entrez son mot de passe : cet appareil restera connecté 30 jours.";
  $("#gatePw").autocomplete = first ? "new-password" : "current-password";
  $("#gatePw").value = $("#gatePw2").value = ""; $("#gateE").textContent = "";
  $("#gatePw2").hidden = !first; $("#gatePw2").required = first;
  $("#gateOpen").hidden = !first; $("#gateHelp").hidden = first;
  $("#gateGo").textContent = first ? "Protéger la page" : "Entrer";
  $("#gate").hidden = false;
  setTimeout(() => $("#gatePw").focus(), 50);
}
function gateDone() { $("#gate").hidden = true; GATE = null; startApp(); }
$("#gateF").addEventListener("submit", async ev => {
  ev.preventDefault();
  const pw = $("#gatePw").value, E = $("#gateE"), b = $("#gateGo");
  if (GATE === "unset" && pw !== $("#gatePw2").value) { E.textContent = "Les deux mots de passe sont différents."; return; }
  b.disabled = true; E.textContent = "";
  try {
    await api(GATE === "unset" ? "/api/password" : "/api/login", GATE === "unset" ? { action: "set", password: pw } : { password: pw });
    gateDone();
  } catch (e) {
    E.textContent = e.message + ".";
    if (e.wait) { b.disabled = true; setTimeout(() => { b.disabled = false; }, e.wait * 1000); return; }
  }
  b.disabled = false;
});
$("#gateOpen").addEventListener("click", async () => {
  if (!confirm("Laisser la page ouverte ? Tout appareil du réseau local pourra régler le son, installer des plugins et éteindre le Pi. Un mot de passe peut être choisi plus tard dans l'onglet Système.")) return;
  try { await api("/api/password", { action: "open" }); gateDone(); } catch (e) { $("#gateE").textContent = e.message + "."; }
});
let ACC = null;
async function loadAccess() {
  try { ACC = await api("/api/session"); } catch (_) { return; }
  const pw = ACC.mode === "password";
  $("#acB").className = "b " + (pw ? "bok" : "bwarn"); $("#acB").textContent = pw ? "protégée" : "ouverte";
  const when = ACC.changed ? new Date(ACC.changed * 1000).toLocaleDateString("fr-FR", { day: "numeric", month: "long", year: "numeric" }) : "—";
  setHtml($("#acKv"), kvHtml([["Accès", pw ? "mot de passe" : "ouvert à tout le réseau local"], ...(pw ? [["Appareils connectés", String(ACC.sessions)]] : []), ["Dernier changement", when]]));
  $("#acCur").hidden = !pw; $("#acOthers").hidden = !pw || ACC.sessions < 2; $("#acOut").hidden = !pw; $("#acOpen").hidden = !pw;
  $("#acSet").textContent = pw ? "Changer le mot de passe" : "Protéger la page";
}
$("#acForm").addEventListener("submit", async ev => {
  ev.preventDefault();
  const E = $("#acE"), pw = $("#acNew").value;
  if (pw !== $("#acNew2").value) { E.textContent = "Les deux mots de passe sont différents."; return; }
  try {
    await api("/api/password", { action: "set", password: pw, current: $("#acCur").value });
    E.textContent = ""; for (const i of ["#acCur", "#acNew", "#acNew2"]) $(i).value = "";
    toast("Mot de passe enregistré", ACC?.mode === "password" ? "les autres appareils sont déconnectés" : "la page est protégée", "ok");
  } catch (e) { E.textContent = e.message + "."; }
  loadAccess();
});
$("#acOthers").addEventListener("click", async () => {
  try { const r = await api("/api/password", { action: "logout_others" }); toast("Autres appareils déconnectés", `${r.closed} session(s) fermée(s)`, "ok"); } catch (e) { toast("Échec", e.message, "err"); }
  loadAccess();
});
$("#acOut").addEventListener("click", async () => { try { await api("/api/logout", {}); } catch (_) {} location.reload(); });
$("#acOpen").addEventListener("click", async () => {
  const cur = $("#acCur").value;
  if (!cur) { $("#acE").textContent = "Entrez le mot de passe actuel pour le retirer."; $("#acCur").focus(); return; }
  if (!confirm("Retirer le mot de passe ? Tout appareil du réseau local pourra régler le son, installer des plugins et éteindre le Pi.")) return;
  try { await api("/api/password", { action: "open", current: cur }); $("#acCur").value = ""; $("#acE").textContent = ""; toast("Mot de passe retiré", "la page est ouverte à tout le réseau local", "err"); }
  catch (e) { $("#acE").textContent = e.message + "."; }
  loadAccess();
});
let ST = null, DSP = null, EQV = null, SEL = 0;
const NOUT = 8, NZ = 4, ZCOL = ["#2dd4bf", "#f472b6", "#fbbf24", "#a78bfa"];
const OCOL = ["#fb923c", "#60a5fa", "#34d399", "#f472b6", "#facc15", "#a78bfa", "#f87171", "#22d3ee"];
const SRC_LABEL = { vban: "VBAN", vban2: "VBAN 2", vban3: "VBAN 3", snapcast: "Snapcast", airplay: "AirPlay", dlna: "DLNA", sendspin: "Sendspin 1", sendspin2: "Sendspin 2", sendspin3: "Sendspin 3", bluetooth: "Bluetooth" };
const isSendspin = id => /^sendspin[23]?$/.test(id || "");
const sendspinOf = id => (ST?.sendspin || {})[id] || null;   // état publié par le lecteur Sendspin de cette source

