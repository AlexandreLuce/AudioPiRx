#!/bin/bash
# Fichiers joints d'une version d'AudioPiRx, vérifiés par les Pi avant l'installation (web/audiopirx_update.py) :
#   audiopirx-TAG.tar.gz  archive des sources de l'étiquette (git archive : mêmes octets à chaque fois)
#   SHA256SUMS            son empreinte SHA-256
#   SHA256SUMS.sig        signature de SHA256SUMS (si une clé est donnée), vérifiée avec conf/release-signers
#
#   tools/release-assets.sh v0.2.4                       fichiers dans dist/v0.2.4/, sans les envoyer
#   tools/release-assets.sh v0.2.4 --key ~/.ssh/audiopirx_release --upload
#
# --key : clé privée ssh (ed25519) dont la clé publique est dans conf/release-signers (ligne « audiopirx ssh-ed25519
# AAAA… ») ; --upload : envoi vers la version GitHub de l'étiquette (gh release upload, fichiers remplacés).
set -euo pipefail
cd "$(dirname "$0")/.."

TAG=${1:-}
[ -n "$TAG" ] || { sed -n '2,12p' "$0"; exit 2; }
shift
KEY="" UPLOAD=0
while [ $# -gt 0 ]; do
    case "$1" in
        --key) KEY=${2:?clé manquante}; shift 2 ;;
        --upload) UPLOAD=1; shift ;;
        *) echo "option inconnue : $1" >&2; exit 2 ;;
    esac
done

git rev-parse -q --verify "refs/tags/$TAG" >/dev/null || { echo "étiquette $TAG introuvable (git fetch --tags ?)" >&2; exit 1; }
PY=python3
"$PY" -c "" 2>/dev/null || PY=python
want=$(git show "$TAG:release.json" | "$PY" -c 'import json,sys; print(json.load(sys.stdin)["release"])')
[ "v$want" = "$TAG" ] || { echo "release.json de $TAG annonce la version $want" >&2; exit 1; }

OUT="dist/$TAG"
NAME="audiopirx-$TAG.tar.gz"
rm -rf "$OUT" && mkdir -p "$OUT"
git archive --format=tar --prefix="audiopirx-$TAG/" "$TAG" | gzip -n -9 > "$OUT/$NAME"
(cd "$OUT" && sha256sum "$NAME" > SHA256SUMS)
echo "$OUT/$NAME : $(cut -c1-16 "$OUT/SHA256SUMS")…"

if [ -n "$KEY" ]; then
    ssh-keygen -q -Y sign -f "$KEY" -n audiopirx-release "$OUT/SHA256SUMS"
    if [ -s conf/release-signers ]; then
        ssh-keygen -q -Y verify -f conf/release-signers -I audiopirx -n audiopirx-release -s "$OUT/SHA256SUMS.sig" \
            < "$OUT/SHA256SUMS" >/dev/null || { echo "signature non reconnue par conf/release-signers" >&2; exit 1; }
    fi
    echo "SHA256SUMS signé ($OUT/SHA256SUMS.sig)"
fi

if [ "$UPLOAD" = 1 ]; then
    files=("$OUT/$NAME" "$OUT/SHA256SUMS")
    [ -f "$OUT/SHA256SUMS.sig" ] && files+=("$OUT/SHA256SUMS.sig")
    gh release upload "$TAG" "${files[@]}" --clobber
    echo "joints à la version $TAG"
fi
