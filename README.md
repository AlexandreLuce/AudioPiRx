# AudioPiRx : récepteur audio réseau multiprotocole (Raspberry Pi + DAC)

[![CI](https://github.com/AlexandreLuce/AudioPiRx/actions/workflows/ci.yml/badge.svg)](https://github.com/AlexandreLuce/AudioPiRx/actions/workflows/ci.yml)
[![Licence MIT](https://img.shields.io/badge/licence-MIT-blue)](LICENSE)
![Raspberry Pi 3 à 5](https://img.shields.io/badge/Raspberry%20Pi-3%20%C2%B7%204%20%C2%B7%205%20%C2%B7%20Zero%202-c51a4a?logo=raspberrypi&logoColor=white)
![Raspberry Pi OS trixie](https://img.shields.io/badge/Raspberry%20Pi%20OS-trixie-a22846)
![Music Assistant](https://img.shields.io/badge/Music%20Assistant-Sendspin%20%C2%B7%20Snapcast%20%C2%B7%20AirPlay%20%C2%B7%20DLNA-18bcf2)
![Sorties](https://img.shields.io/badge/sorties-2%20%C3%A0%208%20voies%20%C2%B7%20S%2FPDIF%20%C2%B7%20AC--3%205.1-2dd4bf)

**Le pendant d'[AudioPiTx](https://github.com/AlexandreLuce/AudioPiTx) : le son du réseau vers vos enceintes.** Un
Raspberry Pi et un DAC reçoivent VBAN (AudioPiTx, Voicemeeter), Music Assistant (Sendspin), Snapcast, AirPlay, DLNA
et Bluetooth, et les envoient vers 2 à 8 voies. En stéréo, en mono, en système actif 2, 3 ou 4 voies filtré sur le Pi,
avec un caisson, ou en plusieurs **zones** : Music Assistant dans le salon sur une paire de voies, le téléphone en
Bluetooth sur la terrasse sur une autre, en même temps.

<p align="center">
  <img src="docs/img/console-zone.png" width="780" alt="AudioPiRx, onglet Console : une zone avec ses sources A, B et C (niveau, graves, médiums, aigus), le master, et les interrupteurs Traitements et Limiteur de la zone">
</p>
<p align="center">
  <img src="docs/img/egaliseur-parametrique.png" width="780" alt="Égaliseur paramétrique : courbe de réponse des quatre bandes et de leur somme, points à déplacer, niveau mesuré dans chaque bande">
</p>
<p align="center">
  <img src="docs/img/egaliseur-10-bandes.png" width="780" alt="Égaliseur 10 bandes : un bargraphe de niveau par bande, à côté de chaque curseur">
</p>
<p align="center">
  <img src="docs/img/mixage.png" width="780" alt="Plugin Mixage : voies Source A, Source B, Source C et Sirène avec leurs départs vers le filtre, le délai, l'écho et la réverbération, puis les retours des effets">
</p>
<p align="center">
  <img src="docs/img/sirene-8-bits.png" width="780" alt="Sirène dub et ses huit sons 8 bits">
</p>
<p align="center">
  <img src="docs/img/interface-statut.png" width="385" alt="Onglet Statut : zones, sources, voies du DAC et mesures du Raspberry Pi">
  <img src="docs/img/interface-sortie.png" width="385" alt="Onglet Sortie et zones : chaîne audio, carte son, fréquence de sortie, zones activées, matrice de sortie et réponse des filtres">
</p>
<p align="center">
  <img src="docs/img/interface-plugins.png" width="385" alt="Onglet Plugins : catalogue, installation et mise à jour">
  <img src="docs/img/interface-systeme.png" width="385" alt="Onglet Système : mises à jour, sauvegarde, accès à la page, Wi-Fi">
</p>

> **Version 0.4.0 (préversion), essais sur deux Raspberry Pi 3.** Installation, moteur sur un DAC USB 16 bits et sur
> une carte I2S analogique + optique (PCM5122 + WM8804), les deux cartes jouant ensemble, page protégée par mot de
> passe, Sendspin (Music Assistant), AirPlay, DLNA, Snapcast, égaliseurs, filtre et effets ont tourné sur un Pi 3 B ; le
> traitement du son et la latence sont vérifiés par des tests automatiques
> ([CI](https://github.com/AlexandreLuce/AudioPiRx/actions)). Restent à valider : rattrapage d'horloge sur de longues
> écoutes, Bluetooth, Spotify, encodeur AC-3 (voir la [feuille de route](TODO.md)).
>
> Nouveautés de chaque version : [journal](CHANGELOG.md). [Vos essais sont les bienvenus](https://github.com/AlexandreLuce/AudioPiRx/issues/new/choose).

## Points forts

- 📡 **Toutes les sources, une seule sortie** : **Sendspin** (le lecteur natif de Music Assistant, synchronisé avec
  ses autres lecteurs, son intact lu directement par le moteur ; **trois lecteurs** sur le même Pi, à mélanger comme
  trois platines), VBAN (AudioPiTx, Voicemeeter), Snapcast
  (multipièce synchronisé, Music Assistant), AirPlay (iPhone, Mac), DLNA (Windows, BubbleUPnP, Music Assistant),
  Bluetooth (A2DP, appairage sans code). La dernière source qui se met à jouer prend la main.
- 🏠 **Jusqu'à 4 zones en même temps** (nombre de zones activées choisi dans l'onglet Sortie) : chaque zone écoute
  sa source (auto ou imposée) et jusqu'à deux autres mélangées, a son volume, et alimente ses voies du DAC. Exemple : zone 1 Music Assistant par Snapcast sur les voies 1-2, zone 2 Bluetooth sur les voies 3-4.
- 🎚️ **Console de mixage** (onglet Console, comme celle d'AudioPiTx) : par zone, trois sources A, B et C (B et C
  mélangées à A, par exemple les annonces d'un téléphone sur la musique, et mises en service ou hors service d'un
  clic), chacune avec son niveau et son **correcteur graves / médiums / aigus** (100 Hz, 1 kHz, 10 kHz, ±12 dB), un
  fader master gradué en dB, des vumètres et la sourdine ; égaliseurs, filtres, sirène, délai et écho en boutons
  rotatifs et faders, en service zone par zone (« Traitements »), avec trois préréglages (cinq pour l'écho)
  enregistrés d'un appui sur Rec. **Limiteur** par zone (plafond à -1 dBFS, 1,3 ms d'avance, interrupteur « Limiteur »
  de chaque zone, que ses traitements soient en service ou non), toujours en service quand un traitement agit, et LED de
  saturation au-dessus du fader master. Une source Sendspin a son bouton **lecture / pause**, qui pilote son lecteur
  dans Music Assistant.
  Cartes déplaçables et repliables, zones affichées au choix. Mélange sans clic (gains qui glissent en 10 ms, source
  retirée en fondu), arrondi doux au-delà de -1 dBFS au lieu d'un écrêtage quand aucun traitement ni limiteur n'agit. Transitions sans clic :
  changement de source d'une zone en fondu (l'ancienne descend, la nouvelle entre quand sa réserve est prête), son
  qui manque ou qui reprend en fondus de 2 ms, arrêt du moteur en fondu de 5 ms.
- 🎛️ **Matrice de sortie** : chaque voie du DAC (2 à 8) se branche d'un clic sur G, D ou G+D d'une zone, avec sa bande
  (passe-haut, passe-bas), son gain, son retard (alignement temporel, au 1/48 de ms), sa polarité et un filtre
  subsonique. Filtres **Linkwitz-Riley** 12, 24 ou 48 dB/octave, découpés en arbre : la somme des voies reste plate.
  Modèles prêts : stéréo, mono, mono 2 voies, 2.1, stéréo 2, 3 ou **2 × 4 voies**, 2 à 4 zones stéréo.
- 🔊 **Sorties** : DAC I2S (HiFiBerry DAC, DAC+, DAC8x 8 voies sur Pi 5…), carte USB (jusqu'à 7.1), S/PDIF optique
  ou coaxial en stéréo, ou **optique multicanal en Dolby Digital 5.1** (G, D, Sub… encodé sur le Pi) vers un ampli
  home-cinéma.
- ⚡ **Latence minimale** : 5,3 ms de retard dans le DAC (tampon de 8 ms, sources lues au dernier moment), **VBAN direct** (lu par le moteur sans passer par ALSA : réserve
  contre la gigue de 10 ms sur un réseau filaire), réserves **adaptatives** qui grandissent seules si le réseau
  faiblit et redescendent ensuite, filtres sans retard (IIR), priorité temps réel, mémoire verrouillée. Retard réel
  affiché par zone.
- 🎚️ **BitPerfect** : en stéréo, une zone, 0 dB et sans filtre, la sortie est identique au son reçu au bit près.
- 🧩 **Plugins** (mêmes plugins et même kit qu'AudioPiTx), rangés par rôle : égaliseur paramétrique 4 bandes,
  égaliseur 10 bandes et **égaliseur automatique**, **deux filtres résonants** avec kills d'isolateur (balayage DJ),
  **sirène dub** jouable en direct, **délai analogique** (écho à bande ou BBD), écho et réverbération, analyse audio
  (spectre, niveaux), télécommande infrarouge (l'ampli s'allume quand le son arrive), alerte Home Assistant quand le
  son arrive ou se tait, rubans LED WLED au rythme de la musique… ou les vôtres, chacun dans un service isolé. **Surface MIDI** : un contrôleur USB (MPK mini, APC mini, nanoKONTROL2, Launch Control XL,
  X-Touch…) règle les volumes, les sources A, B et C et leurs niveaux, les égaliseurs, les filtres et leurs kills, la
  sirène et les effets.
- 🖥️ **Interface d'AudioPiTx** : mêmes onglets (Console, Statut, Sortie & zones, Plugins, Système), pastilles d'état
  dans l'en-tête, sections repliables. Onglet **Système** : moteur audio (démarrer, arrêter), Raspberry Pi
  (redémarrer, éteindre), services, **Wi-Fi** avec point d'accès de secours, mises à jour, sauvegarde et
  restauration de la configuration, valeurs réelles du DAC et journal.
- 🪶 **Léger et réglé en direct** : moteur en C compilé pour le processeur du Pi, calcul par blocs (bandes à 0 dB et
  silence non calculés : 5 % d'un cœur de Pi 3 au repos, 13 % avec égaliseurs, filtre, écho et réverbération), page
  web sans dépendance, réglages appliqués sans clic (fondus de
  10 ms), enregistrés 2 s après le dernier changement (peu d'écritures sur la carte SD).

## Latence

Retard ajouté par AudioPiRx entre l'arrivée du son sur le Pi et la sortie du DAC (48 kHz, réglages par défaut) :

| Source                         | Réserve (minimum, adaptative)             | DAC   | Total     |
|--------------------------------|-------------------------------------------|-------|-----------|
| **VBAN direct** (flux à 48 kHz) | 10 ms (réseau filaire ; Wi-Fi : grandit seule) | 5,3 ms | **≈ 15 ms** |
| VBAN à une autre fréquence     | 10 ms + tampon ALSA 16 ms + Loopback 8 ms | 5,3 ms | ≈ 39 ms   |
| Snapcast, AirPlay, DLNA        | Loopback 8 ms                             | 5,3 ms | ≈ 13 ms (*) |
| Bluetooth                      | Loopback 8 ms + bluealsa-aplay 100 ms     | 5,3 ms | ≈ 113 ms (*) |

(*) S'y ajoute le retard propre au protocole, que AudioPiRx ne maîtrise pas : Snapcast et AirPlay retardent
volontairement le son (environ 1 s et 2 s) pour jouer au même instant dans toutes les pièces, en compensant le
retard du récepteur (`SNAPCAST_LATENCY`) ; le Bluetooth A2DP ajoute 100 à 200 ms selon le téléphone.

Le tampon du DAC fait 8 ms (3 périodes de 2,7 ms). Le moteur attend que la carte libère une période, lit alors les
sources, calcule et écrit aussitôt : le son lu n'a plus que deux périodes devant lui, 5,3 ms.

Le DAC est l'horloge maîtresse. L'écart d'horloge avec chaque source est rattrapé sans rééchantillonner : en
accélérant ou ralentissant très légèrement sa sous-voie du Loopback (±0,2 % au plus) ou, pour VBAN direct, en glissant
d'une trame de loin en loin (environ 15 par seconde pour 300 ppm d'écart). La trame ajoutée ou retirée est répartie
sur 1024 trames (21 ms) par une interpolation à sinus cardinal : l'écart au son idéal reste sous -90 dB, et entre deux
glissements le son passe au bit près. Le lecteur Sendspin fait de même (trou dans le flux : fondus de 2 ms).

Réactivité mesurée sur un Pi 3 B : un réglage de la page s'entend 6 ms après son écriture (plus le tampon du DAC) ;
au départ d'un morceau, 10 à 15 ms sont perdues sur une source imposée passant par le Loopback, 20 à 50 ms quand la zone
est en Auto ; rien sur VBAN direct et Sendspin. À mesurer chez vous : `sudo python3 tools/reactivite.py`.

En cas de craquements (Pi Zero chargé, carte USB capricieuse) : `RX_BUFSIZE=1024` et `RX_PERIOD=256` dans
`/etc/default/audiopirx` (21 ms de tampon).

## Comment ça marche

```
 VBAN ─────────────── audiopirx-vban ── anneau partagé (VBAN direct) ───────────────┐
 Snapcast ─ snapclient ──────┐                                                       │
 AirPlay ── shairport-sync ──┤  pcm audiopirx_<source>   ┌──────────────── audiopirx-engine ────────────────┐
 DLNA ───── gmediarender ────┼─► ALSA Loopback ─────────►│ zones 1 à 4 ─► égaliseurs ─► matrice ─► DAC ────►│─► I2S / USB
 Bluetooth ─ bluealsa-aplay ─┘   (une sous-voie chacune)  │ (source auto     (plugins)    2 à 8 voies          │   S/PDIF
                                                          │  ou imposée)     │            LR 12/24/48, retard  │   AC-3 5.1
                                                          └──────────────────┼──────────────────────────────────┘
                                                                  flux commun (zone 1) ─► plugins : analyse, WLED…
```

- **Une sous-voie du Loopback par source** : tous les lecteurs jouent en même temps, chacun dans la sienne ; le moteur
  sait lesquels ont du son et choisit la source de chaque zone, sans couper ni relancer les lecteurs.
- **Le moteur** lit les sources, applique les égaliseurs, puis la matrice de sortie (filtres en arbre : pour chaque
  groupe de voies d'une même entrée, chaque coupure est un passe-haut, un passe-bas ou un passe-tout, ce qui garde la
  somme plate et en phase), et écrit dans le DAC.
- **La page web** (port 80) règle tout en direct ; le moteur relit ses réglages toutes les 10 ms.

## Matériel

- **Raspberry Pi** 3, 4, 5 ou Zero 2 W, Raspberry Pi OS Lite **trixie** (32 ou 64 bits).
- **DAC** :
  | Sortie (`RX_OUTPUT`)  | Matériel                                                        | Voies (`RX_CHANNELS`) |
  |-----------------------|-----------------------------------------------------------------|-----------------------|
  | `i2s`                 | HiFiBerry DAC / DAC+ (overlay `hifiberry-dac`, `hifiberry-dacplus`), cartes PCM5102A | 2 |
  | `i2s`                 | HiFiBerry DAC8x sur Pi 5 (`hifiberry-dac8x`)                    | 8 |
  | `usb`                 | carte son USB (stéréo, 5.1, 7.1)                                 | 2, 6 ou 8 |
  | `spdif`               | HiFiBerry Digi, JustBoom Digi… (optique ou coaxial, PCM)         | 2 |
  | `ac3`                 | même carte S/PDIF, **Dolby Digital 5.1** encodé sur le Pi (plugin ALSA a52, 640 kb/s) | 6 |

  La carte se choisit aussi dans la page (onglet **Sortie**, « Carte son ») : cartes courantes (HiFiBerry DAC, DAC+,
  DAC2 HD, Digi, Digi+ Pro ; Raspberry Pi DAC+ / DAC Pro / DigiAMP+ ; JustBoom DAC et Digi ; Allo Boss et DigiOne ;
  petites cartes PCM5102A), carte USB, sortie HDMI ou prise casque du Pi. La page montre les cartes présentes, leurs
  sorties (analogique, optique, coaxiale, HDMI), formats et voies, écrit l'overlay dans `config.txt` (redémarrage
  proposé) ou relance le moteur tout de suite. Sur les petites cartes USB à puce TI **PCM2704 / PCM2706**, la sortie
  optique recopie la sortie analogique (même son, 16 bits, 48 kHz au plus).

  **Carte I2S posée mais pas encore déclarée** : le bouton « Rechercher une carte I2S sur le connecteur » allume le
  bus I2C et repère les puces (PCM512x en 0x4c / 0x4d, WM8804 en 0x3a / 0x3b, EEPROM d'une carte HAT), puis propose
  la carte courante qui convient. Les cartes à **deux puces PCM5122 (0x4c) + WM8804** (sorties analogique et optique
  ensemble, sans EEPROM) ont leur modèle : l'overlay `hifiberry-digi` pilote le WM8804, qui fournit les horloges, et
  le PCM5122 est réveillé à chaque démarrage du moteur (`DAC_PCM512X=0x4c`, `audiopirx_dac.py --wake` : sortie de
  veille, PLL sur l'horloge BCK). Le même son part alors sur les deux sorties. Changer de carte relance le moteur ;
  le Pi n'est redémarré que si la carte choisie n'est pas encore chargée.

  **Plusieurs cartes en même temps** (« Jouer aussi sur d'autres cartes ») : jusqu'à trois cartes supplémentaires
  (USB, HDMI, prise casque, ou une carte I2S si le DAC principal n'en est pas une : le Pi n'a qu'un bus I2S)
  reçoivent les voies de la matrice qui suivent celles du DAC, 8 voies en tout (`DAC_EXTRA`, par exemple
  `hw:CARD=DAC,DEV=0:2`). Une zone, un caisson ou une autre pièce se branche alors sur une autre carte, depuis la
  matrice. Le DAC principal donne l'horloge ; chaque carte supplémentaire a son quartz, son écart est rattrapé en
  douceur (glissement d'une trame réparti sur 21 ms, environ deux par seconde entre une carte I2S et une carte USB) et sa réserve est tenue à ±0,5 ms de celle du DAC : les sorties restent alignées (le retard de chaque voie de
  la matrice affine si besoin). Une carte supplémentaire absente ou débranchée ne coupe jamais le son des autres ; le
  moteur la rouvre seul dès qu'elle revient.

  **Fréquence de sortie** : 44,1, 48 ou 96 kHz, au choix dans l'onglet Sortie (`RX_RATE`), en 24 bits sur une carte I2S
  ou S/PDIF. Moteur et sources sont relancés (quelques secondes de silence), le tampon garde sa durée, et si la carte
  refuse la fréquence, l'ancienne revient seule. Une fréquence qu'une des cartes choisies ne sait pas jouer est grisée
  (les cartes PCM2704 s'arrêtent à 48 kHz, l'AC-3 aussi). 96 kHz sert aux morceaux haute résolution ; les autres sources
  sont converties (résidu sous -119 dB, un tiers d'un cœur de Pi 3 pour DLNA ou Snapcast), sans gain à en attendre.
  VBAN n'est lu en direct qu'à la fréquence de sortie.
  Les traitements coûtent deux fois plus de calcul à 96 kHz qu'à 48. Sur un Pi 3, tous allumés : 28 % d'un cœur pour une
  zone à 96 kHz, 48 % pour quatre zones à 48 kHz, 98 % pour quatre zones à 96 kHz (trop : le son décrocherait).

  **Sorties séparées** : sur la carte PCM5122 + WM8804, la page propose « analogique + optique », « analogique seule »
  ou « optique seule » (`DAC_OUTPUTS`). La sortie coupée se tait sans arrêter le son : sourdine douce du PCM5122, ou
  émetteur S/PDIF du WM8804 branché sur son récepteur vide ; réappliqué à chaque démarrage du moteur. Sur une carte
  USB PCM2704 / PCM2706, les deux sorties sont câblées ensemble : elles ne se séparent pas. Les cartes USB affichent
  leur port (deux cartes identiques restent distinctes) ; la détection est gardée en mémoire tant que la liste des
  cartes ne change pas, et le bus I2C n'est relu que sur demande.

  En AC-3, l'ordre des voies est celui d'ALSA : avant G, avant D, arrière G, arrière D, centre, **Sub (LFE)** ; le
  modèle 2.1 place le caisson sur la voie 6. Le volume se règle alors sur l'ampli, et la qualité est celle du Dolby
  Digital (compression avec pertes) : pour de la stéréo seule, préférez `spdif`.

## Installation

```sh
sudo apt install -y git
git clone https://github.com/AlexandreLuce/AudioPiRx.git
cd AudioPiRx
sudo nano conf/audiopirx.conf     # facultatif avant la 1re installation : DAC, sortie, voies, sources
sudo ./install.sh
sudo reboot
```

Puis ouvrez `http://<nom-du-pi>/` (ou son adresse IP). Les réglages du matériel sont dans `/etc/default/audiopirx`
(relancer `sudo ./install.sh` après un changement de DAC ou de sortie) ; tout le reste se règle dans la page.

**Accès à la page.** À la première ouverture, la page demande de choisir un mot de passe (8 caractères au moins), ou
de la laisser ouverte à tout le réseau local (choix à faire explicitement). Le Pi n'en garde qu'une empreinte scrypt,
dans `/var/lib/audiopirx-page/web-auth.json`. Chaque appareil reste connecté 30 jours après sa dernière visite
(cookie `HttpOnly`, `SameSite=Strict`), pages des plugins comprises ; après 5 essais faux, attente de 30 s, doublée à
chaque nouvel essai faux. Onglet Système, « Accès à la page » : changer ou retirer le mot de passe, déconnecter les
autres appareils. Les scripts (Home Assistant…) s'identifient en HTTP « Basic » avec le même mot de passe. Mot de
passe oublié : `sudo python3 /opt/audiopirx-web/audiopirx_auth.py --reset`, puis rechargez la page. Un mot de passe
mis dans l'ancienne unité (`AUDIOPIRX_WEB_PASSWORD`) est repris à la mise à jour, puis retiré de l'unité.

**Page sans droits face au réseau.** Le port 80 est tenu par un frontal (`audiopirx-front`, utilisateur
`audiopirx-page`, sans autre droit que ce port) : nom d'hôte, portail captif, mot de passe, sessions. La page
elle-même (`audiopirx-web`) reste en root, car elle pilote les services, la carte son, les plugins et les mises à
jour ; mais elle n'écoute qu'un socket local ouvert au seul frontal, et ne reçoit que des requêtes admises. Autres
noms acceptés que l'adresse IP et le nom du Pi : `AUDIOPIRX_WEB_HOSTS`, par `sudo systemctl edit audiopirx-front`.

Une faille de sécurité ? Signalez-la en privé : voir [SECURITY.md](SECURITY.md).

L'installation compile le moteur, installe les lecteurs des sources demandées (`snapclient`, `shairport-sync`,
`gmediarender`, `bluez-alsa-utils`), charge le module `snd-aloop`, déclare le DAC dans `/boot/firmware/config.txt`,
crée `/etc/alsa/conf.d/60-audiopirx.conf` et les services `audiopirx-*`.

**Réglages d'usine.** Onglet Système, carte « Sauvegarde » : sources, zones, mixage, matrice, égaliseurs, filtre et
effets reviennent aux valeurs d'installation et les plugins sont retirés ; la carte son, le Wi-Fi, l'accès à la page,
les mises à jour et les appairages Sendspin sont gardés (mot de passe de la page redemandé).

**Désinstallation.** `sudo ./uninstall.sh` (depuis le dossier du dépôt) retire services, plugins, programmes,
réglages ALSA, module Loopback, bloc du DAC dans `config.txt` (audio du Pi rallumé, copie
`config.txt.avant-desinstallation`), point d'accès de secours, utilisateurs et réglages ; `--garder-reglages` garde
réglages, mot de passe et identité Sendspin pour une réinstallation. Les paquets apt et les réseaux Wi-Fi connus
restent. Redémarrer ensuite.

## Exemples

**Music Assistant dans le salon, téléphone sur la terrasse** (DAC 4 voies ou plus) : onglet Sortie & zones, modèle
« 2 zones stéréo » ; onglet Console, zone 1 en Auto, zone 2 sur Bluetooth. Dans Music Assistant, ajoutez le fournisseur de
lecteurs Snapcast (ou AirPlay, ou DLNA) : le Pi y apparaît sous le nom `RX_NAME`.

**Enceintes actives 2 voies + caisson** (DAC8x) : modèle « Stéréo 2 voies », puis branchez la voie 7 sur G+D de la
zone 1, passe-bas à 80 Hz, et réglez le passe-haut des voies de grave à 80 Hz : le caisson et les graves partagent
leur coupure. Alignez les haut-parleurs avec le retard (1 ms = 34 cm).

**Ampli home-cinéma par câble optique** : `RX_OUTPUT=ac3`, `RX_CHANNELS=6`, `SPDIF_CARD=<carte>` dans
`/etc/default/audiopirx`, `sudo ./install.sh`, puis modèle « 2.1 » et coupure du caisson à votre goût.

**Music Assistant avec Sendspin** : laissez `SENDSPIN_ENABLED=1` ; Music Assistant trouve le lecteur seul (nom
`SENDSPIN_NAME`) et le synchronise avec ses autres lecteurs Sendspin. Le son arrive à la fréquence du moteur, sans
rééchantillonnage ni Loopback, et sort à l'heure demandée par le serveur (environ 33 ms de retard dans AudioPiRx,
compensés par Music Assistant). Volume et sourdine de Music Assistant sont appliqués sur le Pi.

**Trois lecteurs Music Assistant mélangés** : le Pi annonce trois lecteurs Sendspin, chacun avec son identité, et
chacun est une source d'AudioPiRx :

| Lecteur dans Music Assistant (nom par défaut) | Source dans AudioPiRx | Réglages (`/etc/default/audiopirx`) | Port |
|-----------------------------------------------|-----------------------|-------------------------------------|------|
| AudioPiRx 1                                   | Sendspin 1 (`sendspin`)  | `SENDSPIN_ENABLED`, `SENDSPIN_NAME`   | 8928 |
| AudioPiRx 2                                   | Sendspin 2 (`sendspin2`) | `SENDSPIN2_ENABLED`, `SENDSPIN2_NAME` | 8929 |
| AudioPiRx 3                                   | Sendspin 3 (`sendspin3`) | `SENDSPIN3_ENABLED`, `SENDSPIN3_NAME` | 8930 |

Onglet Console, zone 1 : source A sur « Sendspin 1 », source 2 (B) sur « Sendspin 2 », source 3 (C) sur
« Sendspin 3 ». Ce que joue chaque lecteur de Music Assistant arrive sur sa tranche, avec son niveau et son correcteur ;
le bouton lecture / pause de la tranche lance ou met en pause la file de ce lecteur dans Music Assistant. Ne groupez pas
les trois lecteurs dans Music Assistant : groupés, ils jouent le même morceau. Un Pi mis à jour garde son lecteur
(nom, appairage, réglages de zone) : c'est le lecteur 1. Un lecteur dont vous n'avez pas besoin s'arrête dans
l'onglet Statut et disparaît de Music Assistant.

**Annonces sur la musique** : onglet Console, zone 1, source 2 (B) sur « Bluetooth » : le téléphone se mélange à la
musique ; les boutons Niveau A et Niveau B dosent les deux, le correcteur de B éclaircit la voix (graves −6, médiums +3).

**Liaison AudioPiTx → AudioPiRx** (platine vinyle dans une autre pièce) : VBAN à 48 kHz des deux côtés ; le flux part
en VBAN direct, environ 15 ms de bout en bout dans AudioPiRx.

## Plugins

Les plugins fournis et leur kit sont communs avec AudioPiTx et se modifient dans
[AP-Plugins](https://github.com/AlexandreLuce/AP-Plugins) ; ceux de `plugins/` en sont générés, ne pas les changer ici.

Onglet Plugins de la page : installation depuis le catalogue (fourni avec AudioPiRx) ou depuis une archive ZIP.
Une archive venue d'une adresse est d'abord examinée sans rien installer : nom, version, droits demandés, paquets
Debian et dépendances Python, empreinte SHA-256 ; elle n'est installée (ces octets-là) qu'après confirmation. Les
paquets Debian d'un plugin hors catalogue doivent figurer dans une liste connue (`APT_ALLOWED` de
`web/audiopirx_plugins.py`, plus ceux des plugins fournis) : apt tourne en root. Une case de l'onglet interdit tout
plugin hors catalogue (`PLUGIN_URL_INSTALL=0` dans `/etc/default/audiopirx`) ; la rouvrir demande le mot de passe.
Égaliseurs, filtres et effets sont calculés par le moteur, dans chaque zone dont l'interrupteur « Traitements » est
allumé, tant que leur plugin est activé. Chaîne : paramétrique, 10 bandes, deux filtres, sirène, délai, écho,
réverbération, puis le limiteur (à -0,1 dBFS dès qu'un traitement agit, à -1 dBFS et sur tous les sons de la zone avec
son interrupteur « Limiteur », même si ses traitements sont hors service). Un traitement éteint ne coûte rien et ne touche
pas au son. La sirène ne sonne que sur un geste : elle se tait seule si la page ou la surface MIDI disparaît.
Avec le plugin Mixage en service, les effets ne se suivent plus : chaque source de la zone et la sirène ont leurs départs
vers le filtre, le délai, l'écho et la réverbération, qui reviennent chacun par leur propre fader. Un seul réglage sert à
toutes les zones traitées, chacune avec ses sources ; les départs sont pris avant les égaliseurs.
Chaque plugin tourne dans son propre service, sans droits, et lit le son de la zone 1 (après les égaliseurs) dans le
flux commun `/run/audiopirx/audio`. Le kit (`plugins/sdk/audiopirx_plugin.py`) et le format des plugins sont ceux
d'AudioPiTx.

| Plugin                    | Rôle                                                                            |
|---------------------------|---------------------------------------------------------------------------------|
| Égaliseur paramétrique    | 4 bandes (plateaux grave et aigu), kill et bypass par bande, gain de sortie ; courbe à points glissables, niveau par bande |
| Égaliseur 10 bandes       | 31 Hz à 16 kHz, ±12 dB, niveau par bande                                         |
| Égaliseur automatique     | écoute la zone 1, compare à une courbe visée et règle l'égaliseur 10 bandes une fois |
| Filtre résonant           | deux filtres en série : passe-bas, passe-haut, passe-bande, 12 ou 24 dB/oct, résonance, kill, balayage DJ (MIDI) |
| Sirène dub                | sirène jouable en direct (oscillateur, modulation, glissé) et huit sons 8 bits de jeu vidéo, envoyés dans le délai et l'écho |
| Délai analogique          | écho à bande ou BBD : saturation, pleurage, auto-oscillation, tap tempo           |
| Écho et réverbération     | écho (ping-pong, tap tempo), réverbération 8 lignes, 5 préréglages               |
| Synthé analogique         | synthé monophonique dans l'esprit du Minimoog, joué au clavier d'un contrôleur MIDI USB (Akai MPK mini) ou à la souris, 8 préréglages ; sa façade est dans la console |
| Mixage                    | quatre voies (sources A, B et C, sirène) : fader, coupure, un départ vers chaque effet, un retour par effet, 3 préréglages |
| Analyse audio             | spectre, niveaux crête et RMS, page de mesure                                    |
| Télécommande infrarouge   | allume l'ampli quand le son arrive, l'éteint après un silence ; Home Assistant (MQTT) |
| Alerte de signal          | webhook Home Assistant quand le son arrive ou se tait                            |
| WLED Audio Sync           | rubans LED au rythme de la musique                                               |
| Surface de contrôle MIDI  | volumes, sourdines, sources A, B et C et leurs niveaux, égaliseurs, filtres et kills, sirène, sons 8 bits, délai, effets, mixage, limiteur, préréglages |

## Fichiers

| Chemin                               | Contenu                                                                 |
|--------------------------------------|-------------------------------------------------------------------------|
| `/etc/default/audiopirx`             | matériel, sources, latence (`conf/audiopirx.conf`)                      |
| `/etc/default/audiopirx-dsp`         | zones (sources, mixage, traitements, limiteur) et matrice de sortie (écrit par la page web) |
| `/etc/default/audiopirx-eq`          | égaliseurs, filtres, sirène, délai, écho et réverbération, mixage, limiteur |
| `/run/audiopirx-web/siren`           | déclenchement de la sirène (jamais enregistré)                          |
| `/run/audiopirx-web/chip`            | son 8 bits demandé, ou maintenu (jamais enregistré)                     |
| `/run/audiopirx-plugin-synth/voice`  | note et réglages du synthé pour le moteur (jamais enregistré)           |
| `/run/audiopirx-web/bands`           | niveaux par bande demandés au moteur : touché tant qu'une page les affiche |
| `/etc/default/audiopirx-update`      | mises à jour : vérification quotidienne, jeton GitHub (root seul)       |
| `/var/lib/audiopirx-page/web-auth.json` | accès à la page : empreinte du mot de passe, sessions (frontal seul) |
| `*.bak` à côté de chaque réglage     | copie de secours, reprise si le fichier est vide après une coupure      |
| `/var/lib/audiopirx/src`             | sources installées et précédentes (retour à la version d'avant)         |
| `/dev/shm/audiopirx-level`           | état, niveaux et charge du moteur, 20 fois par seconde (JSON)           |
| `/run/audiopirx/audio`               | flux commun pour les plugins                                            |
| `/run/audiopirx-vban/audio`          | VBAN direct                                                             |
| `/run/audiopirx-sendspin/audio`      | Sendspin 1, déposé juste à temps par le lecteur (`-sendspin2`, `-sendspin3` : lecteurs 2 et 3) |
| `/var/lib/audiopirx-sendspin`        | identité, appairages et volume du lecteur Sendspin 1 (`-sendspin2`, `-sendspin3`) |

## Mises à jour

Onglet **Système**, section « Mises à jour » (comme AudioPiTx) : une fois par jour au plus, et sur demande, le Pi demande
à GitHub la dernière version publiée et compare ses composants (page web, moteur, VBAN, Sendspin, SDK, plugins
fournis, d'après `release.json`) à ceux installés. **Installer la mise à jour** télécharge la version et lance
`install.sh` dans un service à part (`audiopirx-update`) : réglages gardés, son coupé une à deux minutes (Pi 3 :
≈ 110 s). Ensuite, la page doit répondre et le moteur tourner sans être relancé 15 s d'affilée ; sinon (ou si
`install.sh` s'arrête en route), la version d'avant est **réinstallée d'elle-même** et la page le signale. La version
d'avant reste sur le Pi (`/var/lib/audiopirx/src/previous`) : **Réinstaller la version précédente** y revient.

Tant que le dépôt est privé, GitHub demande un jeton : créez un jeton « fine-grained » limité à ce dépôt, droit
*Contents* en lecture seule, puis sur le Pi :

```bash
sudo sed -i 's/^UPDATE_TOKEN=.*/UPDATE_TOKEN="github_pat_…"/' /etc/default/audiopirx-update   # fichier lisible par root seul
```

Il n'est envoyé qu'à GitHub et n'apparaît jamais dans la page. Avant de publier une version :
`python3 web/audiopirx_update.py --manifest . release.json` (la CI vérifie que `release.json` est à jour).

**Archive vérifiée.** Chaque version publie son archive `audiopirx-vX.Y.Z.tar.gz` et son empreinte `SHA256SUMS`
(`tools/release-assets.sh vX.Y.Z --upload`) : le Pi vérifie l'empreinte avant de lancer `install.sh` et refuse une
archive abîmée ou modifiée. Pour exiger en plus une **signature** : une clé ed25519
(`ssh-keygen -t ed25519 -f ~/.ssh/audiopirx_release`) dont la clé publique va dans `conf/release-signers`, puis
`tools/release-assets.sh vX.Y.Z --key ~/.ssh/audiopirx_release --upload`. Dès que `install.sh` a copié une clé dans
`/etc/audiopirx/release-signers`, le Pi refuse toute version dont le `SHA256SUMS` n'est pas signé par elle. Une
version publiée avant les empreintes (0.2.3 et avant) s'installe encore, sans vérification, tant qu'aucune clé n'est
installée ; l'onglet Système indique la vérification prévue.

## Dépannage

Pour une demande d'aide : onglet **Système**, **Télécharger le diagnostic** (fichier texte : versions, réglages,
cartes son, services, journaux ; mots de passe, jetons, adresses IP et MAC retirés), à joindre au
[ticket](https://github.com/AlexandreLuce/AudioPiRx/issues/new/choose).

- **Pas de son** : onglet Statut, la source « joue » ? la zone l'écoute ? la voie du DAC a un rond allumé dans la
  matrice ? Journal : `journalctl -u audiopirx-engine -n 50`.
- **DAC USB débranché** : le moteur s'arrête, systemd le relance et il attend la carte (nouvel essai toutes les
  5 s), même rebranchée sur un autre port.
- **Moteur, source VBAN ou page figés** : chien de garde systemd (`WatchdogSec`) ; le moteur et VBAN font signe
  chaque seconde, la page s'interroge elle-même ; sans signe de vie (10 s, 60 s pour la page), relancés seuls.
- **Coupure de courant** : chaque réglage est forcé sur la carte SD (`fsync`) avec une copie `.bak` ; un fichier
  retrouvé vide au démarrage est remplacé par sa copie.
- **DAC introuvable** : overlay dans `/boot/firmware/config.txt` (`DAC_OVERLAY`), `aplay -l`, `DAC_DEVICE`.
- **Craquements** : « Incidents » de l'onglet Statut ; augmentez `RX_BUFSIZE` / `RX_PERIOD`.
- **VBAN haché en Wi-Fi** : la réserve grandit seule (affichée dans Sources) ; pour partir plus haut, `VBAN_LATENCY=40`.
- **Snapcast décalé par rapport aux autres pièces** : `SNAPCAST_LATENCY` = retard de la zone affiché dans Statut.

## Développement

```sh
gcc -O2 -Wall -o test_dsp engine/test_dsp.c -lm && ./test_dsp     # filtres, matrice, zones, égaliseurs, latence
python3 tests/test_web.py                                         # réglages de la page web
python3 tests/test_api.py                                         # page de bout en bout : adresses, refus, accès
python3 tests/test_plugins.py                                     # plugins : préréglages, surface MIDI, égaliseur automatique
python3 tests/test_engine.py ./audiopirx-engine ./audiopirx-vban  # moteur de bout en bout (Linux)
python3 tests/test_api.py --frontal                               # la même chose à travers le frontal (Linux)
python3 tests/test_browser.py                                     # page dans un navigateur (Playwright) ; 1280 ou 360 : une seule largeur
python3 tests/test_bench.py                                       # charge du son : temps, instructions (valgrind)
sudo python3 tools/reactivite.py                                  # sur le Pi en service : délai des réglages, départ, charge
```

La CI GitHub compile le moteur et la source VBAN avec `-Wall -Wextra -Werror` et lance ces tests à chaque envoi.
`test_engine.py` remplace le DAC par une sortie ALSA « file » vers un tube cadencé en temps réel et dépose le son
dans les anneaux VBAN et Sendspin : sortie au bit près, mixage A + B (+ C si `snd-aloop` est chargé), changement de
source, DAC absent puis apparu, chien de garde.
`test_bench.py` compte sous callgrind les instructions d'une période (256 trames) dans le cas simple et dans le plus
lourd que la page permette (4 zones à 3 sources, tous les traitements, 8 voies LR8) : un nombre
indépendant de la machine, comparé à `engine/bench_reference.txt` (échec au-delà de +10 %). Sur le Pi lui-même,
`gcc -O3 -fno-math-errno -mcpu=native -o bench_dsp engine/bench_dsp.c -lm && ./bench_dsp` donne la part du temps réel.

---

## English

**AudioPiRx** turns a Raspberry Pi with a DAC into a multi-protocol network audio receiver, the counterpart of
[AudioPiTx](https://github.com/AlexandreLuce/AudioPiTx). Sources: Sendspin (Music Assistant; three players on one Pi, mixable like three decks, each with a play/pause button), VBAN, Snapcast, AirPlay,
DLNA, Bluetooth. Up to **4 simultaneous zones** (each with its own source and volume) feed an **output matrix** of 2 to 8
DAC channels: stereo, mono, 2/3/4-way active crossovers (Linkwitz-Riley 12/24/48 dB/oct, flat-sum tree topology),
2.1, per-channel gain, delay, polarity and subsonic filter. Outputs: I2S DACs (incl. HiFiBerry DAC8x), USB, S/PDIF,
or **Dolby Digital 5.1 over optical** (on-Pi AC-3 encoding). Built for **minimal latency**: 8 ms DAC buffer (5.3 ms of delay), direct
shared-memory VBAN path (≈ 15 ms total on wired networks), self-adjusting jitter reserves, real-time priority, locked
memory. Bit-perfect in plain stereo. Mixing console with per-zone limiter. Plugin system shared with AudioPiTx (parametric,
10-band and automatic EQ, dual resonant filter with kills, dub siren, analog-style delay, echo and reverb, MIDI control
surfaces, analyzer, IR remote, Home Assistant webhook, WLED). Install: `sudo ./install.sh`, then open `http://<pi>/`. Pre-release, tested on two Raspberry Pi 3 B.
Found a security flaw? Please report it privately: see [SECURITY.md](SECURITY.md#security-policy).

## Licence

[MIT](LICENSE) © 2026 Alexandre Luce
