# Journal des versions d'AudioPiRx

Les versions 0.x sont des préversions (voir la [feuille de route](TODO.md)). Chaque version publiée a ses notes
complètes sur [GitHub](https://github.com/AlexandreLuce/AudioPiRx/releases) ; la procédure de publication est dans
[docs/publication.md](docs/publication.md).

## Non publié

### Nouveautés

- **Mixage multizone** : la même source peut maintenant être écoutée dans plusieurs zones ; leurs vumètres Master restent
  en amont des traitements. Les listes de sources des zones n'affichent que les sources en marche.
- **Trois entrées VBAN indépendantes** : flux, émetteur et marche/arrêt configurables séparément sur le même port. Les
  trois flux acceptent toutes les fréquences VBAN ; les flux 2 et 3 sont convertis séparément par ALSA si nécessaire.
- **Moteur à 96 kHz par défaut** : les trois flux VBAN peuvent ainsi recevoir du 96 kHz, avec un tampon DAC de même durée
  qu'avant.

## 0.4.4 — 2027-01-01

### Nouveautés

- **Nouveaux noms** : la boîte à rythmes devient **Beat88** et la basse acid **Bass33**. La mise à jour remplace les plugins déjà
  installés et reprend leurs réglages et leurs données ; les associations MIDI enregistrées restent valables.
- **Synchro du tempo** : un bouton « Synchro » sur la basse, la boîte à rythmes et le sampler les fait jouer au même tempo et sur la
  même mesure. Moteur audio à mettre à jour.
- **Surface de contrôle MIDI 2.12.0** : le contrôleur branché sur un PC ou un Mac se joue aussi depuis Firefox. La page s'ouvre alors par le
  nom du Pi, car Firefox refuse le MIDI à une adresse IP, et elle dit quoi accepter.
- **Santé et connexion en haut de la page**, comme dans AudioPiTx. « Santé » regarde la dernière minute : coupures du DAC et des cartes en
  plus, sources interrompues, services arrêtés. L'autre pastille donne la connexion du Pi, Ethernet ou Wi-Fi : signal, temps de réponse
  et pertes vers la box. Le détail s'affiche au survol ; un appui ouvre l'onglet concerné.
- **Marche / arrêt du Wi-Fi** (onglet Système). Sans Ethernet, la coupure est limitée à 60 minutes au plus, puis le Wi-Fi revient seul.
- **Carte de la sirène redessinée**, comme dans AudioPiTx. La hauteur du son se voit sur une courbe : la glisser de haut en bas change la
  hauteur, de gauche à droite la vitesse de la modulation. Les réglages de la sirène et des sons 8 bits sont repliés et s'ouvrent d'une
  icône ; la page s'en souvient.

### Corrections

- **Point d'accès de secours** : Wi-Fi coupé et câble Ethernet débranché, le Pi restait injoignable. Au bout de 3 minutes sans Ethernet, il
  rallume maintenant le Wi-Fi, essaie les réseaux connus, puis ouvre le point d'accès. Le Wi-Fi se recoupe au retour de l'Ethernet.
- **Carte USB en plus du DAC principal** : avec un tampon très court, elle sautait de temps en temps 1 ms de son, sans « manque » affiché,
  puis les rattrapages s'emballaient. Le moteur lui garde maintenant au moins 6 ms de réserve ; avec un tampon plus court que cela, elle
  joue quelques millisecondes après le DAC principal. Moteur audio à mettre à jour.
- **Fréquence de sortie** : passer de 96 à 48 kHz ne réduit plus le tampon sous 384 / 128, le minimum conseillé.
- **Beat88 1.1.1 et synthé 1.0.2** : deux calculs signalés par l'analyse de code, faits sur des nombres plus grands.

## 0.4.3 — 2027-01-01

### Nouveautés

- **Sampler** (plugin) : 64 pads en quatre banques, seize voix, un kit de sons fabriqué par le plugin et un séquenceur de 1 à 4 mesures, dans l'esprit des MPC.
  Par pad : volume, hauteur, son joué une fois ou tenu, début, fin et boucle ; une boucle se découpe en tranches. Façade complète dans
  la console, jeu aux pads d'un contrôleur MIDI. Il n'enregistre pas et ne reçoit pas encore vos propres sons. Au premier démarrage, il
  fabrique son kit pendant une minute environ (sur un Pi 3). Moteur audio à mettre à jour.
- **Surface de contrôle MIDI 2.11.0** : le contrôleur peut être branché sur un PC ou une tablette, et jouer par le réseau depuis la page
  du plugin (à activer dans ses réglages). « Jouer avec » envoie le clavier et les pads à l'instrument choisi. La page dessine le MPK
  mini avec la fonction de chaque bouton. Programme « Sampler » pour l'Akai MPK mini.
- **Basse acid Bass33** (plugin) : une ligne de basse, avec un séquenceur de 16 pas calculé par le moteur audio.
  Seize motifs, huit sons, façade complète dans la console ; les motifs se choisissent aussi par changement de programme MIDI, et un
  clavier les transpose. Le son s'ajoute à celui du synthé, puis passe par le délai et l'écho. Moteur audio à mettre à jour.
- **Boîte à rythmes Beat88** (plugin) : des sons et un séquenceur de 16 pas, calculés par le moteur audio, avec
  leur façade dans la console. Elle se joue aussi aux pads d'un contrôleur MIDI. Elle suit son propre tempo : son départ n'est pas calé
  sur celui de la basse acid.
- **Surface de contrôle MIDI 2.9.0** : programme « Bass33 + Beat88 » pour l'Akai MPK mini (clavier et boutons pour la basse, pads pour
  la boîte à rythmes), appelé par le bouton « MPK » de la carte.
