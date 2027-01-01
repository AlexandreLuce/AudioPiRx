/* ---------- matrice */
const bandTxt = o => o.src === "off" ? "—" : !o.hp && !o.lp ? "pleine bande" : o.hp && o.lp ? `${hz(o.hp)} – ${hz(o.lp)}` : o.hp ? `au-dessus de ${hz(o.hp)}` : `sous ${hz(o.lp)}`;
function out(i) { const d = DSP, k = `out${i + 1}_`; return { zone: d[k + "zone"], src: d[k + "src"], hp: d[k + "hp"], lp: d[k + "lp"], gain: d[k + "gain_db"], delay: d[k + "delay_ms"], inv: d[k + "invert"], sub: d[k + "subsonic"], name: d[k + "name"] }; }
function renderMatrix() {
  const d = DSP, n = nch(), nz = d.zones;
  $$("#slope button").forEach(b => { b.classList.toggle("on", b.dataset.v === d.xo_slope); b.onclick = () => setDsp({ xo_slope: b.dataset.v }); });
  let h = `<tr><th></th>${Array.from({ length: nz }, (_, z) => `<th colspan="3" class="zh" style="border-color:${ZCOL[z]}">Zone ${z + 1}<br><span class="muted">${esc(SRC_LABEL[(ST?.engine?.zones || [])[z]?.source] || "")}</span></th>`).join("")}<th></th><th></th><th></th></tr>
    <tr><th style="text-align:left">Voie du DAC</th>${Array.from({ length: nz }, () => "<th>G</th><th>D</th><th>G+D</th>").join("")}<th>Bande</th><th>Gain · retard</th><th>Niveau</th></tr>`;
  const dl = ST?.engine?.dacl || [];
  for (let i = 0; i < n; i++) {
    const o = out(i);
    h += `<tr data-row="${i}" class="${SEL === i ? "sel" : ""}"><td class="lab"><b><i class="dot" style="background:${OCOL[i]}"></i> ${esc(o.name || chanLabel(i))}</b>${o.name && o.name !== chanLabel(i) ? `<small>${esc(chanLabel(i))}</small>` : ""}</td>`;
    for (let z = 1; z <= nz; z++) for (const s of ["L", "R", "M"]) {
      const on = o.src === s && o.zone === z;
      h += `<td><button class="cell ${on ? "on" : ""}" style="${on ? `background:${ZCOL[z - 1]}` : ""}" data-o="${i}" data-z="${z}" data-s="${s}" title="Zone ${z} ${s === "M" ? "G+D" : s === "L" ? "G" : "D"} → ${esc(chanLabel(i))}"></button></td>`;
    }
    h += `<td class="band">${bandTxt(o)}</td><td class="muted">${o.src === "off" ? "" : `${o.gain ? (o.gain > 0 ? "+" : "") + nf(o.gain) + " dB" : "0 dB"}${o.delay ? " · " + nf(o.delay, 2) + " ms" : ""}${o.inv ? " · inversée" : ""}`}</td>
      <td style="min-width:90px"><div class="meter"><i style="width:${Math.max(0, Math.min(100, ((dl[i] ? dl[i][0] : -120) + 60) / 60 * 100))}%"></i></div></td></tr>`;
  }
  $("#mx").innerHTML = h;
  $$("#mx .cell").forEach(b => b.onclick = ev => {
    ev.stopPropagation();
    const i = +b.dataset.o, o = out(i), on = o.src === b.dataset.s && o.zone === +b.dataset.z;
    SEL = i;
    setDsp(on ? { [`out${i + 1}_src`]: "off", preset: "" } : { [`out${i + 1}_src`]: b.dataset.s, [`out${i + 1}_zone`]: +b.dataset.z, preset: "" });
  });
  $$("#mx tr[data-row]").forEach(r => r.onclick = () => { SEL = +r.dataset.row; renderOut(); });
}

