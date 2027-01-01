/* ---------- carte son */
let DAC = null;
const KIND_TXT = { usb: "USB", i2s: "I2S", spdif: "S/PDIF", hdmi: "HDMI", jack: "prise casque" };
async function loadDac() {
  try { DAC = await api("/api/dac"); } catch (e) { return; }
  const outs = o => (o || []).map(x => DAC.out_txt[x] || x).join(" + ");
  const c = DAC.current, p = DAC.profiles.find(x => x.id === DAC.profile);
  $("#dacB").className = "b " + (DAC.present ? "bok" : "bbad");
  $("#dacB").textContent = DAC.present ? (c ? KIND_TXT[c.kind] || c.kind : "") + " · " + DAC.channels + " voies" : "absente";
  setHtml($("#dacKv"), kvHtml([
    ["Carte", DAC.present ? esc(c.name) + (c.chip ? ` <span class="b bmut">${esc(c.chip)}</span>` : "") : `<span class="b bbad">${esc(DAC.card || "—")} introuvable</span>`],
    ["Modèle choisi", esc(p ? p.name : "réglage à la main")],
    ["Sorties", esc(outs(c ? c.outputs : p?.outputs))],
    ...(c && c.formats.length ? [["Formats", esc(c.formats.join(", ") + " · " + c.rates.map(r => nf(r / 1000, r % 1000 ? 1 : 0)).join(" / ") + " kHz")]] : []),
    ["Périphérique", `<code>${esc(DAC.device)}</code>`]]));
  const note = c && c.outputs.includes("optical") && c.outputs.includes("analog")
    ? `Cette carte a une sortie <b>analogique</b> et une sortie <b>optique</b> : ${c.chip ? "la sortie optique recopie la sortie analogique (même son, en numérique) ; elles ne se séparent pas" : "le même son part sur les deux"}. ${DAC.split && DAC.split.outputs ? "Choisissez ci-dessous celles qui jouent (l'autre se tait, sans arrêter le son)." : "Branchez l'une, l'autre ou les deux."} Le volume des zones agit sur les deux.` : "";
  $("#dacNote").innerHTML = note; $("#dacNote").hidden = !note;
  dacSplit();
  dacRate();
  dacExtras();
  $("#dacReboot").hidden = !DAC.reboot;
  dacI2s();
  const sel = $("#dacProf");
  if (!sel.options.length || sel.dataset.v !== DAC.profile) {
    const grp = { usb: "Cartes USB", i2s: "DAC I2S (connecteur du Pi)", spdif: "Sortie numérique S/PDIF", hdmi: "Raspberry Pi", jack: "Raspberry Pi" };
    const groups = {};
    for (const q of DAC.profiles) (groups[grp[q.kind]] ||= []).push(q);
    sel.innerHTML = Object.entries(groups).map(([g, l]) => `<optgroup label="${esc(g)}">${l.map(q => `<option value="${esc(q.id)}"${q.unfit ? ` disabled title="${esc(q.unfit)}"` : ""}>${esc(q.name)}${q.unfit ? " (ne convient pas à la carte branchée)" : ""}</option>`).join("")}</optgroup>`).join("");
    sel.value = DAC.profile || (c && c.kind === "usb" ? "usb" : "pcm5102");
    sel.dataset.v = DAC.profile;
    dacForm();
  }
  $("#dacCards").innerHTML = DAC.cards.length ? `<table class="kv">${kvHtml(DAC.cards.map(k => [
    `${esc(k.name)}${k.port ? ` <span class="b bmut">port USB ${esc(k.port)}</span>` : ""}${k.id === DAC.card ? ' <span class="b bok">utilisée</span>' : (DAC.extras || []).some(e => e.card === k.id) ? ' <span class="b bok">en plus</span>' : ""}`,
    `${esc(KIND_TXT[k.kind] || k.kind)}${outs(k.outputs) !== (KIND_TXT[k.kind] || k.kind) ? " · " + esc(outs(k.outputs)) : ""} · ${k.channels} voie(s)${k.usbid ? ` · <code>${esc(k.usbid)}</code>` : ""} · <code>${esc(k.id)}</code>`]))}</table>`
    : '<p class="hint">Aucune carte son détectée (une carte I2S n\'apparaît qu\'après le redémarrage qui charge son overlay).</p>';
}
/* cartes supplémentaires : voies de la matrice après celles du DAC, état relevé par le moteur */
function dacExtras() {
  const ex = DAC.extras || [], live = (ST && ST.engine && ST.engine.extra) || [];
  const vs = e => `voie${e.channels > 1 ? "s" : ""} ${e.first}${e.channels > 1 ? " à " + (e.first + e.channels - 1) : ""}`;
  setHtml($("#dacX"), ex.length ? `<table class="kv">${kvHtml(ex.map((e, i) => {
    const l = live.find(x => (x.dev || "").includes(`CARD=${e.card},`));
    const st = !e.present ? '<span class="b bbad">absente</span>'
      : !l ? '<span class="b bmut">moteur relancé…</span>'
      : l.ok ? `<span class="b bok">joue</span> ${esc(l.fmt)} · réserve ${nf(l.fill_ms, 1)} ms (visée ${nf(l.reserve_ms, 1)}) · ${l.corr} rattrapage(s)${l.xrun ? ` · <span class="b bwarn">${l.xrun} manque(s)</span>` : ""}`
      : `<span class="b bbad">${esc(l.why || "arrêtée")}</span>`;
    return [`${esc(e.name)} <span class="b bmut">${vs(e)} de la matrice</span>`, `${st} <button class="btn sm" type="button" data-xdel="${i}">Retirer</button>`];
  }))}</table>` : '');
  $("#dacX").querySelectorAll("[data-xdel]").forEach(b => b.onclick = () =>
    dacXSave(ex.filter((_, i) => i !== +b.dataset.xdel), "Carte retirée"));
  const used = new Set([DAC.card, ...ex.map(e => e.card)]), i2s = k => k === "i2s" || k === "spdif";
  const mainI2s = DAC.current ? i2s(DAC.current.kind) : false, xI2s = ex.some(e => i2s(e.kind));
  const free = (DAC.max_channels || 8) - (DAC.total_channels || 2);
  const cand = DAC.cards.filter(c => !used.has(c.id) && !(i2s(c.kind) && (mainI2s || xI2s)));
  const sel = $("#dacXCard"), keep = sel.value;
  if (sel.dataset.v !== cand.map(c => c.id).join()) {
    sel.innerHTML = cand.map(c => `<option value="${esc(c.id)}">${esc(c.name)}${c.port ? " (port USB " + esc(c.port) + ")" : ""} · ${esc(KIND_TXT[c.kind] || c.kind)}</option>`).join("");
    sel.dataset.v = cand.map(c => c.id).join();
    if (cand.some(c => c.id === keep)) sel.value = keep;
    dacXCh();
  }
  $("#dacXAdd").hidden = !cand.length || free < 1 || ex.length >= 3;
  $("#dacXHint").textContent = ex.length >= 3 ? "Trois cartes supplémentaires au plus."
    : free < 1 ? "Les 8 voies de la matrice sont prises." : !cand.length ? "Aucune autre carte branchée." : "";
}
function dacXCh() {
  const c = DAC.cards.find(x => x.id === $("#dacXCard").value), free = (DAC.max_channels || 8) - (DAC.total_channels || 2);
  const n = c ? Math.max(1, Math.min(c.channels, free)) : 0;
  $("#dacXCh").innerHTML = Array.from({ length: n }, (_, i) => n - i).map(k => `<option value="${k}">${k} voie${k > 1 ? "s" : ""}</option>`).join("");
  if (n >= 2) $("#dacXCh").value = "2";
}
$("#dacXCard").onchange = dacXCh;
async function dacXSave(list, msg) {
  try { await api("/api/dac", { action: "extra", extras: list.map(e => ({ card: e.card, channels: e.channels })) }); toast(msg, "moteur relancé", "ok"); }
  catch (e) { toast("Cartes supplémentaires", e.message, "err"); }
  loadDac();
}
$("#dacXGo").onclick = () => dacXSave([...(DAC.extras || []), { card: $("#dacXCard").value, channels: +$("#dacXCh").value }], "Carte ajoutée");

