#!/usr/bin/env python3
"""Plugins venus d'AP-Plugins (dépôt commun à AudioPiTx et AudioPiRx) : tous approuvés là-bas, et inchangés depuis ?

Ils se modifient là-bas (AP-Plugins/plugins, AP-Plugins/sdk), puis « tools/apx.py deposer » les écrit ici ; une correction
faite ici serait perdue pour l'autre projet, et refusée au dépôt suivant. plugins/ap-plugins.json donne leurs empreintes.

Aucun plugin n'entre ici sans être vérifié et approuvé par AP-Plugins pour les deux projets : un fichier qui n'en vient pas, ou un
plugin déposé pour essai sans approbation, est un défaut.

La page (web/page) contient une copie de la façade de chaque instrument (NOM-panneau.css, NOM-panneau.js) : la même que la source
(plugins/*/panneau.css, panneau.js). Mêmes noms de morceaux que dans AudioPiTx."""
import hashlib, json, os, re, sys

RACINE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ICI = os.path.join(RACINE, "plugins")
PAGE = os.path.join(RACINE, "web", "page")


def facades():
    """Défauts des façades copiées dans la console : absente, en trop, différente de sa source, ou pas dans la page."""
    def lire(*p):
        with open(os.path.join(*p), encoding="utf-8") as f:
            return f.read()
    sources = {(pid, s): lire(ICI, pid, "panneau." + s) for pid in sorted(os.listdir(ICI)) for s in ("css", "js")
               if os.path.isfile(os.path.join(ICI, pid, "panneau." + s))}
    copies = {n: lire(PAGE, n) for n in sorted(os.listdir(PAGE)) if re.search(r"-panneau\.(css|js)$", n)}
    plan = lire(PAGE, "index.html")
    out = [f"plugins/{pid}/panneau.{s} : pas de copie identique dans web/page" for (pid, s), txt in sources.items()
           if not any(n.endswith("." + s) and txt == c for n, c in copies.items())]
    out += [f"web/page/{n} : ne correspond à aucun plugins/*/{n.rsplit('-', 1)[1]}" for n, c in copies.items()
            if c not in [v for k, v in sources.items() if n.endswith("." + k[1])]]
    out += [f"web/page/{n} : absent du plan (web/page/index.html)" for n in copies if f"<!-- inclure : {n} -->\n" not in plan]
    return out, len(copies)


def main():
    with open(os.path.join(ICI, "ap-plugins.json"), encoding="utf-8") as f:
        note = json.load(f)
    bad = 0
    for rel, attendu in note["fichiers"].items():
        try:
            with open(os.path.join(ICI, *rel.split("/")), "rb") as f:
                vu = hashlib.sha256(f.read().replace(b"\r\n", b"\n")).hexdigest()
        except FileNotFoundError:
            vu = None
        if vu != attendu:
            bad += 1
            print(f"ÉCHEC plugins/{rel} : {'absent' if vu is None else 'modifié ici'} (à changer dans AP-Plugins)")
    for d, _, noms in os.walk(ICI):
        for n in noms:
            rel = os.path.relpath(os.path.join(d, n), ICI).replace(os.sep, "/")
            if rel not in note["fichiers"] and rel != "ap-plugins.json" and "__pycache__" not in rel:
                bad += 1
                print(f"ÉCHEC plugins/{rel} : ne vient pas d'AP-Plugins, donc pas approuvé (à développer là-bas)")
    for pid in note.get("non_approuves", []):
        bad += 1
        print(f"ÉCHEC plugins/{pid} : déposé pour essai, pas approuvé par AP-Plugins (apx.py approuver, puis apx.py livrer)")
    ecarts, n = facades()
    for e in ecarts:
        bad += 1
        print("ÉCHEC " + e)
    print(f"{len(note['fichiers'])} fichiers d'AP-Plugins ({note['commit'][:12]}), {n} façades copiées dans la console, {bad} défaut(s)")
    return int(bool(bad))


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.exit(main())
