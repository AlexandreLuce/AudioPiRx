/* ---------- MPK mini : programme Synthé, Sirène, Bass33 + Beat88 ou Sampler appelé depuis la carte ----------
 * Données du plugin Surface de contrôle MIDI (/api/console) : mpk_prog, programme choisi ; mpk_main, le principal ;
 * mpk_synth, mpk_siren, mpk_acid et mpk_sampler, leur emplacement (négatif : pas encore écrit, il le serait là ; 0 : plus de place).
 * Bouton caché sans MPK mini. */
const MPK = {d: null}, MPK_NAMES = {synth: "Synthé", siren: "Sirène", acid: "Bass33 + Beat88", sampler: "Sampler"};
/* Bouton d'une carte : at, son emplacement ; by, joué par « Jouer avec » (mpk_play), qui passe devant le programme choisi ;
 * soft, le Sampler tant qu'il n'est pas dans le MPK mini : son bouton lance « Jouer avec » et n'écrit rien. */
function mpkOf(b) {
  const k = b.dataset.mpk, d = MPK.d || {}, at = d["mpk_" + k], by = d.mpk_play === k;
  return {k, at, by, on: by || !d.mpk_play && at > 0 && at === d.mpk_prog, soft: k === "sampler" && at <= 0};
}
function mpkRender(p) {
  const d = p && p.status && p.status.data;
  MPK.d = d && d.mpk_prog ? d : null;
  $$("[data-mpk]").forEach(b => {
    const {k, at, on, soft, by} = mpkOf(b);
    b.hidden = !at && !soft;
    b.setAttribute("aria-pressed", on);
    b.title = b.hidden ? "" : by ? `Le MPK mini joue ${MPK_NAMES[k]} par « Jouer avec » ; appuyer pour revenir à ses associations`
      : soft ? `Jouer ${MPK_NAMES[k]} avec le MPK mini, sans rien y écrire`
      : on ? `Le MPK mini est sur son programme ${MPK_NAMES[k]} (${at}) ; appuyer pour revenir au programme principal (${MPK.d.mpk_main})`
      : at > 0 ? `Appeler le programme ${MPK_NAMES[k]} (${at}) sur le MPK mini` : `Écrire le programme ${MPK_NAMES[k]} dans le MPK mini, puis l'appeler`;
  });
}
$$("[data-mpk]").forEach(b => b.onclick = async () => {
  const {k, at, on, soft} = mpkOf(b);
  if (!at && !soft) return;
  if (at < 0 && !on && !soft && !confirm(`Écrire le programme ${MPK_NAMES[k]} dans le programme ${-at} du MPK mini ? L'original est sauvegardé ; la page du plugin Surface de contrôle MIDI peut le remettre.`)) return;
  b.disabled = true;
  try { await api("/api/plugins", {action: "command", id: "midi", command: on && !soft ? "mpk_main" : "mpk_" + k}); }
  catch (e) { alert(e.message); }
  setTimeout(() => { b.disabled = false; pollEq(); }, at < 0 && !soft ? 2500 : 700);
});