/* sorties séparées (carte qui le permet) : analogique, optique ou les deux ; état de la puce analogique */
const PCM_ST = { 0: "arrêtée", 5: "en lecture", 8: "en veille (pas d'horloge I2S)" };
function dacSplit() {
  const sp = DAC.split || {}, box = $("#dacSplit"), seg = $("#dacSplitSeg");
  box.hidden = !(sp.outputs && sp.outputs.length);
  if (box.hidden) return;
  const on = new Set(sp.on || []), all = sp.outputs;
  const opts = [[all, all.map(o => DAC.out_txt[o]).join(" + ")], ...all.map(o => [[o], DAC.out_txt[o] + " seule"])];
  seg.innerHTML = opts.map(([v, t]) => `<button type="button" data-o="${esc(v.join(","))}" class="${v.length === on.size && v.every(o => on.has(o)) ? "on" : ""}">${esc(t)}</button>`).join("");
  const a = sp.analog;
  $("#dacSplitSt").textContent = a ? `PCM5122 : ${a.muted ? "en sourdine" : PCM_ST[a.state] || "état " + a.state}` : "";
  seg.querySelectorAll("button").forEach(b => b.onclick = async () => {
    seg.querySelectorAll("button").forEach(x => x.disabled = true);
    try { DAC = await api("/api/dac", { action: "outputs", outputs: b.dataset.o.split(",") }); toast("Sorties", b.textContent, "ok"); }
    catch (e) { toast("Sorties", e.message, "err"); }
    loadDac();
  });
}
/* carte I2S posée sur le connecteur : puces repérées sur le bus I2C, carte courante proposée */
function dacI2s() {
  const box = $("#dacI2s"), sp = DAC.suggest && DAC.profiles.find(x => x.id === DAC.suggest);
  const chips = (DAC.i2c || []).map(c => `${c.chip.toUpperCase()} en ${c.addr}${c.bound ? " (pilote chargé)" : ""}`).join(", ");
  if (sp && sp.id !== DAC.profile) {
    box.innerHTML = `Carte I2S repérée sur le connecteur : <b>${esc(DAC.suggest_why)}</b>${DAC.hat ? ` — ${esc(DAC.hat.vendor)} ${esc(DAC.hat.product)}` : ""} (${esc(chips)}). `
      + `<button class="btn sm primary" type="button" id="dacUse">Choisir « ${esc(sp.name)} »</button>`;
    box.hidden = false;
    $("#dacUse").onclick = () => { $("#dacProf").value = sp.id; dacForm(); $("#dacProf").scrollIntoView({ block: "center" }); };
  } else box.hidden = true;
  $("#dacScan").textContent = DAC.i2c === null ? "Rechercher une carte I2S sur le connecteur (bus I2C allumé)" : `Bus I2C : ${chips || "aucune puce audio"} — rechercher de nouveau`;
}
const khz = r => nf(r / 1000, r % 1000 ? 1 : 0) + " kHz";
let rateBusy = false;
function dacRate() {                                  // fréquence du moteur et du DAC : moteur et sources relancés, retour si la carte refuse
  const r = DAC.rate, seg = $("#dacRateSeg");
  $("#dacRate").hidden = !r;
  if (!r || rateBusy) return;
  setHtml(seg, r.choices.map(c => `<button type="button" data-hz="${c.hz}" class="${c.hz === r.now ? "on" : ""}" aria-pressed="${c.hz === r.now}"${c.why ? ` disabled title="${esc(c.why)}"` : ""}>${khz(c.hz)}</button>`).join(""));
  const no = r.choices.filter(c => c.why);
  $("#dacRateSt").textContent = (no.length ? `${no.map(c => khz(c.hz)).join(", ")} : ${no[0].why}` : "");
  seg.querySelectorAll("button").forEach(b => b.onclick = async () => {
    const hz = +b.dataset.hz;
    if (hz === DAC.rate.now || rateBusy) return;
    rateBusy = true;
    seg.querySelectorAll("button").forEach(x => { x.disabled = true; x.classList.toggle("on", x === b); });
    $("#dacRateSt").textContent = `Passage à ${khz(hz)} : le son se coupe quelques secondes…`;
    try { await api("/api/dac", { action: "rate", rate: hz }); toast("Fréquence de sortie", khz(hz), "ok"); }
    catch (e) { toast("Fréquence inchangée", e.message, "err"); }
    rateBusy = false; seg._h = null; seg.innerHTML = "";
    loadDac(); setTimeout(poll, 1500);
  });
}
$("#dacScan").onclick = async () => {
  const b = $("#dacScan"); b.disabled = true;
  try { DAC = await api("/api/dac", { action: "scan" }); $("#dacProf").dataset.v = ""; await loadDac(); }
  catch (e) { toast("Recherche impossible", e.message, "err"); }
  b.disabled = false;
};
function dacForm() {
  if (!DAC) return;
  const p = DAC.profiles.find(x => x.id === $("#dacProf").value);
  if (!p) return;
  const cards = DAC.cards.filter(k => k.kind === p.kind || (p.kind === "spdif" && k.kind === "i2s") || (p.kind === "i2s" && k.kind === "spdif"));
  const cs = $("#dacCard");
  cs.innerHTML = cards.map(k => `<option value="${esc(k.id)}">${esc(k.name)} (${esc(k.id)})</option>`).join("")
    + (["i2s", "spdif"].includes(p.kind) ? `<option value="">carte attendue : ${esc(p.card)}</option>` : "");
  if (cards.some(k => k.id === DAC.card)) cs.value = DAC.card;
  cs.hidden = !cs.options.length;
  const k = cards.find(x => x.id === cs.value);
  const max = Math.min(p.channels, k ? k.channels : p.channels);
  $("#dacCh").innerHTML = Array.from({ length: max }, (_, i) => i + 1).filter(n => n === 1 || n % 2 === 0)
    .map(n => `<option value="${n}">${n} voie${n > 1 ? "s" : ""}</option>`).join("");
  $("#dacCh").value = String(Math.min(max, +DAC.channels || 2));
  $("#dacPH").textContent = (p.note ? p.note + ". " : "") + (p.overlay && !DAC.cards.some(c => c.id === p.card) ? `Overlay ${p.overlay} : chargé au prochain démarrage du Pi.` : "")
    + (p.kind === "usb" && !cards.length ? "Aucune carte USB branchée." : "");
  $("#dacGo").disabled = (["usb", "hdmi", "jack"].includes(p.kind) && !cards.length) || !!p.unfit;
  if (p.unfit) $("#dacPH").textContent = "Ne convient pas à la carte branchée (puces lues sur le bus I2C) : " + p.unfit + ".";
}
$("#dacProf").onchange = dacForm;
$("#dacCard").onchange = dacForm;
$("#dacGo").onclick = async () => {
  const b = $("#dacGo"); b.disabled = true;
  try {
    const r = await api("/api/dac", { profile: $("#dacProf").value, card: $("#dacCard").value || null, channels: +$("#dacCh").value });
    toast("Carte son enregistrée", r.reboot ? "redémarrez le Pi pour charger son overlay" : "moteur relancé", "ok");
  } catch (e) { toast("Carte son refusée", e.message, "err"); }
  b.disabled = false; $("#dacProf").dataset.v = ""; loadDac(); setTimeout(poll, 2500);
};
function renderOut() { if (!DSP || !ST || $("#tab-sortie").hidden) return; renderZoneCount(); renderPresets(); renderMatrix(); renderEditor(); draw(); }

