/* ---------- envoi des réglages : le premier part tout de suite, les suivants au rythme des réponses (un seul envoi à la
 * fois ; les gestes faits entre-temps partent ensemble) : le son suit le bouton pendant qu'on le tourne */
function Sender(path, gap, done) {
  const S = { pend: {}, seq: 0, run: false };
  let errT = -1e9;
  async function loop() {
    S.run = true;
    while (Object.keys(S.pend).length) {
      const p = S.pend, t = performance.now();
      S.pend = {};
      try { const r = await api(path, p); done(Object.assign(r, S.pend)); }        // gestes pas encore partis : gardés à l'écran
      catch (e) { if (performance.now() - errT > 3000) toast("Réglage refusé", e.message, "err"); errT = performance.now(); }
      const w = gap - (performance.now() - t);
      if (w > 0) await new Promise(ok => setTimeout(ok, w));
    }
    S.run = false;
  }
  S.send = p => { Object.assign(S.pend, p); S.seq++; if (!S.run) loop(); };
  return S;
}
const dspTx = Sender("/api/dsp", 40, r => { DSP = r; renderOut(); renderMix(); });
function setDsp(patch) { Object.assign(DSP, patch); dspTx.send(patch); renderOut(); renderMix(); }

/* ---------- modèles */
function outsPatch(list, extra) {      // list : [{zone, src, hp, lp, name}] par voie du DAC
  const p = Object.assign({ zones: 1 }, extra);
  for (let i = 0; i < NOUT; i++) {
    const o = list[i] || { src: "off" };
    Object.assign(p, { [`out${i + 1}_zone`]: o.zone || 1, [`out${i + 1}_src`]: o.src, [`out${i + 1}_hp`]: o.hp || 0, [`out${i + 1}_lp`]: o.lp || 0,
      [`out${i + 1}_gain_db`]: 0, [`out${i + 1}_delay_ms`]: 0, [`out${i + 1}_invert`]: 0, [`out${i + 1}_subsonic`]: o.sub || 0, [`out${i + 1}_name`]: o.name || "" });
  }
  return p;
}
function presets() {
  const n = nch(), si = subIndex(), P = [];
  const ways = (k, f) => {                       // stéréo k voies : la paire j porte la voie j (G, D)
    const names = { 2: ["Grave", "Aigu"], 3: ["Grave", "Médium", "Aigu"], 4: ["Grave", "Bas-médium", "Haut-médium", "Aigu"] }[k], l = [];
    for (let j = 0; j < k; j++) for (const [s, c] of [["L", "G"], ["R", "D"]])
      l.push({ src: s, hp: j ? f[j - 1] : 0, lp: j < k - 1 ? f[j] : 0, name: `${names[j]} ${c}` });
    return l;
  };
  P.push(["stereo", "Stéréo", "G et D", [{ src: "L", name: "Gauche" }, { src: "R", name: "Droite" }]]);
  P.push(["mono", "Mono", "(G + D) / 2 partout", Array.from({ length: Math.min(n, 2) }, () => ({ src: "M", name: "Mono" }))]);
  P.push(["mono2", "Mono 2 voies", "grave / aigu à 120 Hz", [{ src: "M", lp: 120, name: "Grave" }, { src: "M", hp: 120, name: "Aigu" }]]);
  if (n >= 3) {
    const l = [{ src: "L", hp: 80, name: "Gauche" }, { src: "R", hp: 80, name: "Droite" }];
    l[si] = { src: "M", lp: 80, name: "Sub", sub: 20 };
    P.push(["2.1", "2.1", "G, D et Sub à 80 Hz", l]);
  }
  if (n >= 4) P.push(["st2", "Stéréo 2 voies", "actif, coupure 2,5 kHz", ways(2, [2500])]);
  if (n >= 6) P.push(["st3", "Stéréo 3 voies", "400 Hz · 3 kHz", ways(3, [400, 3000])]);
  if (n >= 8) P.push(["st4", "Stéréo 2 × 4 voies", "120 Hz · 800 Hz · 5 kHz", ways(4, [120, 800, 5000])]);
  for (let z = 2; z <= Math.min(NZ, n >> 1); z++) {
    const l = [];
    for (let k = 1; k <= z; k++) l.push({ zone: k, src: "L", name: `Zone ${k} G` }, { zone: k, src: "R", name: `Zone ${k} D` });
    P.push([`z${z}`, `${z} zones stéréo`, `${z} sources à la fois, une paire chacune`, l, { zones: z }]);
  }
  return P;
}
function renderPresets() {
  const P = presets();
  $("#hwPill").textContent = `${nch()} voies`;
  $("#presets").innerHTML = P.map(([id, t, sub]) => `<button class="btn ${DSP.preset === id ? "pri" : ""}" data-p="${id}">${t}<small>${sub}</small></button>`).join("");
  $$("#presets [data-p]").forEach(b => b.onclick = () => {
    const p = P.find(x => x[0] === b.dataset.p);
    if (!confirm(`Remplacer la matrice par le modèle « ${p[1]} » ?`)) return;
    SEL = 0; setDsp(outsPatch(p[3], Object.assign({ preset: p[0] }, p[4] || {})));
  });
}