/* Éditeur d'une voie. Coupure partagée : changer le bord d'une voie change le bord égal des voies de la même entrée. */
const logF = (v, lo = 20, hi = 20000) => Math.round(lo * Math.pow(hi / lo, v / 1000)), unlogF = (f, lo = 20, hi = 20000) => Math.round(Math.log(f / lo) / Math.log(hi / lo) * 1000);
function setEdge(i, which, f) {
  const o = out(i), old = o[which], p = { [`out${i + 1}_${which}`]: f, preset: "" };
  if (old) for (let j = 0; j < nch(); j++) {
    if (j === i) continue;
    const b = out(j);
    if (b.src !== o.src || b.zone !== o.zone) continue;
    for (const w of ["hp", "lp"]) if (b[w] && Math.abs(b[w] - old) < 0.5) p[`out${j + 1}_${w}`] = f;
  }
  setDsp(p);
}
function renderEditor() {
  if (SEL >= nch()) SEL = 0;
  const i = SEL, o = out(i), k = `out${i + 1}_`;
  if (document.activeElement && document.activeElement.closest && document.activeElement.closest("#editor") && document.activeElement.type === "range") {
    $$("#editor .val").forEach(v => { const f = v.dataset.f; if (f) v.textContent = FMT[f](DSP[k + f]); });
    return;
  }
  $("#editor").innerHTML = `<h2 style="margin-top:16px"><i class="dot" style="background:${OCOL[i]}"></i> ${esc(chanLabel(i))}
      <input type="text" id="edName" aria-label="Nom de la voie" value="${esc(o.name)}" placeholder="nom (Tweeter G, Caisson…)" maxlength="24"></h2>
    ${o.src === "off" ? '<p class="hint">Voie muette : allumez un rond de la matrice pour l\'alimenter.</p>' : `<div class="ed">
      <div class="row"><label><input type="checkbox" id="edHp" ${o.hp ? "checked" : ""}> Passe-haut</label><input type="range" data-edge="hp" min="0" max="1000" value="${unlogF(o.hp || 80)}" ${o.hp ? "" : "disabled"}><span class="val" data-f="hp">${o.hp ? hz(o.hp) : "sans"}</span></div>
      <div class="row"><label><input type="checkbox" id="edLp" ${o.lp ? "checked" : ""}> Passe-bas</label><input type="range" data-edge="lp" min="0" max="1000" value="${unlogF(o.lp || 2500)}" ${o.lp ? "" : "disabled"}><span class="val" data-f="lp">${o.lp ? hz(o.lp) : "sans"}</span></div>
      <div class="row"><label>Gain</label><input type="range" aria-label="Gain, ${esc(chanLabel(i))}" data-k="gain_db" min="-24" max="12" step="0.5" value="${o.gain}"><span class="val" data-f="gain_db">${FMT.gain_db(o.gain)}</span></div>
      <div class="row"><label>Retard</label><input type="range" aria-label="Retard, ${esc(chanLabel(i))}" data-k="delay_ms" min="0" max="20" step="0.05" value="${o.delay}"><span class="val" data-f="delay_ms">${FMT.delay_ms(o.delay)}</span></div>
      <div class="row"><label>Subsonique</label><input type="range" aria-label="Subsonique, ${esc(chanLabel(i))}" data-k="subsonic" min="0" max="60" step="1" value="${o.sub}"><span class="val" data-f="subsonic">${FMT.subsonic(o.sub)}</span></div>
      <div class="row"><label>Polarité</label><label><input type="checkbox" id="edInv" ${o.inv ? "checked" : ""}> inversée</label></div></div>`}`;
  $("#edName").onchange = ev => setDsp({ [k + "name"]: ev.target.value });
  if (o.src === "off") return;
  $("#edHp").onchange = ev => setDsp({ [k + "hp"]: ev.target.checked ? 80 : 0, preset: "" });
  $("#edLp").onchange = ev => setDsp({ [k + "lp"]: ev.target.checked ? 2500 : 0, preset: "" });
  $$("#editor [data-edge]").forEach(r => r.oninput = () => setEdge(i, r.dataset.edge, logF(+r.value)));
  $$("#editor [data-k]").forEach(r => r.oninput = () => setDsp({ [k + r.dataset.k]: +r.value, preset: "" }));
  $("#edInv").onchange = ev => setDsp({ [k + "invert"]: ev.target.checked ? 1 : 0, preset: "" });
}
const FMT = { hp: v => v ? hz(v) : "sans", lp: v => v ? hz(v) : "sans", gain_db: v => (v > 0 ? "+" : "") + nf(v) + " dB",
  delay_ms: v => nf(v, 2) + " ms · " + nf(v * 34.3, 0) + " cm", subsonic: v => v ? v + " Hz" : "sans" };

