/* ---------- zones activées : 1 à 4, chacune avec sa couleur, ses voies du DAC et sa source */
function renderZoneCount() {
  const d = DSP, nz = d.zones, zs = ST.engine?.zones || [];
  $("#zCount").innerHTML = Array.from({ length: NZ }, (_, i) => `<button type="button" role="radio" aria-checked="${nz === i + 1}" data-nz="${i + 1}">
    <span class="zdots">${Array.from({ length: i + 1 }, (_, j) => `<i style="background:${ZCOL[j]}"></i>`).join("")}</span><b>${i + 1}</b> zone${i ? "s" : ""}</button>`).join("");
  $$("#zCount [data-nz]").forEach(b => b.onclick = () => { if (+b.dataset.nz !== DSP.zones) setDsp({ zones: +b.dataset.nz, preset: "" }); });
  $("#zList").innerHTML = Array.from({ length: nz }, (_, i) => {
    const z = i + 1, zi = zs[i] || {}, outs = Array.from({ length: nch() }, (_, o) => o).filter(o => d[`out${o + 1}_zone`] === z && d[`out${o + 1}_src`] !== "off");
    const src = [zi.source, zi.mix, zi.mix2].filter(Boolean).map(x => SRC_LABEL[x] || x).join(" + ") || (d[`zone${z}_source`] === "auto" ? "auto · silence" : (SRC_LABEL[d[`zone${z}_source`]] || "") + " · en attente");
    return `<div class="zitem" style="--z:${ZCOL[i]}"><b>Zone ${z}</b><span>${esc(src)}</span>
      <small class="${outs.length ? "" : "warn"}">${outs.length ? outs.map(o => esc(d[`out${o + 1}_name`] || chanLabel(o))).join(" · ") : "aucune voie : à relier dans la matrice"}</small></div>`;
  }).join("");
}
