"use strict";
const $ = s => document.querySelector(s), $$ = s => [...document.querySelectorAll(s)];
const nf = (v, d = 1) => Number(v).toLocaleString("fr-FR", { minimumFractionDigits: d, maximumFractionDigits: d });
const esc = s => String(s ?? "").replace(/[&<>"']/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);
const hz = f => f >= 1000 ? nf(f / 1000, f >= 10000 ? 1 : 2) + " kHz" : Math.round(f) + " Hz";
async function api(path, body) {
  const r = await fetch(path, body === undefined ? { headers: { "X-AudioPiRx": "1" } } : { method: "POST", headers: { "Content-Type": "application/json", "X-AudioPiRx": "1" }, body: JSON.stringify(body) });
  const j = await r.json().catch(() => ({}));
  if (r.status === 401 && j.auth) { gate(j.auth); throw new Error(j.error || "mot de passe requis"); }
  if (!r.ok) { const e = new Error(j.error || `HTTP ${r.status}`); e.wait = j.wait; throw e; }
  return j;
}
