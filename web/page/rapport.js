/* Diagnostic : fichier texte pour une demande d'aide */
$("#dgGet").onclick = () => {
  const a = document.createElement("a");
  a.href = "/api/diagnostic";
  a.download = "";
  document.body.appendChild(a); a.click(); a.remove();
  toast("Diagnostic", "préparation du fichier (quelques secondes)…", "ok");
};
