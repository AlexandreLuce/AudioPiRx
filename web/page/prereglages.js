/* réglages par défaut d'une carte : deux appuis en moins de 3 s (le premier arme le bouton) */
const RST = {
  filter: () => ({ flt_type: 0, flt_slope: 0, flt_freq: 1000, flt_res: 25, flt_gain: 0, flt_kill: 0, flt2_type: 1, flt2_slope: 0, flt2_freq: 150, flt2_res: 25, flt2_gain: 0, flt2_kill: 0 }),
  delay: () => ({ dly_mode: 0, dly_time: 350, dly_fb: 35, dly_mix: 30, dly_tone: 4500, dly_low: 80, dly_drive: 20, dly_mod: 20 }),
  siren: () => ({ sir_wave: 2, sir_pitch: 600, sir_lfo: 1, sir_rate: 4, sir_depth: 5, sir_sweep: -12, sir_attack: 5, sir_release: 600, sir_tone: 6000, sir_level: -18 }),
  mixer: () => ({ mix_a_level: 0, mix_b_level: 0, mix_c_level: 0, mix_sir_level: 0, mix_a_flt: 0, mix_a_dly: 0, mix_a_echo: 0, mix_a_rev: 0, mix_b_flt: 0, mix_b_dly: 0, mix_b_echo: 0, mix_b_rev: 0, mix_c_flt: 0, mix_c_dly: 0, mix_c_echo: 0, mix_c_rev: 0, mix_sir_flt: 0, mix_sir_dly: 0, mix_sir_echo: 50, mix_sir_rev: 30, mix_flt_ret: 0, mix_dly_ret: 0, mix_echo_ret: 0, mix_rev_ret: 0, mix_a_mute: 0, mix_b_mute: 0, mix_c_mute: 0, mix_sir_mute: 0, mix_flt_mute: 0, mix_dly_mute: 0, mix_echo_mute: 0, mix_rev_mute: 0 }),
  echo: () => ({ echo_level: 20, echo_time: 350, echo_fb: 30, echo_tone: 6000, echo_ping: 0, rev_level: 25, rev_size: 60, rev_time: 2, rev_damp: 40, rev_pre: 20 }),
  eq10: () => Object.fromEntries(GEQF.map((_, i) => ["geq_" + (i + 1), 0])),
  peq: () => { const p = { gain: 0 }; for (let i = 1; i <= 4; i++) Object.assign(p, { [`b${i}_gain`]: 0, [`b${i}_kill`]: 0, [`b${i}_byp`]: 0 }); return p; },
};
$$("[data-rst]").forEach(b => {
  let t = 0;
  const arm = on => { clearTimeout(t); b.classList.toggle("arm", on); if (on) t = setTimeout(() => arm(false), 3000); };
  b.onclick = () => { if (!b.classList.contains("arm")) return arm(true); arm(false); setEq(RST[b.dataset.rst]()); };
});
/* Préréglages gardés par chaque plugin (écho et réverbération : 5 ; égaliseurs et filtre : 3), lus dans son statut
 * (/api/console : preset, p1…pN noms, p1d…pNd descriptions) ; Rec puis un numéro : y ranger les réglages en cours.
 * Un seul groupe armé à la fois ; sans choix en 8 s, ou Échap : annulé. */
