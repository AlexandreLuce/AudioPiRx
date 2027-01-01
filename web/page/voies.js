/* ---------- voies du matériel */
function nch() { return ST ? ST.channels : 2; }
function mainCh() { return ST ? (ST.main_channels || ST.channels) : 2; }
function chanLabel(i) {
  const o = ST ? ST.output : "i2s", n = mainCh();
  const e = i >= n && ST && (ST.extra || []).find(x => i + 1 >= x.first && i + 1 < x.first + x.channels);
  if (e) {                                       /* carte supplémentaire : son nom, puis G / D ou le numéro de voie */
    const c = (DAC && DAC.cards || []).find(x => x.id === e.card), k = i + 1 - e.first;
    const nm = c ? c.name : e.card;
    return e.channels === 2 ? `${nm} ${k ? "D" : "G"}` : e.channels === 1 ? nm : `${nm} ${k + 1}`;
  }
  const L51 = ["Avant G", "Avant D", "Arrière G", "Arrière D", "Centre", "Sub (LFE)", "Côté G", "Côté D"];
  if (o === "ac3" || (o === "usb" && n >= 6)) return L51[i] || `Voie ${i + 1}`;
  if (n === 2) return (o === "spdif" ? "S/PDIF " : "") + (i ? "Droite" : "Gauche");
  return `Paire ${(i >> 1) + 1} ${i & 1 ? "D" : "G"}`;
}
const subIndex = () => (ST && (ST.output === "ac3" || (ST.output === "usb" && mainCh() >= 6))) ? 5 : 2;