- Un instrument dont la version ne va pas avec celle du moteur audio le dit dans son état, au lieu de rester muet sans explication.
- **Mixage 1.0.1** : la voie « Sirène » s'appelle « Instruments » ; elle reçoit la sirène dub, les sons 8 bits, le synthé et les autres
  plugins joués en direct. Réglages, préréglages et correspondances MIDI inchangés. **Surface de contrôle MIDI 2.9.1** : même nom.
- **Limiteur à crêtes vraies** (True Peak), repris d'AudioPiTx : il retient aussi les crêtes qui naissent entre deux échantillons, que
  le DAC reconstruit jusqu'à 3 dB plus haut. Plafonds inchangés (-1 dB bouton allumé, -0,1 dB en protection), tenus à 0,02 dB près dans
  les essais. Le son traité ou limité arrive 0,1 à 0,4 ms plus tard qu'avant. Pour ménager le processeur, il mesure les
  échantillons seuls, comme avant, sur un Pi 2, et sur tous les Pi quand plusieurs zones sont traitées à 88,2 kHz ou plus.

### Corrections

- **Claquement pendant un réglage** : tourner un égaliseur, le correcteur d'une source ou une fréquence de coupure des voies pendant
  la lecture, ou rappeler un préréglage, ajoutait un petit claquement au son. Les fréquences de coupure glissent maintenant vers
  leur nouvelle valeur, en une fraction de seconde, au lieu de sauter.
- **Niveau par bande** : pour un plateau grave réglé vers 20 Hz, le niveau affiché était faux de 0,4 dB au pire (1,3 dB à 192 kHz).
- **Télécommande infrarouge 1.1.4** : un fichier de réglages abîmé l'empêchait de démarrer.
- **Synthé analogique 1.0.1** : un message ou un fichier de réglages abîmé pouvait le rendre sourd à la console et au clavier jusqu'à son
  redémarrage, ou l'empêcher de démarrer ; le message « réglages non enregistrés » s'efface dès qu'un enregistrement réussit.
- **Pages des plugins, mot de passe** : les erreurs sont comptées par visiteur ; un visiteur qui se trompait bloquait cette façon de
  se connecter pour tous. Demande le kit des plugins 1.7.2.
- **Mot de passe changé** : l'ancien est refusé aussitôt par l'en-tête « Basic » ; il marchait encore une minute.
- **Source trop en avance** (VBAN, Sendspin) : une fois sa réserve ramenée à la bonne taille, le moteur continuait à retirer des
  trames pendant quelques secondes, et la réserve perdait jusqu'à un tiers de sa taille.
- **Mise à jour d'un plugin** : si elle échoue (carte SD pleine), la version d'avant est remise et relancée ; le plugin restait arrêté.
- **Plugins** : la page ne laisse plus, de loin en loin, une demande sans réponse quand plusieurs plugins la consultent à la fois.
- **Sources** : deux sources mises en marche ou arrêtées au même instant sont bien enregistrées toutes les deux.
- **VBAN** : l'état de la source s'affiche aussi quand le nom du flux contient un accent ou un guillemet.

## 0.4.2 — 2026-12-31

### Corrections

- **Vumètre master d'une zone** : il restait à zéro quand la source A se taisait et que seule la source B ou C jouait. Le son,
  lui, passait bien.

