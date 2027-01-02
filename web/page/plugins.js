/* ---------- plugins (même API qu'AudioPiTx) */
const PL_ICON = SVG('<rect x="3" y="3" width="7" height="7" rx="1.5"/><rect x="14" y="3" width="7" height="7" rx="1.5"/><rect x="3" y="14" width="7" height="7" rx="1.5"/><path d="M17.5 14v7M14 17.5h7"/>');
const FOLDB = $(".zfold").outerHTML;
/* plugin hors catalogue : examiné d'abord (droits, paquets, empreinte), installé seulement après confirmation */
const API_TXT = { eq: "régler les traitements du son et déclencher la sirène", zones: "modifier les zones (sources, volumes)", plugins: "voir les autres plugins et lancer leurs actions" };
const DSP_TXT = { peq: "égaliseur paramétrique", geq10: "égaliseur 10 bandes", filter: "filtre résonant double", siren: "sirène dub", delay: "délai analogique", echo: "écho et réverbération", mixer: "mixage (départs et retours d'effets)" };
const plImg = p => p.image ? `<img class="plimg" src="/api/plugins/image?id=${encodeURIComponent(p.id)}&amp;v=${encodeURIComponent(p.image)}" width="320" height="200" alt="" draggable="false">`
  : `<span class="zi">${PL_ICON}</span>`;                         // illustration du plugin (image.svg), sinon une icône
const plRights = p => [(p.dsp || []).length && "Ajoute à la console : " + p.dsp.map(x => DSP_TXT[x] || x).join(", "),
  (p.api || []).length && "Peut " + p.api.map(x => API_TXT[x] || x).join(", "), (p.apt || []).length && "Installe aussi : " + p.apt.join(", ")].filter(Boolean);
