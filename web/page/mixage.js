/* ---------- mixage (plugin) : quatre voies (sources A, B et C de la zone, sirène), leurs départs vers les effets, un retour par effet */
const MXR_OFF = -40, MXR_MAX = 6;                       // fader tout en bas : fermé
const MXR_CH = [
  { id: "a", name: "Source A", of: "de la source A", c: "#2dd4bf" },
  { id: "b", name: "Source B", of: "de la source B", c: "#38bdf8" },
  { id: "c", name: "Source C", of: "de la source C", c: "#a3e635" },
  { id: "sir", name: "Instruments", of: "des instruments", c: "#fb7185" },
];
// Plugins entendus par la voie des instruments (« sir » : le nom d'origine de ses réglages) : en ajouter un ici
const MXR_INS = [() => EQV.sir_on, () => SYN.on, () => TBC.on, () => T8.on];
const MXR_FX = [
  { id: "flt", name: "Filtre", to: "le filtre résonant", of: "du filtre résonant", c: "#f472b6", plug: "Filtre résonant" },
  { id: "dly", name: "Délai", to: "le délai", of: "du délai", c: "#fbbf24", plug: "Délai analogique" },
  { id: "echo", name: "Écho", to: "l'écho", of: "de l'écho", c: "#a78bfa", plug: "Écho et réverbération" },
  { id: "rev", name: "Réverb", to: "la réverbération", of: "de la réverbération", c: "#22d3ee", plug: "Écho et réverbération" },
];
// Effet : plugin activé, en service (sorti de son bypass), et ce qui le met en service ou en bypass
const MXR_ST = {
  flt: [() => EQV.flt_on, () => EQV.flt_on && !(EQV.flt_bypass && EQV.flt2_bypass), on => on ? { flt_bypass: 0 } : { flt_bypass: 1, flt2_bypass: 1 }],
  dly: [() => EQV.dly_on, () => EQV.dly_on && !EQV.dly_bypass, on => ({ dly_bypass: on ? 0 : 1 })],
  echo: [() => EQV.fx_on, () => EQV.fx_on && !EQV.fx_bypass, on => ({ fx_bypass: on ? 0 : 1 })],
};
MXR_ST.rev = MXR_ST.echo;                               // l'écho et la réverbération ont le même bypass
// Course d'une table : 0 dB aux quatre cinquièmes, de plus en plus serrée vers le bas
const MXR_TAPER = Array.from({ length: MXR_MAX - MXR_OFF + 1 }, (_, i) => [MXR_OFF + i, Math.pow(i / (MXR_MAX - MXR_OFF), 1.6)]);
const MXR_VU = [];                                      // vumètres, dans l'ordre du relevé du moteur : voies puis retours
let MXR_ZONE_COUNT = -1;
{
  const mute = (k, aria) => `<button class="kill" type="button" data-mxr="${k}" aria-pressed="false" aria-label="${esc(aria)}">Couper</button>`;
  const fader = k => `<div class="mfad"><div data-ke="${k}"></div><div class="vus">${vuHtml(1)}</div></div>`;
  $("#mxrCh").innerHTML = MXR_CH.map(c => `<div class="mst" id="mst-${c.id}" style="--c:${c.c}">
      <div class="msth"><h3>${c.name}</h3><small class="mnote" hidden></small></div>
      <div class="mstb"><div class="msnd" role="group" aria-label="${esc(`Départs ${c.of}`)}">${MXR_FX.map(e => `<div data-ke="mix_${c.id}_${e.id}" style="--c:${e.c}"></div>`).join("")}</div>${fader(`mix_${c.id}_level`)}</div>
      ${mute(`mix_${c.id}_mute`, `Couper la voie ${c.of}`)}</div>`).join("");
  $("#mxrRet").innerHTML = MXR_FX.map(e => `<div class="mst" id="mst-${e.id}" style="--c:${e.c}">
      <div class="msth"><h3>${e.name}</h3><button class="led" type="button" role="switch" data-mxrfx="${e.id}"></button></div>
      <div class="mstb">${fader(`mix_${e.id}_ret`)}</div><small class="mnote" hidden></small>
      ${mute(`mix_${e.id}_mute`, `Couper le retour ${e.of}`)}</div>`).join("");
  const db = (k, aria) => {
    KE[k] = Fader(keHost(k), { small: true, aria, min: MXR_OFF, max: MXR_MAX, step: .5, def: 0, taper: MXR_TAPER, marks: [6, 0, -6, -12, -24, MXR_OFF],
      markFmt: m => m === MXR_OFF ? "−∞" : m > 0 ? "+" + m : String(m).replace("-", "−"), fmt: v => v <= MXR_OFF ? ["−∞", "dB"] : fmtDb(v), change: v => setEq({ [k]: v }) });
    MXR_VU.push(keHost(k).parentElement.querySelector(".vu"));
  };
  for (const c of MXR_CH) {
    db(`mix_${c.id}_level`, `Niveau ${c.of} dans le mixage`);
    for (const e of MXR_FX)
      FXK(`mix_${c.id}_${e.id}`, { label: e.name, aria: `Départ ${c.of} vers ${e.to}`, small: true, min: 0, max: 100, step: 1, def: c.id === "sir" ? { echo: 50, rev: 30 }[e.id] || 0 : 0, fmt: fmtPct });
  }
  for (const e of MXR_FX) db(`mix_${e.id}_ret`, `Retour ${e.of}`);
  $$("[data-mxr]").forEach(b => b.onclick = () => setEq({ [b.dataset.mxr]: EQV[b.dataset.mxr] ? 0 : 1 }));
  $$("[data-mxrfx]").forEach(b => b.onclick = () => { const st = MXR_ST[b.dataset.mxrfx]; setEq(st[2](!st[1]())); });
  $("#mxrByp").onclick = () => setEq({ mix_bypass: EQV.mix_bypass ? 0 : 1 });
  $("#mxrRoute").onclick = e => {          // le routage se règle dans le plugin : sa carte, relue à l'ouverture de l'onglet
    e.preventDefault();
    showTab("plugins");
    let n = 20;
    (function open() { if ($("#pl-mixer")) go("pl-mixer"); else if (n--) setTimeout(open, 150); })();
  };
}
function mxrMeters(zs) {                   // le plus fort de toutes les zones où le mixage est en service
  const zone = Number(EQV.mix_zone) || 0;
  const scope = zone > 0 && zone <= zs.length ? [zs[zone - 1]] : zs;
  const ms = scope.map(z => z.mixer).filter(Array.isArray);
  MXR_VU.forEach((el, i) => vuSet(el, Math.max(-120, ...ms.map(m => m[i] ?? -120))));
}
function mxrZoneButtons() {
  const n = Math.max(1, Math.min(NZ, Number(DSP?.zones) || 1)), root = $("#mxrZones");
  if (n !== MXR_ZONE_COUNT) {
    MXR_ZONE_COUNT = n;
    root.innerHTML = [["0", "Toutes"], ...Array.from({ length: n }, (_, i) => [String(i + 1), String(i + 1)])]
      .map(([id, label]) => `<button type="button" data-mxzone="${id}" aria-label="${id === "0" ? "Toutes les zones" : "Zone " + id}" aria-pressed="false" title="${id === "0" ? "Toutes les zones" : "Zone " + id}">${label}</button>`).join("");
    root.querySelectorAll("[data-mxzone]").forEach(b => b.onclick = () => setEq({ mix_zone: Number(b.dataset.mxzone) }));
  }
  let zone = Number(EQV.mix_zone) || 0;
  if (zone > n) {
    zone = 0;
    setEq({ mix_zone: zone });
  }
  root.querySelectorAll("[data-mxzone]").forEach(b => {
    const active = Number(b.dataset.mxzone) === zone;
    b.setAttribute("aria-pressed", String(active));
    b.setAttribute("aria-current", String(active));
  });
}
function mxrRouting() {                    // routage en service, en clair
  const pre = MXR_CH.filter(c => EQV[`mix_${c.id}_pre`]), out = [];
  const zone = Number(EQV.mix_zone) || 0;
  out.push(zone && zone <= (Number(DSP?.zones) || 1) ? `Zone ${zone}` : "Toutes les zones");
  out.push(pre.length === MXR_CH.length ? "Départs avant les faders" : pre.length ? `Départs avant le fader : ${pre.map(c => c.name.toLowerCase().replace(/ [abc]$/, x => x.toUpperCase())).join(", ")}` : "Départs après les faders");
  if (EQV.mix_flt_pos) out.push(EQV.mix_flt_pos === 1 ? "filtre en série sur le son de la zone" : "filtre en série sur les instruments");
  MXR_FX.forEach((a, i) => MXR_FX.slice(i + 1).forEach(b => { if (EQV[`mix_${a.id}_${b.id}`] && !(a.id === "flt" && EQV.mix_flt_pos)) out.push(`retour ${a.of} dans ${b.to}`); }));
  return out.join(" · ");
}
function mxrRender() {
  const c = $("#mxrCard"), on = !!EQV.mix_on && !EQV.mix_bypass;
  mxrZoneButtons();
  c.classList.toggle("byp", !!EQV.mix_bypass);
  $("#mxrByp").setAttribute("aria-checked", !!EQV.mix_bypass);
  for (const k of ["dly_mix", "echo_level", "rev_level"]) {        // cartes des effets : réglages que le mixage remplace
    keHost(k).classList.toggle("bymix", on);
    keHost(k).title = on ? "Mixage en service : ce réglage est remplacé par ses départs et ses retours" : "";
  }
  if (!EQV.mix_on) return;
  const note = (el, txt) => { const n = el.querySelector(".mnote"); n.hidden = !txt; n.textContent = txt; };
  c.querySelectorAll("[data-mxr]").forEach(b => b.setAttribute("aria-pressed", !!EQV[b.dataset.mxr]));
  const heard = MXR_INS.some(f => f());
  $("#mst-sir").classList.toggle("off", !heard);
  note($("#mst-sir"), heard ? "" : "aucun plugin activé");
  for (const e of MXR_FX) {
    const el = $("#mst-" + e.id), led = el.querySelector(".led"), [has, run] = MXR_ST[e.id].slice(0, 2).map(f => !!f()), ser = e.id === "flt" && !!EQV.mix_flt_pos;
    el.classList.toggle("off", !run);
    el.classList.toggle("ser", ser);
    led.disabled = !has;
    led.setAttribute("aria-checked", run);
    led.textContent = !has ? "—" : run ? "ON" : "BYP";
    led.title = !has ? `Plugin « ${e.plug} » arrêté` : run ? "En service ; un appui : bypass" : "En bypass, l'effet reste muet ; un appui : en service";
    led.setAttribute("aria-label", `Mise en service ${e.of}`);
    note(el, ser ? (EQV.mix_flt_pos === 1 ? "en série sur la zone" : "en série sur les instruments") : "");
    for (const ch of MXR_CH) keHost(`mix_${ch.id}_${e.id}`).classList.toggle("off", !run || ser);
  }
  $("#mxrInfo").textContent = mxrRouting();
}