## 0.4.1 — 2026-12-31

### Nouveautés

- **Synthé analogique** (plugin) : un petit synthé monophonique dans l'esprit du Minimoog, joué au clavier d'un contrôleur
  MIDI USB comme l'Akai MPK mini, à la souris ou au clavier de l'ordinateur. Trois oscillateurs, filtre résonant 24 dB, deux
  enveloppes, huit préréglages, façade complète dans la console. Le son passe par la voie de la sirène, donc par le délai et
  l'écho. Moteur audio à mettre à jour.
- **Surface de contrôle MIDI 2.7.0** : les réglages du synthé s'associent aux boutons, et les touches lui sont transmises. Deux
  programmes pour l'Akai MPK mini mk2, « Synthé » et « Sirène » (son clavier joue la sirène à la hauteur de la touche), appelés par
  un bouton « MPK » dans les cartes du synthé et de la sirène ; l'original de chaque programme remplacé est sauvegardé.

### Corrections

- **Alerte de signal 1.0.3** : un appel raté (réseau coupé, serveur qui redémarre) est refait au bout de 5 s, puis de plus en
  plus tard ; il était perdu, et l'ampli restait allumé ou éteint.
- **Télécommande infrarouge 1.1.3** : une commande gardée par le broker MQTT n'est plus rejouée à chaque reconnexion.
- **Surface MIDI 2.5.1** : la carte SD n'est plus réécrite à chaque note d'un clavier de plus de 64 touches ; la page signale
  un plugin injoignable.
- **Plugins et kit communs avec AudioPiTx** : ils viennent d'[AP-Plugins](https://github.com/AlexandreLuce/AP-Plugins), avec les
  mêmes numéros de version dans les deux projets.
- **Matrice de sortie** : la colonne « Niveau » montre de nouveau le niveau de chaque voie (style perdu depuis la 0.3.0).
- **Vumètres** : plus de filet coloré d'un pixel sur le bord de certaines barres (console, égaliseurs, mixage).
- **Zones affichées** : la pastille d'une zone cite aussi sa troisième source.
- **Limiteur** : limiteur éteint, la pastille de réduction dit « protection » (le son traité reste retenu sous la pleine échelle).
- **Téléphone** : le nom des bandes de l'égaliseur paramétrique tient en entier, la pastille de zone ne se coupe plus, et les onglets
  et la chaîne du signal défilent sans barre visible.
- **Lecteur Sendspin 1.4.2** : il s'arrête tout de suite. Music Assistant se reconnectait pendant l'arrêt, et le lecteur
  attendait la fin de cette liaison jusqu'à être tué au bout de 90 s : une mise à jour durait d'autant plus.
- **Interrupteur d'une source** : le son s'arrête tout de suite. La page désactivait d'abord le démarrage automatique
  (3,3 s sur un Pi 3), puis seulement arrêtait le service : un flux VBAN continuait de jouer pendant ce temps.
- **Source B ou C coupée** dans une zone en « Auto » : elle n'est plus reprise aussitôt comme source A de la même zone.
- **VBAN à une autre fréquence que le moteur** (48 kHz vers un Pi à 96 kHz) : le son était haché, la source se fermait et se
  rouvrait plusieurs fois par seconde. Tampon vers le Loopback porté de 7,5 à 16 ms, plus aucun manque (VBAN 0.1.2).
- **Wi-Fi** : `audiopirx_wifi.py` lancé à la main n'affiche plus le mot de passe du point d'accès.
- **Latence** : le moteur lit les sources au dernier moment, quand la carte a de la place, au lieu de les lire puis
  d'attendre : une période de moins (2,7 ms), à tampon égal. En revenant d'une carte USB à une carte I2S, la page remet
  le tampon court (8 ms) ; il restait à 21 ms.

## 0.4.0 — 2026-12-30

### Nouveautés

