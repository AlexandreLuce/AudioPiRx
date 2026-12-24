# Journal des versions d'AudioPiRx

Les versions 0.x sont des préversions (voir la [feuille de route](TODO.md)). Chaque version publiée a ses notes
complètes sur [GitHub](https://github.com/AlexandreLuce/AudioPiRx/releases) ; la procédure de publication est dans
[docs/publication.md](docs/publication.md).

## Non publié

### Nouveautés

- **Rapport de diagnostic** (onglet Système) : un fichier texte à joindre à une demande d'aide (versions, Pi,
  réglages, cartes son, services, journaux), sans mots de passe, jetons, adresses IP ou MAC.
- **Mises à jour vérifiées** : chaque version publie son archive et son empreinte SHA-256, vérifiées par le Pi avant
  l'installation ; signature exigée dès qu'une clé est installée (`conf/release-signers`). L'onglet Système indique
  la vérification prévue.
- **Retour automatique** à la version d'avant si la page ou le moteur ne démarrent pas après une mise à jour, ou si
  `install.sh` s'arrête en route.
- **Page sans droits face au réseau** : le port 80, le mot de passe et les sessions passent à un frontal sans droits
  (`audiopirx-front`) ; la page root n'écoute plus qu'un socket local ouvert à lui seul. Le fichier d'accès va dans
  `/var/lib/audiopirx-page` (lien laissé à l'ancienne place, même mot de passe après un retour en arrière) ; les noms
  acceptés (`AUDIOPIRX_WEB_HOSTS`) se règlent maintenant dans `audiopirx-front`.
- **Réglages d'usine** depuis l'onglet Système (carte son, Wi-Fi, accès à la page gardés ; plugins retirés), et
  **désinstallation** : `sudo ./uninstall.sh` (`--garder-reglages` pour réinstaller ensuite).
- **Carte son** : un modèle I2S qui ne correspond pas aux puces lues sur le bus I2C est refusé (son overlay ne
  trouverait pas sa puce) et grisé dans la liste, avec le bon modèle proposé.

### Corrections

- **Moteur** : une source bien trop en avance (après un retard du moteur) était ramenée à sa réserve d'un saut franc,
  un clic ; elle l'est maintenant par un fondu enchaîné de 2 ms. De même pour une période sautée sur une carte
  supplémentaire.
- Page sur téléphone : matrice de sortie et services défilent dans leur cadre, réglages d'une voie sans débordement.
- Accessibilité : texte discret plus lisible (contraste 4,6:1), curseurs du réglage d'une voie nommés, onglets
  annoncés comme tels et parcourus aux flèches.
- Carte SD ménagée : journal systemd borné, volume Sendspin écrit une fois après une rafale de changements.
- Page root, Wi-Fi et agent Bluetooth : `/tmp` à eux, `/home` invisible, ni temps réel ni changement de
  personnalité du noyau.

### Développement

- CI : shellcheck, cppcheck, ruff, moteur et tests du son sous AddressSanitizer et UBSan, JavaScript des pages,
  mises à jour (faux GitHub), mise à niveau des réglages depuis chaque version publiée, page dans un navigateur sans
  écran (ordinateur et téléphone).
- Accessibilité de chaque onglet vérifiée en CI (noms, curseurs, contrastes, clavier).
- Charge du traitement du son mesurée en CI (instructions par période sous callgrind, comparées à une référence).
- `tools/soak.py` : écoute longue sur le Pi, une source toutes les minutes (VBAN réel, Loopback, les deux, silence),
  xruns, mémoire, charge et température relevés toutes les 5 s, bilan à la fin.

## 0.2.3 — 23 décembre 2026

- **Plusieurs cartes son en même temps** : jusqu'à 3 cartes en plus du DAC (USB, HDMI, prise casque), sur les voies
  de la matrice qui suivent celles du DAC (8 au plus), horloge rattrapée et latence alignée sur le DAC.
- Une carte I2S peut être la carte supplémentaire d'un DAC USB.
- `install.sh` ajoute les nouveaux réglages à une configuration existante ; pas de redémarrage demandé pour une carte
  déjà chargée.

## 0.2.2 — 23 décembre 2026

- Accès à la page par mot de passe (sessions de 30 jours, essais limités).
- Carte son : cartes courantes au choix, DAC I2S repérés sur le bus I2C, carte PCM5122 + WM8804 (sorties analogique
  et optique, ensemble ou séparées).
- Transitions sans clic : changement de source en fondu, fondus de 2 ms quand le son manque ou reprend, rattrapage
  d'horloge réparti, arrêt en fondu.
- Lecteur Sendspin 1.1.0 : six fois moins de calcul au repos.
- Plugins examinés avant installation ; installation depuis une adresse désactivable.
- Fiabilité : écritures sûres en cas de coupure de courant, chien de garde systemd, essais de bout en bout en CI.

## 0.2.1 — 23 décembre 2026

- Interface reprise d'AudioPiTx : onglets Console, Statut, Sortie & zones, Plugins, Système.
- Zones à 3 sources (A, B, C) avec correcteur graves / médiums / aigus par source ; crossfader retiré.
- Onglet Système : moteur, Pi, services, Wi-Fi avec point d'accès de secours, mises à jour, sauvegarde et
  restauration.
- Préréglages du filtre résonant et de l'écho ; plugin MIDI 2.2.0.
- DAC USB débranché : le moteur rouvre la carte dès qu'elle revient.

## 0.2.0 — 23 décembre 2026

Première préversion : AirPlay, Spotify Connect, DLNA, Snapcast, Bluetooth, Sendspin (Music Assistant), VBAN ; 4 zones,
matrice de sortie jusqu'à 2 × 4 voies avec filtres de coupure, page Mixage, plugins (filtre résonant, écho et
réverbération, MIDI), mises à jour depuis la page.
