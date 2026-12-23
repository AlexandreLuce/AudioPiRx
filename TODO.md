# Feuille de route d'AudioPiRx

Cette liste est le fil conducteur du projet. Les chantiers sont dans l'ordre prévu. Une case est cochée quand le
chantier est publié dans une version.

Objectif : la **version 1.0**, prête pour la production, quand cette liste sera terminée et que le projet aura été
essayé sur diverses configurations. D'ici là, les versions sont numérotées 0.x (0.1 en cours).

- [ ] **1. Premiers essais sur Raspberry Pi** (DAC I2S stéréo, Pi 3, 4 et 5)
- [ ] **2. Réglage du rattrapage d'horloge et de la latence**
- [ ] **3. Sortie optique multicanal AC-3 5.1**
- [x] **4. Lecteur Sendspin pour Music Assistant** (reste : essais avec Music Assistant)
- [ ] **5. Spotify Connect (librespot)**
- [ ] **6. Rééchantillonneur fin pour VBAN direct**
- [ ] **7. DAC 8 voies et cartes USB multicanal**
- [ ] **8. Relecture des plugins repris d'AudioPiTx**
- [ ] **9. Plugins propres au récepteur** (relais d'ampli, MIDI, enregistreur)
- [ ] **10. Égaliseurs par zone et par voie** (fait : égaliseurs en service zone par zone)
- [ ] **11. Wiki de documentation**

---

## 1. Premiers essais sur Raspberry Pi

Rien n'a encore été joué sur du vrai matériel : le traitement du son et la latence sont vérifiés par les tests
automatiques (CI), le reste doit l'être sur un Pi.

À faire :
- installation propre sur Raspberry Pi OS Lite trixie, 32 et 64 bits ;
- chaque source : VBAN (AudioPiTx, Voicemeeter), Snapcast (Music Assistant, serveur Snapcast), AirPlay (iPhone, Mac),
  DLNA (BubbleUPnP, Windows, Music Assistant), Bluetooth (Android, iPhone) ; options de ligne de commande des
  lecteurs (`snapclient`, `shairport-sync`, `gmediarender`, `bluealsa-aplay`) dans les versions de trixie ;
- passage d'une source à l'autre en Auto, zones imposées, deux zones en même temps ;
- voyant BitPerfect : comparaison au bit près de la sortie (boucle numérique ou carte S/PDIF) ;
- charge du processeur, matrice 8 voies en LR8 sur un Pi Zero 2 W.

## 2. Réglage du rattrapage d'horloge et de la latence

- sens et pas du réglage « PCM Rate Shift 100000 » de snd-aloop, numéro du périphérique du réglage (0 ou 1) ;
- coefficients du régulateur PI : temps de calage, stabilité de la réserve sur 24 h ;
- `snd-aloop timer_source` sur la carte du DAC : réserve du Loopback plus petite (le minuteur suit le DAC, plus de
  saccades de 4 ms) et peut-être plus besoin de rattraper l'écart d'horloge ;
- minimum sûr de `RX_TARGET_MS`, `VBAN_LATENCY`, `RX_BUFSIZE` / `RX_PERIOD` selon le Pi ; mesure du retard réel de
  bout en bout (impulsion AudioPiTx → AudioPiRx) ;
- compensation automatique dans `snapclient --latency` et `shairport-sync` (retard de la zone mesuré par le moteur).

## 3. Sortie optique multicanal AC-3 5.1

- encodeur a52 de `libasound2-plugins` (libavcodec) : réglages, ordre des voies, débit ;
- essai avec des amplis home-cinéma ; repli automatique en PCM stéréo si l'ampli ne décode pas ;
- étude du DTS (plugin dca) et de l'IEC 61937 en passthrough.

## 4. Lecteur Sendspin pour Music Assistant

Fait : lecteur `sendspin/audiopirx_sendspin.py` (aiosendspin, rôle player), PCM à la fréquence du moteur, dépôt
juste à temps dans `/run/audiopirx-sendspin/audio` lu directement par le moteur, volume et sourdine de Music
Assistant, appairage depuis l'onglet Statut. À faire : essais avec Music Assistant (synchronisation avec d'autres
lecteurs, réserve minimale de 25 ms à affiner), FLAC si le réseau est faible.

## 5. Spotify Connect (librespot)

Sous-voie 5 du Loopback ; paquet ou compilation de librespot, volume logiciel, nom `RX_NAME`.

## 6. Rééchantillonneur fin pour VBAN direct

Aujourd'hui, l'écart d'horloge entre l'émetteur VBAN et le DAC est rattrapé en retirant ou doublant une trame
(inaudible sur la musique, audible sur un sinus pur). À faire : rééchantillonneur polyphasé à rapport variable, piloté
par la réserve ; même chose pour VBAN à une autre fréquence que le moteur, sans passer par le Loopback.

## 7. DAC 8 voies et cartes USB multicanal

HiFiBerry DAC8x (Pi 5), cartes USB 5.1 et 7.1 : ordre des voies, noms dans la matrice, réglage `RX_CHANNELS` depuis
la page web.

## 8. Relecture des plugins repris d'AudioPiTx

Analyse audio, égaliseurs, infrarouge, alerte, WLED : textes et réglages pensés pour un récepteur, essais avec les
zones (aujourd'hui, les plugins voient la zone 1).

## 9. Plugins propres au récepteur

- relais ou prise connectée de l'ampli (allumé quand une zone joue) ;
- ~~surface MIDI~~ : fait (plugin `midi`, repris d'AudioPiTx : zones, sources A, B et C, égaliseurs) ; à essayer avec de
  vrais contrôleurs ;
- enregistreur du son reçu (clé USB).

## 10. Égaliseurs par zone et par voie

Les égaliseurs se mettent en service zone par zone (onglet Console), avec les mêmes réglages partout. À faire :
réglages propres à chaque zone, et correction de pièce par voie de sortie (paramétrique ou FIR).

## 11. Wiki de documentation

Installation pas à pas, câblage des DAC, exemples de matrices, réglage d'un système actif (coupures, retards,
polarité, mesure).
