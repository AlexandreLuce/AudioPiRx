/* ---------- égaliseurs (plugins Égaliseur paramétrique et 10 bandes), appliqués aux zones choisies */
let clipN = null, clipT = -1e9;
function limRender() {                    // par zone : interrupteur et réduction du limiteur (protection d'un son traité comprise) ; « SATURE » quand la sortie écrête
  const zs = LV?.zones || [], t = performance.now(), b = $("#limGr");
  if (LV?.clips !== undefined) { if (clipN !== null && LV.clips > clipN) clipT = t; clipN = LV.clips; }
  const sat = t - clipT < 3000;
  b.hidden = !sat; b.textContent = "SATURE"; b.classList.toggle("sat", sat);
  for (let z = 1; z <= (DSP?.zones || 0); z++) {
    const el = $(`#mz${z} [data-lim]`), g = zs[z - 1]?.lim || 0;
    if (el) { const on = zs[z - 1]?.lim_on ?? !!DSP[`zone${z}_lim`]; el.hidden = g < .1; el.textContent = `${on ? "limiteur" : "protection"} −${nf(g, 1)} dB`;
      el.title = on ? "Réduction en cours du limiteur dans cette zone" : "Limiteur éteint : le son traité est retenu juste sous la pleine échelle"; }
  }
}
const PBANDS = [{ i: 1, name: "Graves", lo: 20, hi: 2000, side: true, color: "#fbbf24" }, { i: 2, name: "Bas-médium", lo: 40, hi: 8000, side: false, color: "#fb923c" },
  { i: 3, name: "Haut-médium", lo: 200, hi: 16000, side: false, color: "#2dd4bf" }, { i: 4, name: "Aigus", lo: 1000, hi: 20000, side: true, color: "#38bdf8" }];
const GEQF = ["31", "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"];
const GCOL = ["#f87171", "#fb923c", "#fbbf24", "#a3e635", "#34d399", "#2dd4bf", "#22d3ee", "#38bdf8", "#818cf8", "#c084fc"];
const KE = {};
const BLV = k => `<div class="vu bl" data-bl="${k}"><i class="m"></i><i class="h"></i></div>`;
$("#pbands").innerHTML = PBANDS.map(b => `<div class="pband" id="pb${b.i}" style="--c:${b.color}">
    <div class="bhead"><h3 title="${b.name}"><b>${b.i}</b>${b.name}</h3>
      <button class="led" type="button" role="switch" data-byp="${b.i}" title="Bande en service (ON) ou hors service (BYP, réglages gardés)"></button></div>
    ${b.side ? `<div class="shape" role="group" aria-label="Forme de la bande ${b.i}"><button type="button" data-shape="${b.i}" data-v="1">Plateau</button><button type="button" data-shape="${b.i}" data-v="0">Cloche</button></div>`
             : `<div class="shape"><span>Cloche</span></div>`}
    <div class="kn"><div class="lvrow"><div data-ke="b${b.i}_gain"></div>${BLV("p" + b.i)}</div><div class="sub-k"><div data-ke="b${b.i}_freq"></div><div data-ke="b${b.i}_q"></div></div></div>
    <button class="kill" type="button" data-kill="${b.i}" aria-pressed="false" title="Coupe la bande ; ses réglages sont gardés">Kill</button></div>`).join("")
  + `<div class="pband out" style="--c:#e2e8f0"><div class="bhead"><h3 style="justify-content:center">Sortie</h3></div><div data-ke="gain"></div></div>`;
$("#gbands").innerHTML = GEQF.map((f, i) => `<div class="gfd" style="--c:${GCOL[i]}"><h3>${f}</h3><div class="lvrow"><div data-ke="geq_${i + 1}"></div>${BLV("g" + (i + 1))}</div></div>`).join("");
/* Niveau du son par bande : mesuré par le moteur à la sortie des traitements d'une zone (relevé : pbands, bands, et
 * bands_zone, la première zone aux traitements en service qui joue), seulement si une carte d'égaliseur est ouverte
 * (?bands=1). Montée immédiate, retombée de 30 dB/s, repère de crête gardé 1,5 s, comme AudioPiTx. */