- **Trois lecteurs Sendspin** : le Pi apparaît trois fois dans Music Assistant (« AudioPiRx 1 », « 2 », « 3 », noms
  `SENDSPIN_NAME`, `SENDSPIN2_NAME`, `SENDSPIN3_NAME`), et chaque lecteur est une source (Sendspin 1, 2, 3) : une zone
  les mélange sur ses sources A, B et C, comme trois platines. Le lecteur d'avant devient le lecteur 1 et garde son
  nom, son appairage et ses réglages ; les lecteurs 2 et 3 démarrent à la mise à jour (à arrêter dans l'onglet Statut
  s'ils ne servent pas).
- **Lecture / pause** : dans la Console, la tranche d'une source Sendspin a un bouton qui lance ou met en pause la file
  de son lecteur dans Music Assistant. Le lecteur voit la demande en 50 ms et publie le changement aussitôt : le bouton suit en
  0,2 s environ (mesuré sur un Pi 3 : 165 ms, contre 1,2 s en attendant le relevé de la seconde). Lecteur Sendspin 1.4.1.
- **Limiteur zone par zone** : l'interrupteur « Limiteur » est dans la carte de chaque zone, à côté de « Traitements »,
  et agit que les traitements de la zone soient en service ou non (`ZONEz_LIM`). L'ancien bouton commun est repris :
  les zones traitées gardent leur limiteur. Surface MIDI : une touche « limiteur » par zone.
- **Sons 8 bits** dans le plugin « Sirène dub » (1.2.0), le même que celui d'AudioPiTx : huit touches jouent des sons de
  jeu vidéo (pièce, saut, laser, explosion…), une fois ou maintenus (« Maintenir », 10 min au plus). Onde, hauteur,
  glissé, motif, vitesse, durée et tenue se règlent, et chaque son modifié s'enregistre dans sa touche. Le moteur les
  joue avec la sirène, donc aussi dans le délai et l'écho, dans les zones dont les traitements sont en service
  (`CHP_*`).
- **Plugin « Mixage »** (1.0.0), celui d'AudioPiTx avec quatre voies : les sources A, B et C de la zone et la sirène ont
  chacune un fader, une coupure et un départ vers chaque effet (filtre résonant, délai, écho, réverbération) ; chaque
  effet a son retour. Départs avant ou après le fader, place du filtre et retour d'un effet dans un suivant se règlent
  dans le plugin ; trois préréglages. Un seul réglage, appliqué dans chaque zone traitée à ses propres sources (`MIX_*`) ;
  les départs sont pris avant les égaliseurs. En bypass à l'activation : le son ne change pas tant que le mixage n'est pas
  mis en service. L'égaliseur automatique (1.0.1) en tient compte : un effet n'empêche la mesure que si une source y va.
- **Surface MIDI 2.5.0**, alignée sur celle d'AudioPiTx : les huit sons 8 bits se jouent aux pads, une fois ou maintenus,
  avec niveau, hauteur et vitesse aux boutons ; le mixage se règle (faders des sources A, B et C et de la sirène, départs,
  retours, coupures, bypass, préréglages), avec la course des faders de la console. Sirène sur un changement de
  programme : un coup bref, au lieu d'un son maintenu. Curseur et bouton S du nanoKONTROL2 bougés ensemble : deux
  commandes distinctes. Vitesse de la sirène affichée avec ses décimales, page du plugin plus robuste.
- **Plugins Alerte de signal 1.0.2 et WLED 1.0.3**, alignés sur ceux d'AudioPiTx : une adresse sans `http://` est
  refusée avec un message clair, l'adresse (souvent porteuse d'un jeton) n'est plus écrite au journal ; WLED n'écoute que
  son groupe et supporte la réponse inattendue d'un module.

- **LED de saturation** au-dessus du fader master de chaque zone (gauche et droite) : orange quand le limiteur retient
  une crête, rouge quand le son a dépassé la pleine échelle et a été arrondi.
- **Courbe de l'égaliseur paramétrique**, comme dans AudioPiTx : réponse de chaque bande et leur somme, en direct pendant
  un réglage. Chaque bande a son point à glisser (fréquence et gain ; molette ou flèches aussi) ; bande hors service et
  kill s'y voient.
- **Bargraphes par bande** sur les égaliseurs paramétrique (4) et 10 bandes : niveau du son autour de chaque bande, à la
  sortie des traitements de la première zone aux traitements en service qui joue. Le moteur ne les mesure que tant
  qu'une page affiche une de ces cartes, et le son reste identique au bit près. Relevé : `bands`, `pbands`, `bands_zone`
  (`/api/level?bands=1`).
- **Page épurée** : textes d'explication retirés de la Console, des en-têtes de cartes et du catalogue ; les aides
  s'ouvrent d'un appui sur une icône, les détails d'un plugin se lisent au survol.

### Corrections

