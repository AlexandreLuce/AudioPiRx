/* vumètre vertical : crête (masque) et maintien de crête 1,5 s */
function vuSet(el, db) {
  const p = clamp((db + 60) / 60, 0, 1), now = performance.now(), h = el._h || (el._h = { p: 0, t: 0 });
  el.firstElementChild.style.height = (1 - p) * 100 + "%";
  if (p >= h.p || now - h.t > 1500) { h.p = p; h.t = now; }
  const hd = el.lastElementChild;
  hd.style.bottom = `calc(${(h.p * 100).toFixed(1)}% - 2px)`; hd.style.opacity = h.p > 0.02 ? 1 : 0;
}
const vuHtml = (n, sm) => Array.from({ length: n }, () => `<div class="vu${sm ? " sm" : ""}"><i class="m"></i><i class="h"></i></div>`).join("");