const BL_MIN = -66, BL_MAX = -6;           // dBFS, valeur efficace d'une octave
const BLS = [["pbands", "p", 4], ["bands", "g", 10]].flatMap(([k, c, n]) => Array.from({ length: n }, (_, i) => ({ k, i, el: $(`[data-bl="${c}${i + 1}"]`), v: BL_MIN, h: BL_MIN, ht: 0 })));
const bandsShown = () => !$("#tab-mix").hidden && ["#peqCard", "#geqCard"].some(id => !$(id).hidden && !$(id).classList.contains("folded"));
let blOn = false, blT = 0, blZone = -1;
function bandsRun() {
  const z = LV?.bands_zone || 0;
  if (z !== blZone) {
    blZone = z;
    const t = "Niveau du son autour de cette bande, à la sortie des traitements" + (z ? ` de la zone ${z}` : "") + " (première zone aux traitements en service qui joue)";
    for (const b of BLS) b.el.title = t;
  }
  if (!blOn) { blOn = true; blT = performance.now(); requestAnimationFrame(bandsDraw); }
}
function bandsDraw(t) {
  const live = performance.now() - LVT < 1500, fall = clamp((t - blT) / 1000, 0, .25) * 30;    // moteur ou page muets : tout retombe
  let busy = false;
  blT = t;
  for (const b of BLS) {
    const v = Math.max(BL_MIN, (live && LV?.[b.k]?.[b.i]) ?? BL_MIN);
    b.v = v > b.v ? v : Math.max(v, b.v - fall);
    if (b.v >= b.h || t - b.ht > 1500) { b.h = b.v; b.ht = t; }
    const p = x => clamp((x - BL_MIN) / (BL_MAX - BL_MIN), 0, 1) * 100;
    b.el.firstElementChild.style.height = (100 - p(b.v)).toFixed(1) + "%";
    b.el.lastElementChild.style.bottom = `calc(${p(b.h).toFixed(1)}% - 1px)`;
    b.el.lastElementChild.style.opacity = b.h > BL_MIN + 1 ? 1 : 0;
    busy = busy || b.h > BL_MIN;
  }
  blOn = busy && bandsShown();             // silence : plus rien à dessiner jusqu'au prochain relevé
  if (blOn) requestAnimationFrame(bandsDraw);
}
const keHost = k => document.querySelector(`[data-ke="${k}"]`);
for (const b of PBANDS) {
  KE[`b${b.i}_gain`] = Knob(keHost(`b${b.i}_gain`), { label: "Gain", aria: `Gain, ${b.name}`, min: -12, max: 12, step: .5, def: 0, bip: true, fmt: fmtDb, change: v => setEq({ [`b${b.i}_gain`]: v }) });
  KE[`b${b.i}_freq`] = Knob(keHost(`b${b.i}_freq`), { label: "Fréq.", aria: `Fréquence, ${b.name}`, small: true, log: true, min: b.lo, max: b.hi, def: [100, 400, 2500, 8000][b.i - 1], snap: snapHz, fmt: fmtHz, change: v => setEq({ [`b${b.i}_freq`]: v }) });
  KE[`b${b.i}_q`] = Knob(keHost(`b${b.i}_q`), { label: "Q", aria: `Largeur (Q), ${b.name}`, small: true, log: true, min: .3, max: 5, def: b.side ? .71 : 1, snap: snapQ, fmt: v => [nf(v, 2), ""], change: v => setEq({ [`b${b.i}_q`]: v }) });
}
KE.gain = Knob(keHost("gain"), { label: "Gain de sortie", min: -24, max: 12, step: .5, def: 0, bip: true, fmt: fmtDb, change: v => setEq({ gain: v }) });
for (let i = 1; i <= 10; i++)
  KE[`geq_${i}`] = Fader(keHost(`geq_${i}`), { small: true, label: "", aria: `10 bandes : ${GEQF[i - 1]} Hz`, min: -12, max: 12, step: .5, def: 0, fill0: 0, fmt: fmtDb, change: v => setEq({ [`geq_${i}`]: v }) });
$$("[data-byp]").forEach(b => b.onclick = () => setEq({ [`b${b.dataset.byp}_byp`]: EQV[`b${b.dataset.byp}_byp`] ? 0 : 1 }));
$$("[data-kill]").forEach(b => b.onclick = () => setEq({ [`b${b.dataset.kill}_kill`]: EQV[`b${b.dataset.kill}_kill`] ? 0 : 1 }));
$$("[data-shape]").forEach(b => b.onclick = () => setEq({ [`b${b.dataset.shape}_shelf`]: +b.dataset.v }));
$("#peqByp").onclick = () => setEq({ bypass: EQV.bypass ? 0 : 1 });
$("#geqByp").onclick = () => setEq({ geq_bypass: EQV.geq_bypass ? 0 : 1 });