- **Son traité sans distorsion de dépassement** : égaliseurs, filtres, délai, écho et réverbération peuvent monter le son
  au-dessus de la pleine échelle ; l'arrondi doux le déformait alors (environ 8 % avec écho et réverbération sur un
  morceau fort). Le limiteur se met désormais en service tout seul dès qu'un traitement agit, à -0,1 dBFS ; le bouton
  de la Console abaisse son plafond à -1 dBFS et l'étend au son non traité. Un son traité arrive 1,3 ms plus tard ;
  sans traitement, rien ne change (au bit près, sans retard).
- **Lecteur Sendspin 1.3.0** : son déposé en continu, à l'instant exact, au lieu de blocs de 25 ms. Le moteur prenait ces
  à-coups pour une dérive d'horloge et corrigeait sans cesse la vitesse du son, ce qui s'entendait. Réserve fixe de
  60 ms, silence déposé entre deux sons proches, trous en fondus de 2 ms. Le rattrapage d'une trame prenait 30 ms de
  calcul par bloc de 25 ms à 96 kHz : le lecteur ne suivait plus et le son manquait par instants ; il en prend 2.
- **Flux partagé** : l'en-tête est écrit d'un seul tenant. Le moteur pouvait lire une position à moitié écrite, d'où de
  fausses coupures et des sources « arrêtées » un instant.
- Une source qui disparaît en plein son s'éteint en fondu de 2 ms.

## 0.3.0 — 29 décembre 2026

### Nouveautés

- **Traitements repris d'AudioPiTx**, calculés par le moteur et réglés dans la Console : **sirène dub** jouable en
  direct (plugin `siren`), **délai analogique** à bande ou BBD (plugin `delay`), **second filtre résonant** en série avec
  kill d'isolateur sur chacun (plugin `filter` 2.0), **égaliseur automatique** qui écoute la zone 1 et règle les 10 bandes
  (plugin `autoeq`), **limiteur** par zone à -1 dBFS (bouton de la console). Éteints, ils ne coûtent rien et le son reste
  au bit près. L'interrupteur « Égaliseurs » d'une zone devient « Traitements ».
- **Console** : cartes des deux filtres, de la sirène et du délai, avec courbes en direct ; remise à zéro d'une carte en
  deux appuis ; réduction du limiteur et saturation affichées. Onglet Plugins rangé par rôle, avec illustrations et
  droits de chaque plugin. Charge du moteur dans l'onglet Statut.
- **Fréquence de sortie** au choix dans l'onglet Sortie (44,1, 48 ou 96 kHz) : tampon adapté, sources relancées, choix
  grisé si une carte ne la joue pas, retour à l'ancienne si la carte la refuse. Essayé à 96 kHz / 24 bits sur la sortie
  optique d'une carte PCM5122 + WM8804, au bit près.
- **Surface MIDI** 2.3 : second filtre, kills, délai, sirène, limiteur ; premier geste envoyé sans attendre.
- **Moteur plus réactif** (Pi 3 B) : un réglage s'entend 6 ms après son écriture au lieu de 50 ; un morceau qui commence
  perd 10 à 15 ms au lieu de 161 sur une source imposée, 20 à 50 ms au lieu de 469 quand la zone change de source. La page envoie
  le premier geste tout de suite, puis un réglage toutes les 40 ms au plus.
- **Qualité du son** : horloges rattrapées par des glissements d'une trame à sinus cardinal (écart sous -90 dB, au lieu
  d'une interpolation linéaire), sur VBAN direct, Sendspin et les cartes supplémentaires ; égaliseurs justes jusqu'en
  haut du spectre (écart maximal 0,4 dB au lieu de 6 à 44,1 kHz) ; tramage des sorties 16 et 24 bits seulement quand le
  son le demande ; conversions de fréquence ALSA par libsamplerate sur les Pi à 4 cœurs.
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

- **Changement de source en jouant** : la nouvelle source entre dès la fin du fondu de l'ancienne, sans une période de
  silence en plus (jusqu'à 5 ms à 96 kHz).
- **Début d'un morceau** : sur VBAN direct et Sendspin, une source qui repartait après plus de 1,5 s d'arrêt perdait
  jusqu'à 40 ms ; elle joue maintenant depuis sa première trame.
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

- `tests/test_plugins.py` (préréglages, surface MIDI, égaliseur automatique), console essayée par de vrais gestes dans
  `tests/test_browser.py` ; `tests/test_engine.py` vérifie que le son passe au bit près une fois la réserve centrée, que
  les rattrapages d'horloge se font sans saut, la reprise après un silence et la sirène.
- `tools/reactivite.py` : délai des réglages, son perdu au départ d'un morceau et charge, sur le Pi en service.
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
