# Feuille de route d'AudioPiRx

Cette liste est le fil conducteur du projet. Les chantiers sont dans l'ordre prévu. Une case est cochée quand le
chantier est publié dans une version.

Objectif : la **version 1.0**, prête pour la production, quand cette liste sera terminée et que le projet aura été
essayé sur diverses configurations. D'ici là, les versions sont numérotées 0.x (dernière publiée : **0.4.4**,
préversion).

Ce dépôt est dédié au **cœur d'AudioPiRx** : moteur, lecteurs, VBAN, page web, installateur. Les plugins et leur SDK se
modifient dans [AP-Plugins](https://github.com/AlexandreLuce/AP-Plugins), source commune avec AudioPiTx, qui les dépose
ensuite dans `plugins/`.

## Où en est le projet (0.4.4)

### État actuel du Pi .85 (2027-01-02)

Mis à jour depuis le commit `40bc343` : Raspberry Pi 3 B, Debian 13 64 bits, DAC principal HiFiBerry Digi / WM8804 en S/PDIF
et carte supplémentaire USB PCM2704. Le moteur reste à 48 kHz (limite du PCM2704), avec un tampon de 384 / 128 ; moteur,
VBAN, frontal et page web actifs. Après la mise à jour, VBAN 2 recevait du 96 kHz et était en conversion ALSA ; VBAN 3
attendait des paquets. Les deux voies 96 → 48 kHz ont été vérifiées séparément. Aucune écoute physique n'a été faite :
le matériel branché derrière les sorties n'est pas identifié.

### Historique des essais

Essayé sur un **Raspberry Pi 3 B** (Debian 13 trixie 64 bits, Wi-Fi seul) avec un **DAC USB 16 bits** :
installation et mise à jour par `install.sh`, moteur (une zone, 2 voies), Sendspin depuis Music Assistant, services
AirPlay, DLNA, Snapcast et VBAN en marche, égaliseurs, filtre, écho et réverbération, page web (5 onglets), Wi-Fi et
point d'accès de secours, sauvegarde, débranchement et rebranchement du DAC. Le traitement du son (mélange,
correcteurs, filtres, matrice, au bit près) est vérifié par les tests automatiques (CI) et sur le Pi.

Essayé aussi (23/12/2026) sur un second **Raspberry Pi 3 B** (Ethernet et Wi-Fi) avec une carte USB **TI PCM2704**
(sorties analogique et optique, 16 bits) : installation neuve, carte reconnue par l'onglet Sortie (« Carte son »),
chien de garde des services, mot de passe de la page et des pages des plugins, surface **Akai MPK mini mk2**
(plugin MIDI : reconnue seule, profil chargé), essai de bout en bout du moteur sur le Pi avec la source C par le
Loopback. Sur ce même Pi, une carte **I2S à deux puces** (PCM5122 en 0x4c pour l'analogique, WM8804 pour l'optique,
sans EEPROM) : puces repérées sur le bus I2C, modèle proposé par la page, sorties analogique et optique ensemble
(24 bits, 48 kHz), PCM5122 réveillé après un redémarrage du Pi ; passage de la carte I2S à la carte USB et retour
sans redémarrage.