const plShort = t => /^Ajoute à la console/.test(t || "") ? "" : String(t || "").replace(/ \([^)]*\)/g, "").split(/ : |\. | ; |, (?:après|avec|chacun|sans|joue) /)[0].replace(/\.$/, "");   // début de la description ; rien si elle répète le nom
const plGroups = (L, list) => (L.categories || [["", ""]]).map(([id, label]) => [label, list.filter(p => !id || p.category === id)]).filter(g => g[1].length);
function verCmp(a, b) {                   // « 1.10.0 » > « 1.9.2 » ; null si l'une des deux ne se lit pas
  const n = v => { const m = /^\s*v?(\d+(?:\.\d+)*)/i.exec(String(v)); return m && m[1].split(".").map(Number); }, x = n(a), y = n(b);
  if (!x || !y) return null;
  for (let i = 0; i < Math.max(x.length, y.length); i++) { const d = (x[i] || 0) - (y[i] || 0); if (d) return Math.sign(d); }
  return 0;
}
let PL_SHA = null;
async function plugInspect(url) {
  const b = $("#plugUrlGo"); b.disabled = true; b.textContent = "Examen…";
  try {
    const I = (await api("/api/plugins", { action: "inspect", url })).inspect;
    PL_SHA = I.sha256;
    const li = a => a.length ? `<ul class="bkrep">${a.join("")}</ul>` : "";
    const rights = [...I.api.map(a => `<li>${esc(API_TXT[a] || a)}</li>`),
      ...I.dsp.map(d => `<li>mettre en service un traitement du moteur : ${esc(DSP_TXT[d] || d)}</li>`),
      ...(I.groups.length ? [`<li>accès matériel : ${esc(I.groups.join(", "))}</li>`] : []),
      ...I.hardware.map(h => `<li>réglage matériel du Pi : ${esc(h)} (config.txt)</li>`)];
    const apt = I.apt.map(p => `<li class="${I.apt_refused.includes(p) ? "warn" : ""}">${esc(p)}${I.apt_refused.includes(p) ? " — <b>refusé</b> (hors de la liste permise)" : ""}</li>`);
    $("#plDlgT").textContent = `${I.installed ? "Mettre à jour" : "Installer"} ${I.name} ${I.version} ?`;
    $("#plDlgB").innerHTML = `<p>${esc(I.description || "")}</p>
      <table class="kv">${kvHtml([["Source", esc(I.source)], ["Auteur", esc(I.author || "—")], ...(I.installed ? [["Installé", esc(I.installed)]] : []),
        ["Taille", nf(I.size / 1024, 0) + " Ko"], ["SHA-256", `<code style="word-break:break-all;font-size:11.5px">${esc(I.sha256)}</code>`]])}</table>
      <div class="zsec">Droits demandés</div>${rights.length ? li(rights) : '<p class="hint">Aucun : le plugin tourne sans droit particulier.</p>'}
      ${apt.length ? `<div class="zsec">Paquets Debian (installés en root)</div>${li(apt)}` : ""}
      ${I.pip.length ? `<div class="zsec">Dépendances Python (installées sans droits)</div>${li(I.pip.map(x => `<li>${esc(x)}</li>`))}` : ""}
      <p class="hint" style="margin-top:12px">Le code d'un plugin tourne sur le Pi : n'installez que ceux dont vous connaissez l'auteur.</p>`;
    $("#plDlgOk").disabled = I.apt_refused.length > 0;
    $("#plDlg").showModal();
  } catch (e) { toast("Plugin refusé", e.message, "err"); }
  b.disabled = false; b.textContent = "Examiner…";
}
$("#plDlgNo").onclick = () => { PL_SHA = null; $("#plDlg").close(); };
$("#plDlgOk").onclick = () => { const sha = PL_SHA; PL_SHA = null; $("#plDlg").close(); if (sha) { $("#plugUrl").value = ""; plugCmd({ action: "install", sha256: sha }); } };
$("#plugUrlOk").onchange = async ev => {
  const allow = ev.target.checked; let current;
  if (allow) {
    try { ACC = await api("/api/session"); } catch (_) {}
    if (ACC?.mode === "password") {
      current = prompt("Mot de passe de la page, pour permettre les plugins hors catalogue :");
      if (current == null) { ev.target.checked = false; return; }
    }
  }
  try { await api("/api/plugins", { action: "url_policy", allow, current }); } catch (e) { toast("Refusé", e.message, "err"); }
  loadPlugins();
};
async function plugCmd(body) { try { await api("/api/plugins", body); } catch (e) { toast("Plugins", e.message, "err"); } setTimeout(loadPlugins, 400); }
async function loadPlugins() {
  let L;
  try { L = await api("/api/plugins"); } catch (e) { $("#plugList").innerHTML = `<p class="plwarn err">${esc(e.message)}</p>`; return; }
  const inst = Object.fromEntries(L.plugins.map(p => [p.id, p.version])), yes = v => v === true || v === "1" || v === "true";
  const logs = new Set($$("#plugList details.pllog[open]").map(x => x.closest(".zone").dataset.id));
  const card = p => {
    const sv = p.service || {}, on = sv.UnitFileState === "enabled", act = sv.ActiveState === "active", st = p.status;
    const [bc, bt] = act ? (st && st.ok === false ? ["bwarn", "à vérifier"] : ["bok", "en marche"]) : on ? (sv.ActiveState === "activating" ? ["bwarn", "démarrage…"] : ["bbad", "en panne"]) : ["bmut", "arrêté"];
    const form = (p.settings || []).map(s => {
      const v = (p.conf || {})[s.key] ?? s.default ?? "";
      const dynamic = s.choices && Array.isArray(st?.choices?.[s.key]) ? st.choices[s.key] : [];
      const opts = dynamic.slice();
      if (dynamic.length && !dynamic.some(([o]) => String(o) === String(v)))
        opts.unshift([String(v), String(v)]);
      const inp = s.type === "select" ? `<select name="${s.key}">${s.options.map(([o, l]) => `<option value="${esc(o)}" ${String(v) === String(o) ? "selected" : ""}>${esc(l)}</option>`).join("")}</select>`
        : dynamic.length ? `<select name="${s.key}">${opts.map(([o, l]) => `<option value="${esc(o)}" ${String(v) === String(o) ? "selected" : ""}>${esc(l)}</option>`).join("")}</select>`
        : s.type === "bool" ? `<select name="${s.key}"><option value="1" ${yes(v) ? "selected" : ""}>oui</option><option value="0" ${yes(v) ? "" : "selected"}>non</option></select>`
        : `<input name="${s.key}" type="${s.type === "password" ? "password" : s.type === "number" ? "number" : "text"}" value="${esc(v)}" ${s.min !== undefined ? `min="${s.min}"` : ""} ${s.max !== undefined ? `max="${s.max}"` : ""} ${s.step !== undefined ? `step="${s.step}"` : ""}>`;
      return `<label>${esc(s.label)}${inp}${s.help ? `<small class="fhelp">${esc(s.help)}</small>` : ""}</label>`;
    }).join("");
    const page = p.web_port ? `<a href="http://${location.hostname}:${p.web_port}/" target="_blank" rel="noopener">Ouvrir sa page ›</a>` : "";
    return `<section class="zone${on ? "" : " zoff"}" id="pl-${esc(p.id)}" data-id="${esc(p.id)}" style="--z:var(--zpl)">
      <div class="zhead">${plImg(p)}
        <div class="ztit" title="${esc(p.description || "")}"><h2>${esc(p.name)}<small>${esc(p.version || "")}</small></h2></div>
        <span class="b ${bc}">${bt}</span>
        <button class="sw go" type="button" role="switch" aria-checked="${on}" data-a="${on ? "disable" : "enable"}" title="${on ? "Désactiver" : "Activer"} le plugin"><i></i>${on ? "Marche" : "Arrêt"}</button>
        ${FOLDB}</div>
      <div class="zbody">
        ${st || page ? `<div class="plstate"><i class="dot ${st && st.ok === false ? "warn" : act ? "ok" : ""}"></i><span class="pltxt">${esc(st ? st.text : act ? "en marche" : "arrêté")}</span>${page}</div>` : ""}
        ${st && (st.items || []).length ? `<table class="kv" style="margin-top:8px">${kvHtml(st.items.map(([k, v]) => [esc(k), esc(v)]))}</table>` : ""}
        ${p.error ? `<p class="plwarn err">${esc(p.error)}</p>` : ""}
        ${(p.missing_apt || []).length ? `<p class="plwarn">Paquets manquants : ${esc(p.missing_apt.join(", "))}</p>` : ""}
        ${(p.actions || []).length ? `<div class="placts">${p.actions.map(a => `<button class="btn sm" type="button" data-cmd="${esc(a.id)}" data-confirm="${esc(a.confirm || "")}">${esc(a.label)}</button>`).join("")}</div>` : ""}
        ${form ? `<div class="zsec">Réglages</div><form><div class="plgrid">${form}</div><div class="zact"><button class="btn primary" type="submit">Enregistrer</button></div></form>` : ""}
        <details class="pllog"${logs.has(p.id) ? " open" : ""}><summary>Journal</summary><pre>…</pre></details>
        <div class="plfoot"><small>${esc([p.author && "par " + p.author, p.id, ...plRights(p)].filter(Boolean).join(" · "))}</small><button class="btn sm danger" type="button" data-a="uninstall">Désinstaller</button></div>
      </div></section>`;
  };
  $("#plugList").innerHTML = L.plugins.length ? plGroups(L, L.plugins).map(([label, items]) => (label ? `<h3 class="plgrp">${esc(label)}</h3>` : "") + items.map(card).join("")).join("") : '<div class="card"><p class="hint" style="margin:0">Aucun plugin installé</p></div>';
  $$("#plugList .zone").forEach(el => {
    const id = el.dataset.id;
    zFold(el, FOLDED.has(el.id));
    el.querySelectorAll("[data-a]").forEach(b => b.onclick = () => {
      const a = b.dataset.a;
      if (a === "uninstall" && !confirm("Désinstaller ce plugin ? Ses réglages et données sont effacés.")) return;
      plugCmd({ action: a, id });
    });
    el.querySelectorAll("[data-cmd]").forEach(b => b.onclick = () => { if (!b.dataset.confirm || confirm(b.dataset.confirm)) plugCmd({ action: "command", id, command: b.dataset.cmd }); });
    const f = el.querySelector("form");
    if (f) f.onsubmit = ev => { ev.preventDefault(); plugCmd({ action: "settings", id, values: Object.fromEntries(new FormData(f)) }); };
    const lg = el.querySelector("details.pllog"), showLog = async () => {
      if (!lg.open) return;
      try { lg.querySelector("pre").textContent = (await api(`/api/plugins/log?id=${encodeURIComponent(id)}`)).log || "—"; } catch (e) { lg.querySelector("pre").textContent = e.message; }
    };
    lg.ontoggle = showLog;
    showLog();
  });
  const offer = c => {                    // un plugin venu d'une archive peut être plus récent que le catalogue : le dire
    const v = inst[c.id], cmp = v === undefined ? null : verCmp(c.version, v), older = cmp !== null && cmp < 0, same = v === c.version || cmp === 0;
    const lab = v === undefined ? "Installer" : same ? "Réinstaller" : older ? `Revenir à ${c.version}` : `Mettre à jour (${v} → ${c.version})`;
    const notes = [v !== undefined && (older ? `Installé : ${v}, plus récent que le catalogue` : same && "Déjà installé"), (c.apt || []).length && "Installe aussi : " + c.apt.join(", ")].filter(Boolean);
    return `<div class="cat" title="${esc([c.description, ...plRights(c)].join("\n"))}">${plImg(c)}<div class="cinfo"><b>${esc(c.name)}<small>${esc(c.version)}</small></b><span>${esc(plShort(c.description))}</span>${notes.map(t => `<em>${esc(t)}</em>`).join("")}</div>
      <button class="btn sm${v === undefined || (!same && !older) ? " primary" : ""}" type="button" data-inst="${esc(c.id)}"${older ? ` data-down="${esc(v)}"` : ""}>${esc(lab)}</button></div>`;
  };
  $("#plugCat").innerHTML = plGroups(L, L.catalog).map(([label, items]) => (label ? `<h3 class="plgrp">${esc(label)}</h3>` : "") + items.map(offer).join("")).join("")
    || '<p class="hint">Aucun plugin fourni.</p>';
  $$("[data-inst]").forEach(b => b.onclick = () => {
    const down = b.dataset.down;
    if (down && !confirm(`La version installée (${down}) est plus récente que celle du catalogue. Revenir à l'ancienne ? Les réglages qu'elle ne connaît pas sont perdus.`)) return;
    plugCmd({ action: "install", id: b.dataset.inst, ...(down ? { downgrade: true } : {}) });
  });
  $("#plugUrlBox").hidden = !L.url_install; $("#plugUrlOff").hidden = !!L.url_install; $("#plugUrlOk").checked = !!L.url_install;
  const j = L.job;
  $("#plugJob").innerHTML = j ? `<div class="upbox${j.state === "error" ? " err" : j.state === "ok" ? " ok" : ""}">Dernière installation : ${esc(j.id || "")} · <b>${esc(j.state)}</b> ${esc(j.msg || "")}</div>` : "";
  if (j && j.state === "running") setTimeout(loadPlugins, 1500);
}
$("#plugUrlGo").onclick = () => { const u = $("#plugUrl").value.trim(); if (u) plugInspect(u); };

