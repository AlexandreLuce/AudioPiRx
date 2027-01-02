/* ---------- en-tête, onglet Statut, chaîne audio */
const SCOL = { vban: "#2dd4bf", vban2: "#5eead4", vban3: "#99f6e4", snapcast: "#fb923c", airplay: "#60a5fa", dlna: "#f472b6", sendspin: "#a78bfa", sendspin2: "#c084fc", sendspin3: "#e879f9", bluetooth: "#38bdf8" };
const SVG = p => `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.1" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${p}</svg>`;
const SICON = {
  vban: SVG('<circle cx="12" cy="12" r="2"/><path d="M16.2 7.8a6 6 0 0 1 0 8.4M7.8 16.2a6 6 0 0 1 0-8.4M19.1 4.9a10 10 0 0 1 0 14.2M4.9 19.1a10 10 0 0 1 0-14.2"/>'),
  snapcast: SVG('<rect x="2.5" y="4" width="8" height="16" rx="2"/><circle cx="6.5" cy="14" r="2.2"/><path d="M6.5 8h.01"/><rect x="13.5" y="4" width="8" height="16" rx="2"/><circle cx="17.5" cy="14" r="2.2"/><path d="M17.5 8h.01"/>'),
  airplay: SVG('<path d="M5 17H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h16a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2h-1"/><path d="m12 15 5 6H7z"/>'),
  dlna: SVG('<rect x="5" y="3" width="14" height="18" rx="2.5"/><circle cx="12" cy="14" r="3.2"/><path d="M12 7h.01"/>'),
  sendspin: SVG('<path d="M20.5 13a8.5 8.5 0 0 1-15.1 4.6M3.5 11a8.5 8.5 0 0 1 15.1-4.6"/><path d="M19 2.5v4.2h-4.2M5 21.5v-4.2h4.2"/>'),
  bluetooth: SVG('<path d="m7 7 10 10-5 5V2l5 5L7 17"/>'),
};
SICON.sendspin2 = SICON.sendspin3 = SICON.sendspin;
SICON.vban2 = SICON.vban3 = SICON.vban;
const NOTE = SVG('<path d="M9 18V5l12-2v13"/><circle cx="6" cy="18" r="3"/><circle cx="18" cy="16" r="3"/>');
const FICON = {
  zones: SVG('<path d="m12 2 9 5-9 5-9-5z"/><path d="m3 12 9 5 9-5"/><path d="m3 17 9 5 9-5"/>'),
  eq: SVG('<path d="M4 21v-7M4 10V3M12 21v-9M12 8V3M20 21v-5M20 12V3M1 14h6M9 8h6M17 16h6"/>'),
  mx: SVG('<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M3 9h18M3 15h18M9 3v18M15 3v18"/>'),
  dac: SVG('<rect x="5" y="2" width="14" height="20" rx="2.5"/><circle cx="12" cy="14" r="4"/><path d="M12 6h.01"/>'),
};
const srcName = id => SRC_LABEL[id] || id;
const setHtml = (el, h) => { if (el && el._h !== h) { el._h = h; el.innerHTML = h; } };
const lvl = (lab, db, cls) => {
  const p = Math.max(0, Math.min(100, (db + 60) / 60 * 100));
  return `<div class="lvl${cls ? " " + cls : ""}${db > -120 ? "" : " off"}"><b title="${esc(lab)}">${esc(lab)}</b><div class="lbar"><i class="mask" style="width:${100 - p}%"></i></div><span class="mv">${db > -120 ? nf(db) : "—"}</span></div>`;
};
const zoneOuts = (d, z) => Array.from({ length: nch() }, (_, i) => i).filter(i => d[`out${i + 1}_zone`] === z && d[`out${i + 1}_src`] !== "off");
const zoneSrcs = zi => [zi.source, zi.mix, zi.mix2].filter(Boolean).map(srcName);
const fmtBits = f => { const m = /(\d+)/.exec(f || ""); return m ? m[1] + " bits" : f || "?"; };
let PIMODEL = "", RTT = [];
function renderHealth(h, n) {               // pastilles « Santé » et connexion de l'en-tête (comme AudioPiTx)
  const ph = $("#pHealth"), pn = $("#pNet");
  ph.hidden = !h; pn.hidden = !n;
  if (h) {
    const bad = h.flows.filter(f => f.state === h.state), down = h.state === "bad";
    ph.querySelector(".dot").className = "dot " + h.state;
    setHtml(ph.querySelector("span"), "<b>Santé</b> · " + (h.state === "ok" ? "bonne" : esc(bad[0].name) + (bad.length > 1 ? ` + ${bad.length - 1}` : "") + (down ? " en défaut" : " : alerte")));
    ph.title = `Santé (incidents des ${h.window_s} dernières secondes) :\n` + h.flows.map(f =>
      `${f.state === "ok" ? "✓" : f.state === "warn" ? "⚠" : "✗"} ${f.name} : ${f.issues.length ? f.issues.join(" ; ") : "aucun incident"}`).join("\n");
  }
  if (n) {
    const pg = n.ping || {}, rtt = RTT.length >= 3 ? RTT.reduce((a, b) => a + b, 0) / RTT.length : null, wf = n.link === "wifi" && n.signal != null;
    const link = { ethernet: "Ethernet", wifi: "Wi-Fi", ap: "Point d'accès", none: "Hors réseau" }[n.link] || n.link;
    pn.querySelector(".dot").className = "dot " + (n.state === "ok" && rtt > 400 ? "warn" : n.state);      // page lente à joindre le Pi
    setHtml(pn.querySelector("span"), `<b>${esc(link)}</b>` + (wf ? ` ${n.signal} %` : "") + (pg.avg_ms != null ? ` · ${nf(pg.avg_ms, pg.avg_ms < 10 ? 1 : 0)} ms` : "") + (pg.loss_pct ? ` · ${pg.loss_pct} % perdus` : ""));
    pn.title = [`Connexion du Pi : ${link}${n.interface ? ` (${n.interface})` : ""}`, wf ? `Signal Wi-Fi : ${n.signal} % (${n.level_dbm} dBm)` : "",
      !n.gateway ? "" : !pg.count ? "Ping vers la box : mesure en cours" : pg.no_answer ? `La box (${n.gateway}) ne répond pas au ping`
        : `Ping vers la box (${n.gateway}) : ${pg.avg_ms != null ? `moyenne ${nf(pg.avg_ms, 1)} ms, pointe ${nf(pg.max_ms, 1)} ms, ` : ""}${pg.loss_pct} % perdus (${pg.count} essais)`,
      rtt != null ? `Réponse du Pi à cette page : ${Math.round(rtt)} ms` : ""].filter(Boolean).join("\n");
  }
}
function renderStatus() {
  const s = ST, e = s.engine, d = DSP || s.dsp, dac = e?.dac || {}, zs = e?.zones || [];
  if (s.model) PIMODEL = s.model;
  $("#sub").textContent = `${s.name} · ${s.host}`;
  $("#foot").textContent = `AudioPiRx${s.release ? " " + s.release : ""} · page ${s.version}` + (e ? ` · moteur ${e.version}` : " · moteur arrêté") + (PIMODEL ? " · " + PIMODEL : "");
  upFromStatus(s.update);
  const playing = !!e && zs.some((z, i) => i < d.zones && zoneSrcs(z).length);
  setHtml($("#pZones"), Array.from({ length: d.zones }, (_, i) => {
    const z = i + 1, list = zoneSrcs(zs[i] || {}), c = ZCOL[i];
    return `<button class="pill" type="button" data-go="mz${z}" style="--z:${c}" title="Zone ${z} : console"><i class="dot" style="${list.length ? `background:${c};box-shadow:0 0 8px ${c}` : ""}"></i><span><b>Zone ${z}</b> · ${list.length ? esc(list.join(" + ")) : "silence"}</span></button>`;
  }).join(""));
  const pd = $("#pDsp");
  pd.dataset.go = e ? "t-mix" : "t-systeme";
  pd.querySelector(".dot").className = "dot " + (!e ? "bad" : !playing ? "" : e.bitperfect ? "ok" : "acc");
  pd.querySelector("span").textContent = !e ? "Moteur arrêté" : !playing ? "Silence" : e.bitperfect ? "Son au bit près" : "Son traité";
  pd.title = !e ? "Moteur audio arrêté : onglet Système" : e.bitperfect ? "Le DAC reçoit le son des sources au bit près" : "Niveaux, correcteurs, égaliseurs, effets ou matrice modifient le son : console";
  $("#pFmt span").textContent = e ? `${nf(e.rate / 1000, e.rate % 1000 ? 1 : 0)} kHz · ${fmtBits(dac.fmt)} · ${nch()} voies` : `${nch()} voies`;
  renderHealth(s.health, s.network);
  if (CUR === "statut") renderStatTab(s, e, d, zs);
  if (CUR === "sortie") renderFlow(s, e, d, zs);
}
function renderStatTab(s, e, d, zs) {
  const es = {}; (e?.sources || []).forEach(x => es[x.name] = x);
  const dac = e?.dac || {};
  $("#stZ").textContent = !e ? "moteur audio arrêté" : `${d.zones} zone${d.zones > 1 ? "s" : ""} · ${e.bitperfect ? "son au bit près" : "son traité"}`;
  setHtml($("#stZones"), Array.from({ length: d.zones }, (_, i) => {
    const z = i + 1, zi = zs[i] || {}, k = `zone${z}_`, list = zoneSrcs(zi), outs = zoneOuts(d, z).length, vol = d[k + "volume_db"], pref = d[k + "source"];
    return `<div class="card metric zm" style="--z:${ZCOL[i]}" data-go="mz${z}" title="Régler la zone ${z} dans la console">
      <div class="k"><svg class="ico" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" style="color:${ZCOL[i]}"><rect x="5" y="2" width="14" height="20" rx="2.5"/><circle cx="12" cy="14" r="4"/><path d="M12 6h.01"/></svg>Zone ${z}
        <span class="b ${outs ? "bmut" : "bwarn"}">${outs ? `${outs} voie${outs > 1 ? "s" : ""}` : "aucune voie"}</span></div>
      <div class="v">${list.length ? esc(list[0]) + (list.length > 1 ? `<small>+ ${esc(list.slice(1).join(" + "))}</small>` : "") : '<span class="none">Silence</span>'}</div>
      <div class="d">${list.length ? `retard ${nf(zi.latency_ms || 0, 0)} ms` : pref === "auto" ? "attend une source" : `attend ${esc(srcName(pref))}`} · volume ${vol <= -80 ? "coupé" : nf(vol) + " dB"}</div>
      <div class="lvls">${lvl("G", zi.in ? zi.in[0][0] : -120)}${lvl("D", zi.in ? zi.in[1][0] : -120)}</div></div>`;
  }).join(""));
  const on = s.sources.filter(x => x.enabled).length, snd = s.sources.filter(x => es[x.id]?.state === "sound").length;
  $("#stS").textContent = `${on} en marche · ${snd} en lecture`;
  setHtml($("#srcList"), s.sources.map(x => {
    const r = es[x.id] || {}, run = Object.values(x.services).every(v => v === "active"), rz = r.zones || (r.zone ? [r.zone] : []);
    const vs = x.id.startsWith("vban") ? s[x.id] : null;
    const converted = x.enabled && vs?.mode === "alsa" && vs.rate && vs.rate !== (e?.rate ?? s.rate);
    const conversionError = x.enabled && vs?.state === "erreur";
    const where = rz.length > 1 ? `les zones ${rz.join(", ")}` : rz.length ? `la zone ${rz[0]}` : "";
    let st = !x.installed ? "logiciel non installé" : !x.enabled ? "arrêtée" : !run ? "service en panne" :
      r.state === "sound" ? (where ? `joue dans ${where}` : "joue, dans aucune zone") : r.state === "open" ? "ouverte, silence" : r.state === "error" ? "format refusé" : "en attente";
    if (conversionError) st = "conversion ALSA indisponible";
    else if (converted) st += ` · conversion ${vs.rate} → ${e?.rate ?? s.rate} Hz`;
    if (vs?.sender && r.state && r.state !== "idle") st += ` · ${esc(vs.sender)} · ${esc(vs.format)}`;
    const ss = isSendspin(x.id) && x.enabled ? sendspinOf(x.id) : null;
    if (ss) st = `lecteur « ${esc(ss.name)} »${ss.connected ? ` de ${esc(ss.server || "Music Assistant")}` : " · aucun serveur"} · ${st}`;
    if (r.direct) st += " · direct";
    if (r.state && r.state !== "idle" && r.reserve_ms) st += ` · réserve ${nf(r.reserve_ms, 0)} ms`;
    const [bc, bt] = !x.installed ? ["bmut", "absente"] : !x.enabled ? ["bmut", "arrêtée"] : !run ? ["bbad", "en panne"] : conversionError ? ["bbad", "conversion en panne"] : r.state === "sound" ? (where ? ["bok", where.replace("les ", "").replace("la ", "")] : ["bwarn", "sans zone"])
      : r.state === "error" ? ["bwarn", "format refusé"] : ["bmut", "en attente"];
    const pair = ss && !ss.unpaired
      ? `<button class="btn sm" type="button" data-pair="${ss.pairing_window ? "cancel" : "pair"}" data-pid="${x.id}" title="${ss.pairing_code ? "Code à saisir dans Music Assistant : " + esc(ss.pairing_code) : "Autoriser un serveur Music Assistant"}">${ss.pairing_code ? "Code " + esc(ss.pairing_code) : ss.pairing_window ? "Annuler" : "Appairer"}</button>` : "";
    return `<div class="srow${x.enabled && run && r.state === "sound" ? " on" : ""}${x.installed || x.enabled ? "" : " dis"}" style="--z:${SCOL[x.id] || "var(--acc)"}">
      <span class="zi">${SICON[x.id] || NOTE}</span><div class="rinfo"><b>${esc(x.label)}</b><small>${st}</small></div>
      <span class="b ${bc}">${bt}</span>${pair}
      <button class="sw go" type="button" role="switch" aria-checked="${x.enabled}" data-sid="${x.id}" data-on="${x.enabled ? 0 : 1}" ${x.installed || x.enabled ? "" : "disabled"} title="${x.enabled ? "Arrêter" : "Démarrer"} ${esc(x.label)}"><i></i>${x.enabled ? "Marche" : "Arrêt"}</button></div>`;
  }).join(""));
  const dl = e?.dacl || [];
  setHtml($("#dacMeters"), Array.from({ length: nch() }, (_, i) => {
    const nm = d[`out${i + 1}_name`], off = d[`out${i + 1}_src`] === "off";
    return lvl((nm || chanLabel(i)) + (off ? " (muette)" : ""), dl[i] ? dl[i][0] : -120, "wide");
  }).join(""));
  $("#stO").textContent = e ? `${nf(e.rate / 1000, e.rate % 1000 ? 1 : 0)} kHz · ${fmtBits(dac.fmt)} · ${nch()} voies` : "moteur audio arrêté";
  setHtml($("#rxInfo"), kvHtml([
    ["Sortie", `${esc({ i2s: "DAC I2S", usb: "carte USB", spdif: "S/PDIF (PCM)", ac3: "S/PDIF, Dolby Digital 5.1" }[s.output] || s.output)} · ${nch()} voies`],
    ["Carte", (s.dac ? esc(s.dac) + " · " : "") + esc(dac.dev || "—")],
    ["Format", e ? `${nf(e.rate / 1000, 1)} kHz · ${esc(dac.fmt)}` : "—"],
    ["Retard du DAC", e ? `${nf(e.latency_ms, 1)} ms · tampon ${dac.buffer}, période ${dac.period}` : "—"],
    ["Calcul", e?.load ? `${nf(e.load[0], 0)} % du temps disponible, ${e.load[1] > 80 ? '<span class="b bwarn">' : ""}${nf(e.load[1], 0)} % au plus${e.load[1] > 80 ? "</span>" : ""}` : "—"],
    ["Incidents", e ? (dac.xrun || e.clips ? `<span class="b bwarn">DAC ${dac.xrun} · écrêtages ${e.clips}</span>` : '<span class="b bok">aucun</span>') : "—"],
  ]));
}
$("#srcList").onclick = async ev => {
  const p = ev.target.closest("[data-pair]"), b = ev.target.closest("[data-sid]");
  if (p) { try { await api("/api/sendspin", { cmd: p.dataset.pair, id: p.dataset.pid }); } catch (err) { toast("Sendspin", err.message, "err"); } setTimeout(poll, 600); }
  if (b && !b.disabled) {
    b.disabled = true;
    try { await api("/api/source", { id: b.dataset.sid, enabled: +b.dataset.on }); } catch (err) { toast("Source refusée", err.message, "err"); }
    poll();
  }
};
function renderFlow(s, e, d, zs) {
  const es = {}; (e?.sources || []).forEach(x => es[x.name] = x);
  const on = s.sources.filter(x => x.enabled), snd = on.filter(x => es[x.id]?.state === "sound");
  const zon = zs.filter((z, i) => i < d.zones && zoneSrcs(z).length).length;
  const eqz = Array.from({ length: d.zones }, (_, i) => i + 1).filter(z => d[`zone${z}_eq`]);
  const outs = Array.from({ length: nch() }, (_, i) => i).filter(i => d[`out${i + 1}_src`] !== "off").length;
  const dac = e?.dac || {}, arrow = '<span class="farrow"></span>';
  const node = (go, z, icon, t, sub, dot, off) => `<button class="fnode${off ? " off" : ""}" type="button" data-go="${go}" style="--z:${z}"><span class="zi">${icon}</span><span><b>${t}</b><small>${sub}</small></span>${dot != null ? `<i class="dot ${dot}"></i>` : ""}</button>`;
  setHtml($("#flow"), node("t-statut", "var(--zsrc)", NOTE, "Sources", `${on.length} en marche · ${snd.length} joue${snd.length > 1 ? "nt" : ""}`, snd.length ? "ok" : "", !on.length) + arrow
    + node("zZones", "var(--acc)", FICON.zones, "Zones", `${d.zones} active${d.zones > 1 ? "s" : ""} · ${zon} joue${zon > 1 ? "nt" : ""}`, zon ? "acc" : "") + arrow
    + node("t-mix", "var(--zfx)", FICON.eq, "Console", eqz.length ? `traitements : ${eqz.map(z => "z" + z).join(" ")}` : "niveaux, correcteurs", null) + arrow
    + node("zMx", "var(--zout)", FICON.mx, "Matrice", `${outs} voie${outs > 1 ? "s" : ""} sur ${nch()}`, null) + arrow
    + node("t-systeme", "var(--zdac)", FICON.dac, "DAC", e ? `${nf(e.rate / 1000, e.rate % 1000 ? 1 : 0)} kHz · ${fmtBits(dac.fmt)}` : "moteur arrêté", e ? (dac.xrun ? "warn" : "ok") : "bad"));
  $("#zZB").textContent = `${d.zones} zone${d.zones > 1 ? "s" : ""}`;
}