function renderFx() {
  const press = (box, k, v) => box.querySelectorAll(`[data-${k}]`).forEach(b => b.setAttribute("aria-pressed", +b.dataset[k] === v));
  $("#fltCard").classList.toggle("byp", !!EQV.flt_bypass && !!EQV.flt2_bypass);
  for (const u of FU) {
    const box = $(`.fu[data-fu="${u.n}"]`), v = k => EQV[u.p + k];
    box.classList.toggle("off", !!v("bypass"));
    box.querySelector("[data-fbyp]").setAttribute("aria-checked", !!v("bypass"));
    box.querySelector("[data-fkill]").setAttribute("aria-pressed", !!v("kill"));
    press(box, "ftype", v("type") | 0); press(box, "fslope", v("slope") ? 1 : 0);
  }
  press($("#sirCard"), "swave", EQV.sir_wave | 0); press($("#sirCard"), "slfo", EQV.sir_lfo | 0); sirCurve(); chipDraw();
  $("#dlyCard").classList.toggle("byp", !!EQV.dly_bypass); $("#dlyByp").setAttribute("aria-checked", !!EQV.dly_bypass);
  press($("#dlyCard"), "dmode", EQV.dly_mode ? 1 : 0);
  $("#fxCard").classList.toggle("byp", !!EQV.fx_bypass); $("#fxByp").setAttribute("aria-checked", !!EQV.fx_bypass);
  press($("#fxCard"), "eping", EQV.echo_ping ? 1 : 0);
  mxrRender();
  if (!$("#fltCard").hidden) drawFlt();
  if (!$("#dlyCard").hidden) drawDly();
  if ($("#fxCard").hidden || !fresh("fx", [XW, fxSpan && 1, keysOf("fx_", "echo_", "rev_")])) return;
  drawFx();
  const bpm = Math.round(60000 / EQV.echo_time);
  $("#fxInfo").textContent = EQV.echo_level > 0 && bpm >= 30 && bpm <= 300 ? `${bpm} BPM` : "";
}