Pas encore vérifié : DAC I2S à une seule puce (HiFiBerry DAC+, DAC8x), écoute sur la sortie analogique de la carte
à deux puces (seuls l'état des puces et le flux I2S sont vérifiés, sans casque branché), Pi 4, Pi 5, Pi Zero 2 W, système 32 bits, plusieurs zones jouant ensemble sur un vrai
DAC multivoie, Bluetooth, Spotify, sortie AC-3, écoutes de plusieurs jours.

## Chantiers

- [ ] **1. Solidité pour la production** (sécurité, fiabilité, tests) — *priorité, avant la 1.0*
- [ ] **2. Essais sur le matériel** (DAC I2S, Pi 4, 5 et Zero 2 W, chaque source, plusieurs zones)
- [ ] **3. Réglage du rattrapage d'horloge et de la latence** (fait : glissements d'une trame à sinus cardinal, départ
  d'une source et réglages plus rapides, `tools/reactivite.py` ; reste : vraie source VBAN sur de longues écoutes)
- [ ] **4. Sortie optique multicanal AC-3 5.1**
- [x] **5. Lecteur Sendspin pour Music Assistant** (reste : synchronisation avec d'autres lecteurs)
- [ ] **6. Spotify Connect (librespot)**
- [ ] **7. Rééchantillonneur fin pour VBAN direct** (fait : glissements d'une trame ; les trois flux acceptent maintenant
  des fréquences différentes via ALSA/Loopback ; reste : conversion directe, sans Loopback)
- [ ] **8. DAC 8 voies et cartes USB multicanal** (fait : cartes courantes et détection, onglet Sortie)
- [ ] **9. Relecture des plugins repris d'AudioPiTx** (dans AP-Plugins ; fait : sirène, délai, filtre double, égaliseur automatique, MIDI)
- [ ] **10. Plugins propres au récepteur** (dans AP-Plugins ; relais d'ampli, enregistreur ; MIDI fait)
- [ ] **11. Égaliseurs par zone et par voie** (fait : égaliseurs en service zone par zone, correcteur 3 bandes par source)
- [ ] **12. Wiki de documentation** (fait : détail du README repris dans le wiki ; reste : câblage des DAC, mesure d'un système actif)
- [ ] **13. Pré-écoute** (écouter une source au casque avant de l'envoyer dans une zone)
- [x] **14. Raccordement à AP-Plugins**
- [ ] **15. Améliorations communes avec AudioPiTx** (limiteur, validation des filtres, phase ; échange avec le cœur d'AudioPiTx)
- [x] **16. Mixage et diffusion multizone** (commandes de zone, sources actives seulement, vu-mètres, flux VBAN indépendants, écoute simultanée)

---

## 1. Solidité pour la production

Bilan de la relecture faite pour la 0.2.1. Chaque point est classé : **P1** à faire avant la 1.0 (risque de perte de
réglages, de son coupé sans retour ou d'accès non voulu), **P2** souhaitable pour la 1.0, **P3** confort.

### Sécurité

- ~~**P1 — Mot de passe de la page.**~~ Fait : mot de passe choisi à la première ouverture (ou page laissée
  ouverte, choix explicite), empreinte scrypt dans `/etc/audiopirx/web-auth.json` (root seul), sessions par cookie
  `HttpOnly` / `SameSite=Strict` (30 jours), essais limités (5, puis attente doublée), Basic gardé pour les scripts,
  ancien `AUDIOPIRX_WEB_PASSWORD` repris puis retiré de l'unité ; carte « Accès à la page » (onglet Système).
- ~~**P1 — Plugins installés depuis une adresse.**~~ Fait : archive examinée d'abord (droits, paquets Debian,
  dépendances Python, SHA-256), installée après confirmation depuis ces octets-là ; paquets Debian d'une liste
  connue seulement ; case pour interdire les plugins hors catalogue (la rouvrir demande le mot de passe).
- ~~**P2 — Page et moteur en root.**~~ Fait. Moteur, VBAN et Sendspin : utilisateur dynamique, groupe `audio`, temps
  réel par `LimitRTPRIO`, unité durcie ; AirPlay, DLNA, Snapcast, Bluetooth : utilisateur `audiopirx`,
  `ProtectSystem=strict`. Page : frontal sans droits sur le port 80 (`audiopirx-front`, utilisateur `audiopirx-page`,
  seule capacité `CAP_NET_BIND_SERVICE`, `systemd-analyze security` 1,4) qui tient nom d'hôte, portail captif, mot de
  passe et sessions, et transmet les requêtes admises à la page root par un socket local (0660, groupe du frontal) ;
  vumètres servis par le frontal. Essayé par toute la suite `tests/test_api.py --frontal`. Page root, Wi-Fi et
  agent Bluetooth : `PrivateTmp`, `ProtectHome`, `RestrictRealtime`, `LockPersonality`. Pour aller plus loin
  (P3) : actions de la page root par une liste fermée (services AudioPiRx, fichiers de réglages connus) et
  `ProtectSystem=strict` pour elle.
- ~~**P2 — Mises à jour.**~~ Fait : archive `audiopirx-vX.Y.Z.tar.gz` et `SHA256SUMS` joints à chaque version
  (`tools/release-assets.sh`), empreinte vérifiée avant `install.sh` ; signature ssh (`ssh-keygen -Y`) exigée dès
  qu'une clé est dans `conf/release-signers` ; jeton jamais envoyé au stockage vers lequel GitHub renvoie
  (`tests/test_update.py`, faux GitHub). Reste : créer la clé de signature et la mettre dans `conf/release-signers`.
- ~~**P2 — Signalement privé des failles.**~~ Fait (2026-12-31) : `SECURITY.md` (français et anglais) et formulaire privé de GitHub,
  comme AudioPiTx.
- **P3 — HTTPS** (certificat auto-signé ou ACME local) pour les réseaux partagés.

### Fiabilité

- ~~**P1 — Écritures sûres en cas de coupure de courant.**~~ Fait : `fsync` du fichier puis du dossier partout
  hors `/run` ; copie `.bak` de chaque réglage, reprise au démarrage par la page et par le moteur (`ExecStartPre`)
  si le fichier est vide.
- ~~**P1 — Moteur figé.**~~ Fait : `Type=notify` + `WatchdogSec=` pour le moteur (10 s), la source VBAN (10 s) et
  la page (60 s, elle s'interroge elle-même) ; `sd_notify` écrit à la main (`engine/sdnotify.h`).
- **P2 — Usure de la carte SD.** Fait : journal borné (`conf/journald-audiopirx.conf` : 24 Mo en mémoire, 64 Mo et
  un mois sur la carte s'il y est gardé) ; volume Sendspin écrit une fois 5 s après le dernier pas (plus à chaque
  pas du curseur de Music Assistant). Mesuré sur le Pi 3 B en lecture (24/12/2026) : 32 Kio écrits en 5 min, seul
  fichier touché `/var/lib/systemd/timesync/clock` ; journal en mémoire, racine en `noatime`. Reste : option de
  système en lecture seule (overlayfs de raspi-config) à documenter et essayer.
- **P2 — Migration des réglages.** Fait : `tests/test_upgrade.py` (CI) fait écrire des réglages de sortie,
  d'égaliseurs et de configuration par chaque version publiée (tirée de son étiquette git) et vérifie que celle-ci
  les relit à l'identique ; fusion de la configuration d'`install.sh` dans `tools/conf-merge.sh`, essayée aussi.
  Aucune clé n'a encore changé de sens (clé absente : valeur par défaut ; clé inconnue : ignorée). Reste, au premier
  renommage : une étape de migration numérotée (l'essai le signalera), et l'essai « installer 0.2.0 puis mettre à
  jour » sur un Pi.
- ~~**P2 — Retour en arrière automatique**~~ Fait : après `install.sh`, la page doit répondre et le moteur tourner
  sans être relancé 15 s d'affilée (90 s au plus) ; sinon la version précédente est réinstallée, et un `install.sh`
  arrêté en route réinstalle la version d'avant (`tests/test_update.py`).
- **P2 — Écoute longue** : script fait (`tools/soak.py`, sur le Pi, moteur en service : VBAN réel en UDP, sous-voie
  « test » du Loopback, les deux, silence, une phase par minute ; xruns, relances, mémoire, charge, température, bilan
  et code de sortie). Essai de 24 h fini le 25/12/2026 sur le Pi 3 B (I2S PCM5122 + WM8804 et DAC USB en plus) :
  0 xrun, 0 relance, mémoire stable, 59,6 °C au plus (moteur 0.2.3 ; à refaire avec le 0.3.0).
  Reste : 7 jours sans arrêt, avec Sendspin et AirPlay réels.
- ~~**P3 — Retour aux réglages d'usine**~~ Fait : onglet Système (sources, zones, matrice, égaliseurs, plugins retirés ;
  carte son, Wi-Fi, accès, mises à jour et Sendspin gardés ; mot de passe redemandé ; `tests/test_api.py`) et
  `uninstall.sh` (`--garder-reglages`, `--oui`). Reste : essayer `uninstall.sh` puis une réinstallation sur le Pi.

### Tests et intégration continue

- ~~**P1 — Essai de bout en bout du moteur en CI**~~ Fait (`tests/test_engine.py`) : DAC = sortie ALSA « file »
  vers un tube cadencé ; son dans les anneaux VBAN et Sendspin ; au bit près, A + B (C si `snd-aloop`), changement
  de source, DAC absent puis apparu, chien de garde. Reste : C en CI (module `snd-aloop` absent des machines GitHub),
  DAC perdu en pleine lecture (essayé sur le Pi).
- ~~**P1 — Essai de l'API web en CI**~~ Fait (`tests/test_api.py`, 129 vérifications) : chaque GET et POST, refus
  (sans en-tête, sans session, jeton de plugin faux, nom d'hôte), mot de passe, plugins hors catalogue, `.bak`,
  sauvegarde puis restauration à l'identique.
- ~~**P2 — Page web**~~ Fait : `node --check` du script de la page et des plugins (`tests/check_pages.py`) ; essai
  dans Chromium sans écran (`tests/test_browser.py`, job « Page web dans un navigateur », captures en pièce jointe) :
  chaque onglet affiché sans erreur JavaScript, sans « NaN » ni « undefined », à 1280 et 360 px, rien qui dépasse en
  largeur sur un téléphone (a trouvé : matrice, services et réglages d'une voie trop larges, corrigés).
- ~~**P2 — Analyse statique**~~ Fait (job « Analyse statique et sanitizers » de la CI) : `shellcheck install.sh`,
  `cppcheck`, `ruff` (règles de `ruff.toml`), tests du traitement du son et moteur de bout en bout compilés avec
  AddressSanitizer + UBSan, fuites comprises (UBSan seul sur le Pi : ASan ne tourne pas avec son noyau). A trouvé : une
  source bien trop en avance ramenée à sa réserve d'un saut franc (clic), désormais par un fondu enchaîné de 2 ms ; de
  même pour une période jetée sur une carte supplémentaire.
- ~~**P3 — Mesure de charge en CI**~~ Fait : `engine/bench_dsp.c` (mélange, égaliseurs, filtre, effets, matrice ;
  cas simple et cas le plus lourd), instructions par période comptées sous callgrind et comparées à
  `engine/bench_reference.txt` (`tests/test_bench.py`, +10 % au plus). Sur le Pi 3 B : cas le plus lourd 50 % d'un cœur, cas simple moins de 0,1 %.
  Reste : la référence à refaire sur un PC Linux avec valgrind (`python3 tests/test_bench.py --reference`), les cas
  mesurés ayant gagné la sirène, le délai, le second filtre et le limiteur.

### Exploitation et publication

- ~~**P2 — Journal des versions**~~ Fait : `CHANGELOG.md` (section « Non publié » en tête, vérifiée en CI) et
  procédure de publication écrite (`docs/publication.md` : numéros, `release.json`, CI verte, essai sur un Pi,
  étiquette, notes, fichiers joints vérifiés par les Pi).
- ~~**P2 — Rapport de panne**~~ Fait : bouton « Télécharger le diagnostic » (onglet Système, carte Sauvegarde) :
  versions, Raspberry Pi (alimentation, température), réglages, `config.txt`, cartes son et détection, relevé du
  moteur, services, plugins, journaux, messages du noyau ; mots de passe, jetons, noms de Wi-Fi, adresses IP et MAC et
  nom du Pi masqués (`web/audiopirx_diag.py`, vérifié dans `tests/test_api.py`).
- ~~**P3 — Page sur téléphone**~~ Fait : largeur de chaque onglet à 360 px vérifiée en CI ; accessibilité vérifiée en
  CI pour chaque onglet (`tests/test_browser.py`) : chaque élément actif nommé, curseurs et boutons rotatifs avec
  bornes, valeur et nom unique, contrastes WCAG AA, onglets atteints à la touche Tab avec un repère visible, flèches
  entre les onglets. Reste : fenêtres de dialogue et essai avec un vrai lecteur d'écran.

## 2. Essais sur le matériel

Fait : Pi 3 B, DAC USB 16 bits, une zone, Wi-Fi (voir « Où en est le projet »). À faire :
- installation propre sur Raspberry Pi OS Lite trixie, 32 et 64 bits ; Pi 4, Pi 5, Pi Zero 2 W ;
- DAC I2S à une puce (HiFiBerry DAC+, DAC8x sur Pi 5), carte USB 24 bits et 96 kHz (fait : carte PCM5122 + WM8804) ;
- carte PCM5122 + WM8804 : fréquences autres que 48 kHz (44,1 kHz : horloges du WM8804, PLL du PCM5122) ;
- chaque source : VBAN (AudioPiTx, Voicemeeter), Snapcast (Music Assistant, serveur Snapcast), AirPlay (iPhone, Mac),
  DLNA (BubbleUPnP, Windows, Music Assistant), Bluetooth (Android, iPhone) ; options de ligne de commande des
  lecteurs (`snapclient`, `shairport-sync`, `gmediarender`, `bluealsa-aplay`) dans les versions de trixie ;
- passage d'une source à l'autre en Auto, zones imposées, deux à quatre zones en même temps, sources B et C
  mélangées ;
- voyant BitPerfect : comparaison au bit près de la sortie (boucle numérique ou carte S/PDIF) ;
- charge du processeur, matrice 8 voies en LR8 sur un Pi Zero 2 W (mesuré sur Pi 3 B, 23/12/2026 : moteur 4 % d'un
  cœur au repos comme en lecture, lecteur Sendspin 0,9 % au repos au lieu de 5,9 %, Pi entier 2,5 à 3,2 %) ;
- surface MIDI avec de vrais contrôleurs : Akai MPK mini mk2 configuré le 30/12/2026 (potards 1 à 4 : départs et retours,
  5 à 8 : sirène ; sirène sur le pad 4 de la banque B), essayé par messages simulés seulement ; reste à le jouer en vrai.

## 3. Réglage du rattrapage d'horloge et de la latence

Mesuré sur le Pi 3 B le 29/12/2026 (carte I2S et DAC USB) : tampon de 8 ms (384 / 128) sans xrun sous charge, période la
plus longue à 63 % ; 256 / 64 à 110 % et 192 / 64 à 112 % sous charge, donc 384 / 128 reste le minimum conseillé. Au
départ d'une source en direct, la réserve se centre en 5 s environ (glissements inaudibles), puis le son passe au bit
près entre deux rattrapages.

Mesuré le 30/12/2026 sur un Pi 3 B (carte I2S, 96 kHz) : sources lues au dernier moment, retard dans la carte de 5,3 ms en
768 / 256 (21,2 ms avant, en 2048 / 512) ; trois lecteurs Sendspin mélangés, écho et réverbération : 0 xrun en 30 s. À faire :
- écoute longue (24 h) à 96 kHz avec ce tampon de 768 / 256, pour confirmer l'absence de craquements ;
- sens et pas du réglage « PCM Rate Shift 100000 » de snd-aloop, numéro du périphérique du réglage (0 ou 1) ;
- coefficients du régulateur PI : temps de calage, stabilité de la réserve sur 24 h ;
- `snd-aloop timer_source` sur la carte du DAC : réserve du Loopback plus petite (le minuteur suit le DAC, plus de
  saccades de 4 ms) et peut-être plus besoin de rattraper l'écart d'horloge ;
- minimum sûr de `RX_TARGET_MS`, `VBAN_LATENCY`, `RX_BUFSIZE` / `RX_PERIOD` selon le Pi ; mesure du retard réel de
  bout en bout (impulsion AudioPiTx → AudioPiRx) ;
- compensation automatique dans `snapclient --latency` et `shairport-sync` (retard de la zone mesuré par le moteur).

## 4. Sortie optique multicanal AC-3 5.1

- encodeur a52 de `libasound2-plugins` (libavcodec) : réglages, ordre des voies, débit ;
- essai avec des amplis home-cinéma ; repli automatique en PCM stéréo si l'ampli ne décode pas ;
- étude du DTS (plugin dca) et de l'IEC 61937 en passthrough.

## 5. Lecteur Sendspin pour Music Assistant

Fait : lecteur `sendspin/audiopirx_sendspin.py` (aiosendspin, rôle player), PCM à la fréquence du moteur, dépôt
juste à temps dans `/run/audiopirx-sendspin/audio` lu directement par le moteur, volume et sourdine de Music
Assistant, appairage depuis l'onglet Statut ; joué depuis Music Assistant sur le Pi 3. Trois lecteurs (un service
chacun, sources `sendspin`, `sendspin2`, `sendspin3`), mélangés sur A, B et C d'une zone ; bouton lecture / pause de
chaque tranche (rôle controller). Essayé le 30/12/2026 sur un Pi 3 B avec Music Assistant : trois lecteurs ensemble à
96 kHz, lecture et pause, charge du moteur de 21 %. À faire : synchronisation avec d'autres lecteurs Sendspin, FLAC si le
réseau est faible.

## 6. Spotify Connect (librespot)

Sous-voie 5 du Loopback ; paquet ou compilation de librespot, volume logiciel, nom `RX_NAME`.

## 7. Rééchantillonneur fin pour VBAN direct

Fait : l'écart d'horloge entre l'émetteur VBAN et le DAC est rattrapé par des glissements d'une trame à sinus cardinal
(`engine/glide.h`, écart sous -90 dB), au bit près entre deux ; même chose pour Sendspin et les cartes supplémentaires.
À faire : convertir directement VBAN à une autre fréquence que le moteur, sans Loopback (les trois flux passent
actuellement par leurs voies ALSA/Loopback dédiées).

## 8. DAC 8 voies et cartes USB multicanal

Fait : plusieurs cartes en même temps (DAC + trois cartes supplémentaires, 8 voies de matrice en tout), horloge
rattrapée et latence alignée ; essayé sur le second Pi (carte I2S + carte USB PCM2704, environ 45 ppm d'écart, aucun
manque). Reste : compensation de la latence interne
des cartes USB (1 à 2 ms) mesurée plutôt que réglée à la main, pré-écoute sur une carte supplémentaire (chantier 13). Les deux sorties d'une même carte I2S (PCM5122 + WM8804) lisent le même flux I2S : elles
se coupent séparément (fait), mais ne peuvent pas jouer deux sons différents.

**Page découpée en morceaux, santé, connexion et Wi-Fi (01/01/2027), pas encore publié.** La page est faite comme celle d'AudioPiTx :
`web/page/index.html` est le plan, `web/audiopirx_page.py` rassemble les morceaux, `install.sh` écrit la page entière. Mêmes noms de
morceaux qu'AudioPiTx quand le contenu est le même ; façades des instruments : `NOM-panneau.css` et `.js`, identiques à leur source.
- [x] Wi-Fi de secours essayé sur le .85 le 01/01/2027 (web 5bf0b4f ; cartes WM8804 et Burr-Brown USB, essai réseau seulement) :
  Wi-Fi coupé, câble débranché à 22:08:49, Wi-Fi rallumé seul à 22:12:04 ; recoupé au retour de l'Ethernet. Wi-Fi laissé coupé à la
  demande de l'utilisateur ;
- [ ] ouverture du point d'accès lui-même (aucun réseau connu joignable) : pas essayée sur un Pi, `tests/test_wifi.py` seulement ;
- [x] AP-Plugins : essais `test_synth`, `test_bass33` et `test_beat88` corrigés (d32bd35) ;
- [x] carte de la sirène d'AudioPiTx reprise (courbe à glisser, réglages repliés) : essayée dans Edge à 360, 500 et 1280 px ;
- [x] branche `plugin/synchro` : découpage et carte de la sirène repris, plugins approuvés par AP-Plugins ;
- [ ] contrat à relever dans AP-Plugins sur le résultat ; essai sur un Pi avant toute version.

**Carte USB en plus : pertes de 1 ms, corrigé dans `main` le 01/01/2027 (426e393), installé sur le Pi .85 le 02/01/2027
(commit `40bc343`), pas encore publié en version.** Pi .85, Pi 3 B, carte I2S
WM8804 en principale et PCM2704 en USB, 48 kHz : avec un tampon de 192 / 64, la carte USB n'avait que 3 ms de réserve et perdait des
paquets de 1 ms, sans manque compté ; chaque perte demandait ensuite environ 48 rattrapages. En une minute sous la même charge : 3 pertes
et 317 rattrapages avec l'ancien moteur, 0 et 124 avec le nouveau (environ 2,2 par seconde : l'écart d'horloge seul). Le moteur garde
maintenant 6 ms au moins à une carte USB, et la page ne descend plus sous 384 / 128 en passant de 96 à 48 kHz. CI verte. Reste :

- [x] contrat relevé localement dans AP-Plugins et contrôle de cohérence/essais relancés le 02/01/2027 ;
- [x] moteur et page installés sur le Pi .85 depuis `40bc343` ; réglages conservés à 48 kHz et 384 / 128 ;
- [ ] écoute longue de la carte USB : aucune écoute physique n'a été faite ; identifier la chaîne d'écoute avant l'essai.

HiFiBerry DAC8x (Pi 5), cartes USB 5.1 et 7.1 : ordre des voies, noms dans la matrice, réglage `RX_CHANNELS` depuis
la page web.

## 9. Relecture des plugins repris d'AudioPiTx

Analyse audio, égaliseurs, infrarouge, alerte, WLED : textes et réglages pensés pour un récepteur, essais avec les
zones (aujourd'hui, les plugins voient la zone 1).

## 10. Plugins propres au récepteur

- relais ou prise connectée de l'ampli (allumé quand une zone joue) ;
- ~~surface MIDI~~ : fait (plugin `midi`, repris d'AudioPiTx : zones, sources A, B et C, égaliseurs) ;
- enregistreur du son reçu (clé USB).

## 11. Égaliseurs par zone et par voie

Fait : égaliseurs en service zone par zone (onglet Console), correcteur graves / médiums / aigus par source dans
chaque zone. À faire : réglages des égaliseurs propres à chaque zone, et correction de pièce par voie de sortie
(paramétrique ou FIR).

## 12. Wiki de documentation

Fait (2026-12-31) : [wiki](https://github.com/AlexandreLuce/AudioPiRx/wiki) complété, README réduit à la présentation et à
l'installation. Pages : installation, matériel, matrice et systèmes actifs, accès et sécurité, sources et latence,
Sendspin, console, plugins, mises à jour, dépannage, fonctionnement interne, développement.
Reste : câblage des DAC, réglage pas à pas d'un système actif (retards, polarité, mesure).

## 13. Pré-écoute

Écouter une source (A, B ou C) ou une zone au casque, avant le niveau de la zone (PFL), sans toucher à ce que
jouent les zones :
- sortie de pré-écoute à part : prise casque du Pi, seconde carte USB ou deux voies libres du DAC (dans la matrice) ;
- bouton de pré-écoute par source et par zone dans l'onglet Console, volume du casque à part, une seule pré-écoute
  à la fois (ou mélange de plusieurs) ;
- touches de pré-écoute sur la surface MIDI (plugin `midi`) ;
- retard de la sortie de pré-écoute par rapport aux zones, si elle n'est pas sur la carte du DAC (deux horloges).

## 14. Raccordement à AP-Plugins

Fait : plugins et SDK déposés dans `plugins/` depuis AP-Plugins, avec leurs empreintes (`plugins/ap-plugins.json`) ;
`tests/test_ap_plugins.py` signale un plugin modifié ici. Publié dans la 0.4.1.

## 15. Améliorations communes avec AudioPiTx

Ajouté le 2026-12-31. Les deux moteurs ont des traitements de même origine : ce qui est trouvé ou amélioré d'un côté est
signalé à l'autre, et chaque projet modifie son propre dépôt. Les plugins et leur SDK restent dans AP-Plugins.

À chaque travail du cœur terminé ici : chercher le même défaut dans AudioPiTx et prévenir la session qui tient son cœur ;
de même, reprendre ici ce qu'elle annonce d'utile.

**Signalé à AudioPiTx** (2026-12-31) :
- limiteur : son gain reste bloqué à -0,017 dB après une première crête. Corrigé chez lui (4554cff) ;
- limiteur : recherche des crêtes vraies allégée ici, noté dans sa feuille de route ;
- fichier provisoire du Wi-Fi partagé par deux demandes simultanées (corrigé ici : 811d741) : noté dans sa feuille de route.

**À reprendre du chantier 43 d'AudioPiTx** (plan d'amélioration DSP ; dans son `main` depuis le 2026-12-31, 4554cff et 6c5604f) :
- [x] limiteur : crêtes vraies entre deux échantillons (True Peak), sur la branche `limiteur`. Plafonds de -1 et -0,1 dB tenus à 0,02 dB près
  (jusqu'à 3 dB au-dessus avant). Allégé ici : le filtre de mesure n'est calculé que là où il peut changer le gain, avec les mêmes crêtes
  retenues, vérifié trame par trame. Quatre limiteurs sur le Pi 3, vraie musique, en % d'un cœur, ancien puis nouveau : 96 kHz, 4,2 et
  5,0 sans gain, 5,2 et 8,1 poussé de 12 dB ; 48 kHz, 2,0 et 2,5, puis 2,6 et 4,8. Pire cas, bruit blanc poussé de 12 dB : 5,7 et 15,7 à 96 kHz ;
- [x] limiteur : signaux complexes, intermodulation, retour au son exact après une crête (`engine/test_dsp.c`) ;
- [x] Pi 2 : pas de crête vraie, échantillons seuls (consigne de l'utilisateur) ; pas essayé sur un vrai Pi 2 ;
- [x] moteur entier sur le Pi 3 (96 kHz, période 128, 3 minutes par cas) : musique, synthé, Bass33 et Beat88 à 300 bpm, délai et mixage en
  service, limiteur allumé et son poussé jusqu'à 23 dB de réduction. Une zone : charge 31 puis 33 % (ancien, nouveau), pire période 83 puis
  92 %, aucune coupure. Quatre zones : 50 puis 53 %, trois coupures de chaque côté, périodes au-delà de 100 % 89 puis 244 fois
  sur 3599 relevés : trop pour un Pi 3, déjà avec l'ancien limiteur ;
- [x] limiteur : échantillons seuls, comme sur un Pi 2, quand plusieurs zones ont du son traité à 88,2 kHz ou plus (`eq_lim_share`). Même
  retard, même rampe de gain : le passage ne s'entend pas (essais dans `engine/test_dsp.c`). Quatre limiteurs seuls sur le Pi 3 à 96 kHz :
  9,3 puis 6,0 % d'un cœur sur la musique à +12 dB, 15,7 puis 6,5 % sur du bruit. Moteur entier à quatre zones,
  même essai que ci-dessus, deux fois 150 s par moteur en alternance, ancien puis nouveau : charge 50 et 51 %, périodes au-delà de 100 %
  2,8 et 3,4 % des relevés (6,8 % avec le calcul complet, mesuré plus tôt), pire période 142 et 138 %, coupures 3 et 4. Le limiteur ne
  coûte donc presque plus rien de plus, mais quatre zones traitées à 96 kHz avec trois instruments restent trop pour un Pi 3 ;
- [ ] facteur de crête dans la page (`crestRender` de sa `vumetres.js`) ; distorsion en conditions réelles : mesurée chez AudioPiTx seulement ;
- [ ] filtres : balayage fin, pôles et zéros, stabilité des cascades, par un calcul indépendant du moteur (son
  `engine/test_filtres.c`, dont les fonctions de mesure sont à adapter), appliqué aussi à ce
  qui est propre à AudioPiRx (filtres de voies de `dsp.h`, correcteur par source de `mix.h`) ;
- [ ] phase : réponse et retard de groupe de chaque filtre et des cascades, transitions.

**À faire ici** :
- [ ] claquement quand un filtre change de réglage pendant la lecture (piste d'AudioPiTx) : **corrigé, essayé sur le Pi et
  fusionné dans `main`** (2026-12-31), pas encore publié. Mémoire des filtres refaite (égaliseurs, correcteur par source, filtres de voies) et
  fréquences de coupure qui glissent. Mesuré dans le moteur en marche sur le Pi 3 (96 kHz), 10 bandes de -12 à +12 dB, son de
  100 Hz à -20 dBFS : crête de -69 dBFS au-dessus de 4 kHz au lieu de -31 ; à 1 kHz, -46 au lieu de -30. Coupures des voies : -83 au
  pire au lieu de -33, vérifiées par `engine/test_dsp.c` seulement (PC et Pi). Charge : 6,9 % d'un cœur au lieu de 6,5 ;
- [x] essai « régime établi » (`tests/test_engine.py`) : échouait au hasard, 1 fois sur 72, avec ou sans la correction du claquement.
  Il attendait 20 s que la réserve se centre ; partie jusqu'à 31 ms trop haut, elle met jusqu'à 32 s à redescendre (une trame par
  période de 1024). Attente portée à 40 s, calculée, avec la même exigence sur le son ; le message dit maintenant si les rattrapages durent ;
- [ ] départ de VBAN mieux centré, comme Sendspin (`lead` dans `src_take`) : rien à rattraper ensuite, au lieu de 30 s de glissements au
  pire (inaudibles, mais le son n'est pas au bit près pendant ce temps) ;
- [x] indicateurs de bandes (`bandmeter.h`, calcul en `float`) : le niveau d'un plateau grave réglé vers 20 Hz était faux de 0,4 dB à 88,2 kHz
  et de 1,3 dB à 192 kHz ; 0,13 et 1 dB après correction (branche `limiteur`). Affichage seulement, le son n'était pas touché ;
- [x] essai du limiteur : après une crête dans un son qui continue, retour au bit près (branche `limiteur`) ;
- [ ] référence de charge à refaire avant d'ajouter du calcul au limiteur (voir « Mesure de charge en CI », chantier 1).

## 16. Mixage et diffusion multizone

- [x] sélecteur de zone pour le plugin Mixage (AudioPiRx ; contrat relevé dans AP-Plugins) ;
- [x] dans les listes de sources des cartes de zone, n'afficher que les sources en marche ;
- [x] bargraph Master par zone : ne pas reprendre le traitement dans le niveau affiché ;
- [x] trois flux VBAN indépendants ;
- [x] conversion indépendante des flux VBAN 2/3 quand leur fréquence diffère de celle du moteur ;
- [x] pouvoir écouter une même source sur plusieurs zones en même temps.
