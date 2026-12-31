# Publier une version d'AudioPiRx

Procédure pour une version `X.Y.Z` (étiquette `vX.Y.Z`). Les versions 0.x sont publiées en **préversion**.

## 1. Avant

- La CI de `main` est verte (trois jobs : « Compilation et tests », « Analyse statique et sanitizers », « Page web dans un navigateur »).
- Les essais sur un Pi de test sont passés : `install.sh` sur le Pi, puis
  `python3 tests/test_engine.py /tmp/audiopirx-engine /tmp/audiopirx-vban` (moteur de production arrêté pendant
  l'essai), et un tour de la page.

## 2. Numéros

- `web/audiopirx_web.py` : `VERSION` (page) et `RELEASE` (version du projet).
- `engine/audiopirx_engine.c` : `VERSION` si le moteur a changé ; de même `vban/audiopirx_vban.c`,
  `sendspin/audiopirx_sendspin.py`, `plugins/sdk/audiopirx_plugin.py` et chaque `plugins/*/plugin.json` changé.
- `python3 web/audiopirx_update.py --manifest . release.json` (la CI vérifie qu'il est à jour).
- Bandeau du `README.md` et « dernière publiée » du `TODO.md` ; pages du
  [wiki](https://github.com/AlexandreLuce/AudioPiRx/wiki) touchées par la version (« Sources et latence » cite la 0.4.0).
- `CHANGELOG.md` : la section « Non publié » devient `## X.Y.Z — date` ; une section « Non publié » vide reste en
  tête.

## 3. Publication

```bash
git commit -am "Version X.Y.Z : …" && git push           # puis attendre la CI verte
gh release create vX.Y.Z --target main --prerelease --title "AudioPiRx X.Y.Z (préversion)" --notes-file notes.md
git fetch --tags
tools/release-assets.sh vX.Y.Z --upload                  # archive + SHA256SUMS joints à la version
# avec signature : tools/release-assets.sh vX.Y.Z --key ~/.ssh/audiopirx_release --upload
```

Les notes (`notes.md`) reprennent la section du `CHANGELOG.md`, avec la partie « Mise à jour depuis la version
précédente » quand il y a quelque chose à faire.

**Sans les fichiers joints**, les Pi installent l'archive de GitHub sans vérification ; **un Pi qui a une clé de
signature refuse alors la version**. `tools/release-assets.sh` doit donc suivre chaque `gh release create`.

## 4. Après

- Sur un Pi de test, onglet Système : « Vérifier », la ligne « Vérification de l'archive » indique SHA-256 (ou
  « signée »), puis « Installer la mise à jour ».
- Le journal de l'installation contient « empreinte SHA-256 vérifiée ».

## Clé de signature (une fois)

```bash
ssh-keygen -t ed25519 -f ~/.ssh/audiopirx_release -C "AudioPiRx releases"
echo "audiopirx namespaces=\"audiopirx-release\" $(cut -d' ' -f1,2 ~/.ssh/audiopirx_release.pub)" >> conf/release-signers
```

Le fichier `conf/release-signers` part avec la version suivante ; `install.sh` le copie dans
`/etc/audiopirx/release-signers`, et dès lors chaque mise à jour depuis la page doit être signée. Gardez la clé
privée en lieu sûr (sans elle, plus de mise à jour depuis la page : il faudrait réinstaller à la main).
