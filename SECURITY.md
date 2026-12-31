# Sécurité

*[In English](#security-policy)*

## Versions corrigées

Seule la [dernière version publiée](https://github.com/AlexandreLuce/AudioPiRx/releases) reçoit les corrections de sécurité ; les
versions 0.x sont des préversions. Avant de signaler une faille, mettez le Pi à jour (**Système → Mises à jour**) et vérifiez
qu'elle est toujours là.

## Signaler une faille

**Utilisez le [formulaire de signalement privé](https://github.com/AlexandreLuce/AudioPiRx/security/advisories/new)** (onglet
*Security* du dépôt, *Report a vulnerability* ; il faut un compte GitHub). Vous et le mainteneur êtes seuls à voir le signalement et
la discussion. N'ouvrez pas de ticket public pour une faille.

Indiquez :
- la version d'AudioPiRx (pied de la page web) et le modèle de Pi ;
- les étapes pour reproduire, et ce que la faille permet ;
- d'où elle s'exploite : réseau local, flux audio, Bluetooth, plugin installé, fichier de sauvegarde… ;
- si la page était protégée par un mot de passe.

AudioPiRx est un projet personnel, sans délai de réponse garanti. Une faille confirmée est corrigée dans une nouvelle version, dont
les notes la décrivent ; dites si vous voulez y être cité.

## Ce qui est concerné

Le contenu de ce dépôt : moteur audio, sources réseau, page web et son frontal, Wi-Fi, agent Bluetooth, `install.sh`, bac à sable des
plugins, mises à jour. Les plugins et leur SDK se développent dans
[AP-Plugins](https://github.com/AlexandreLuce/AP-Plugins) : y signaler leurs failles. Celles des logiciels installés depuis Debian ou
ailleurs (Snapcast, Shairport Sync, BlueZ…) se signalent à leurs auteurs ; dites-le ici aussi si AudioPiRx les expose plus qu'il ne
devrait.

**Limites connues**, qui ne sont pas des failles :
- AudioPiRx est prévu pour un **réseau local** : la page est en HTTP, sans chiffrement, et ne doit pas être ouverte sur internet ;
- si vous choisissez de laisser la page sans mot de passe, tout appareil du réseau local peut régler le Pi ;
- les flux audio du réseau circulent en clair, et un appareil du réseau peut en envoyer un au Pi ;
- l'appairage Bluetooth se fait sans code ;
- un plugin peut utiliser le réseau et lire le son : n'installez que des plugins de confiance ;
- les mises à jour ne sont **pas encore signées** : leur empreinte SHA-256 est vérifiée, ce qui écarte une archive abîmée, pas une
  version publiée par quelqu'un qui aurait pris la main sur le dépôt.

## Protections en place

- **Mot de passe** de la page demandé à la première ouverture, gardé sous forme d'empreinte (scrypt), essais limités, sessions par
  cookie.
- **Page web en deux parties** : seul un frontal sans droits d'administration répond au réseau ; il ne transmet à la page, qui a
  ces droits, que les requêtes admises.
- **Moteur et sources réseau sans droits d'administration**, chaque plugin dans son bac à sable. Un plugin installé depuis une
  adresse est examiné puis confirmé ; ces installations peuvent être interdites.
- **Mises à jour** : empreinte SHA-256 vérifiée avant l'installation, retour à la version précédente si la nouvelle ne démarre pas.

---

# Security policy

*[En français](#sécurité)*

**Supported versions**: only the [latest release](https://github.com/AlexandreLuce/AudioPiRx/releases) receives security fixes; 0.x
versions are pre-releases. Please update first and check that the problem is still there.

**Reporting a vulnerability**: please use the
[private reporting form](https://github.com/AlexandreLuce/AudioPiRx/security/advisories/new) (*Security* tab, *Report a
vulnerability*; a GitHub account is required). Only you and the maintainer can see the report and the discussion. Do not open a
public issue for a vulnerability. Include the AudioPiRx version (web page footer), the Pi model, the steps to reproduce, what the
vulnerability allows, where it can be exploited from (local network, audio stream, Bluetooth, plugin, backup file…) and whether the
page had a password. English is fine.

AudioPiRx is a personal project with no guaranteed response time. A confirmed vulnerability is fixed in a new release and described
in its notes; tell us if you want to be credited.

**Scope**: everything in this repository, including the plugin sandbox and the updates. The plugins and their SDK are developed in
[AP-Plugins](https://github.com/AlexandreLuce/AP-Plugins): report their vulnerabilities there. Vulnerabilities in third-party
software (Snapcast, Shairport Sync, BlueZ…) should be reported to their authors.

**Known limits, not vulnerabilities**: AudioPiRx is meant for a **local network**. The web page uses plain HTTP and must not be
exposed to the internet; if you choose to leave the page without a password, any device on the local network can control the Pi;
network audio streams are not encrypted, and any device on the network can send one to the Pi; Bluetooth pairing needs no code; a
plugin can use the network and read the audio, so only install plugins you trust. Updates are **not signed yet**: their SHA-256
fingerprint is checked, which rules out a damaged archive, not a release published by someone who took over the repository.

**Protections in place**: the page asks for a password on first visit, stores it as a hash (scrypt) and limits attempts. The web page
answers the network through an unprivileged front end, which only passes accepted requests on to the privileged part. The audio engine and the network sources
run without administrator rights, each plugin in its sandbox. Updates are checked against their SHA-256 fingerprint before being
installed, and the previous version comes back if the new one does not start.