const PRE = {};
const preGroup = pid => $(`.hpre[data-plug="${pid}"]`);
function presetRender(pid) {
  const g = preGroup(pid), st = PRE[pid] || (PRE[pid] = { arm: false, t: 0, d: null, on: false });
  if (!g) return;
  const btns = [...g.querySelectorAll("[data-n]")], d = st.d, off = !st.on ? "Plugin arrêté" : !d ? "Plugin à mettre à jour pour avoir les préréglages" : "";
  const pr = i => d && d["p" + i] ? { name: d["p" + i], desc: d["p" + i + "d"] || "" } : null;
  btns.forEach(b => {
    const i = +b.dataset.n, p = pr(i);
    b.disabled = !!off;
    b.setAttribute("aria-current", !!d && d.preset === i);
    b.title = off || (st.arm ? `Enregistrer les réglages en cours dans le préréglage ${i}` + (p ? ` (remplace « ${p.name} »)` : "") : p ? `${i}. ${p.name} : ${p.desc}` : `Préréglage ${i}`);
  });
  g.querySelector(".prerec").disabled = !!off;
  g.querySelector(".prerec").setAttribute("aria-pressed", st.arm);
  g.classList.toggle("arm", st.arm);
  const name = $(`[data-pname="${pid}"]`), cur = d && d.preset ? pr(d.preset) : null;
  if (name) { name.textContent = st.arm ? "choisir le numéro…" : off ? "" : cur ? `${d.preset}. ${cur.name}` : "réglage modifié"; name.classList.toggle("arm", st.arm); name.title = cur ? cur.desc : ""; }
}
function presetArm(pid, on) {
  if (on) for (const k in PRE) if (k !== pid && PRE[k].arm) presetArm(k, false);
  const st = PRE[pid];
  st.arm = on;
  clearTimeout(st.t);
  if (on) st.t = setTimeout(() => presetArm(pid, false), 8000);
  presetRender(pid);
}
document.addEventListener("keydown", e => { if (e.key === "Escape") for (const k in PRE) if (PRE[k].arm) presetArm(k, false); });
$$(".hpre[data-plug]").forEach(g => {
  const pid = g.dataset.plug;
  presetRender(pid);
  g.querySelector(".prerec").onclick = () => presetArm(pid, !PRE[pid].arm);
  g.querySelectorAll("[data-n]").forEach(b => b.onclick = async () => {
    const cmd = (PRE[pid].arm ? "save" : "preset") + b.dataset.n;
    if (PRE[pid].arm) presetArm(pid, false);
    try { await api("/api/plugins", { action: "command", id: pid, command: cmd }); } catch (e) { alert(e.message); }
    setTimeout(pollEq, 400);
  });
});
const eqTx = Sender("/api/eq", 40, r => { EQV = r; renderEq(); });
function setEq(p) { Object.assign(EQV, p); eqTx.send(p); renderEq(); }
function renderEq() {
  if (!EQV) return;
  for (const k in KE) if (EQV[k] !== undefined) KE[k].set(EQV[k]);
  for (const b of PBANDS) {
    const byp = !!EQV[`b${b.i}_byp`], kill = !!EQV[`b${b.i}_kill`], sh = !!EQV[`b${b.i}_shelf`], c = $("#pb" + b.i), led = c.querySelector(".led");
    led.setAttribute("aria-checked", !byp); led.textContent = byp ? "BYP" : "ON";
    c.classList.toggle("off", byp); c.classList.toggle("killed", kill);
    c.querySelector(".kill").setAttribute("aria-pressed", kill);
    c.querySelectorAll("[data-shape]").forEach(x => x.setAttribute("aria-pressed", +x.dataset.v === +sh));
    if (b.side) KE[`b${b.i}_q`].range(.3, sh ? 2 : 5);
  }
  drawPeq();
  $("#peqCard").classList.toggle("byp", !!EQV.bypass); $("#geqCard").classList.toggle("byp", !!EQV.geq_bypass);
  $("#peqByp").setAttribute("aria-checked", !!EQV.bypass); $("#geqByp").setAttribute("aria-checked", !!EQV.geq_bypass);
  const zl = DSP ? Array.from({ length: DSP.zones }, (_, i) => i + 1).filter(z => DSP[`zone${z}_eq`]) : [];
  const where = !zl.length ? "aucune zone" : (zl.length > 1 ? "zones " : "zone ") + zl.join(", ");
  $("#sirWarn").hidden = !!zl.length;
  for (const id of ["#peqSt", "#geqSt", "#fltSt", "#sirSt", "#synSt", "#tbSt", "#t8St", "#smpSt", "#dlySt", "#fxSt", "#mxrSt"]) { $(id).textContent = where; $(id).className = "b " + (zl.length ? "bok" : "bmut"); }
  if (EQV.flt_type !== undefined) renderFx();
}
cardDeco($("#peqCard")); cardDeco($("#geqCard")); for (const id of ["#fltCard", "#sirCard", "#synCard", "#tbCard", "#t8Card", "#smpCard", "#dlyCard", "#fxCard", "#mxrCard"]) cardDeco($(id));

