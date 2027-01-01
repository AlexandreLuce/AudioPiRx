/* ---------- onglets (comme AudioPiTx : la console d'abord, l'onglet choisi est retenu) */
const TAB_KEY = "audiopirx-onglet";
let CUR = "mix";
function showTab(t) {
  if (!document.getElementById("tab-" + t)) t = "mix";
  CUR = t;
  $$("#nav button").forEach(x => { x.classList.toggle("on", x.dataset.tab === t); x.setAttribute("aria-selected", x.dataset.tab === t); });
  $$("section.tab").forEach(s => s.hidden = s.id !== "tab-" + t);
  try { localStorage.setItem(TAB_KEY, t); } catch (_) {}
  if (t === "plugins") loadPlugins();
  if (t === "sortie") { lastOut = ""; renderOut(); loadDac(); }
  if (t === "mix") { mixSig = ""; renderMix(); pollEq(); }
  if (ST) renderStatus();
  sysTab(t);
}
$$("#nav button").forEach(b => b.onclick = () => showTab(b.dataset.tab));
$("#nav").addEventListener("keydown", e => {        // onglets au clavier : flèches, début, fin (modèle ARIA des onglets)
  const bs = [...$$("#nav button")], i = bs.indexOf(document.activeElement);
  if (i < 0 || !["ArrowLeft", "ArrowRight", "Home", "End"].includes(e.key)) return;
  e.preventDefault();
  const j = e.key === "Home" ? 0 : e.key === "End" ? bs.length - 1 : (i + (e.key === "ArrowRight" ? 1 : -1) + bs.length) % bs.length;
  bs[j].focus(); showTab(bs[j].dataset.tab);
});

/* ---------- sections repliables (repli retenu dans ce navigateur) et liens « aller à » des pastilles */
const FOLD_KEY = "audiopirx-replie";
let FOLDED = new Set();
try { FOLDED = new Set(JSON.parse(localStorage.getItem(FOLD_KEY) || "[]")); } catch (_) {}
function zFold(zone, f, save) {
  zone.classList.toggle("folded", f);
  const b = zone.querySelector(".zfold");
  if (b) { b.setAttribute("aria-expanded", !f); b.title = f ? "Déplier" : "Réduire"; }
  if (save) { f ? FOLDED.add(zone.id) : FOLDED.delete(zone.id); try { localStorage.setItem(FOLD_KEY, JSON.stringify([...FOLDED])); } catch (_) {} }
}
$$(".zone").forEach(z => zFold(z, FOLDED.has(z.id)));
document.addEventListener("click", e => {
  const head = e.target.closest(".zhead");
  if (head && !(e.target.closest("button, a, input, select, label") && !e.target.closest(".zfold"))) {
    const z = head.closest(".zone"); zFold(z, !z.classList.contains("folded"), true); return;
  }
  const g = e.target.closest("[data-go]");
  if (g) { e.preventDefault(); go(g.dataset.go); }
});
function go(id) {
  if (id.startsWith("t-")) { showTab(id.slice(2)); window.scrollTo({ top: 0, behavior: "smooth" }); return; }
  if (id.startsWith("mz")) {                     // zone de la console : affichée si elle était masquée
    const z = +id.slice(2);
    if (MIX_ST.hidden.includes(z)) { MIX_ST.hidden = MIX_ST.hidden.filter(x => x !== z); mixSave(); }
    showTab("mix");
  }
  const el = document.getElementById(id);
  if (!el) return;
  const tab = el.closest("section.tab");
  if (tab && tab.hidden) showTab(tab.id.slice(4));
  if (el.classList.contains("zone") && el.classList.contains("folded")) zFold(el, false, true);
  if (el.classList.contains("card") && el.classList.contains("folded")) mixFold(el, false);
  requestAnimationFrame(() => {
    el.scrollIntoView({ behavior: "smooth", block: "start" });
    el.classList.remove("flash"); void el.offsetWidth; el.classList.add("flash");
  });
}

