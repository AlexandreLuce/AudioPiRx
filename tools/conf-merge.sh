#!/bin/bash
# Réglages apparus depuis l'installation : chaque clé du modèle absente du fichier du Pi y est ajoutée avec sa valeur
# par défaut ; les valeurs déjà réglées sont gardées telles quelles (install.sh, essayé par tests/test_upgrade.py).
#   tools/conf-merge.sh MODÈLE FICHIER
set -eu
tpl=$1 dst=$2
[ -f "$dst" ] || { cp "$tpl" "$dst"; exit 0; }
[ -z "$(tail -c1 "$dst")" ] || echo >> "$dst"        # dernière ligne sans fin de ligne : la clé ajoutée n'y colle pas
grep -E '^[A-Z][A-Z0-9_]*=' "$tpl" | while IFS= read -r line; do
    grep -q "^${line%%=*}=" "$dst" || printf '%s\n' "$line" >> "$dst"
done
