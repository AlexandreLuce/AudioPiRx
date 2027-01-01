# AudioPiRx : récepteur audio réseau multiprotocole (Raspberry Pi + DAC)

[![CI](https://github.com/AlexandreLuce/AudioPiRx/actions/workflows/ci.yml/badge.svg)](https://github.com/AlexandreLuce/AudioPiRx/actions/workflows/ci.yml)
[![Licence MIT](https://img.shields.io/badge/licence-MIT-blue)](LICENSE)
[![Documentation : wiki](https://img.shields.io/badge/documentation-wiki-2dd4bf)](https://github.com/AlexandreLuce/AudioPiRx/wiki)
![Raspberry Pi 3 à 5](https://img.shields.io/badge/Raspberry%20Pi-3%20%C2%B7%204%20%C2%B7%205%20%C2%B7%20Zero%202-c51a4a?logo=raspberrypi&logoColor=white)
![Raspberry Pi OS trixie](https://img.shields.io/badge/Raspberry%20Pi%20OS-trixie-a22846)
![Music Assistant](https://img.shields.io/badge/Music%20Assistant-Sendspin%20%C2%B7%20Snapcast%20%C2%B7%20AirPlay%20%C2%B7%20DLNA-18bcf2)
![Sorties](https://img.shields.io/badge/sorties-2%20%C3%A0%208%20voies%20%C2%B7%20S%2FPDIF%20%C2%B7%20AC--3%205.1-2dd4bf)

**Le pendant d'[AudioPiTx](https://github.com/AlexandreLuce/AudioPiTx) : le son du réseau vers vos enceintes.** Un
Raspberry Pi et un DAC reçoivent Music Assistant (Sendspin), VBAN, Snapcast, AirPlay, DLNA et Bluetooth, et les jouent
sur 2 à 8 voies : en stéréo, avec un caisson, en système actif filtré sur le Pi, ou dans plusieurs zones à la fois.

<p align="center">
  <img src="docs/img/console-zone.png" width="780" alt="AudioPiRx, onglet Console : une zone avec ses sources A, B et C (niveau, graves, médiums, aigus), le master, et les interrupteurs Traitements et Limiteur de la zone">
</p>

> **Version 0.4.3 (préversion)**, essayée sur deux Raspberry Pi 3 B avec un DAC USB et une carte I2S analogique + optique.
> Restent à valider : longues écoutes, Bluetooth, sortie AC-3, autres modèles de Pi (voir la [feuille de route](TODO.md)).
> [Vos essais sont les bienvenus](https://github.com/AlexandreLuce/AudioPiRx/issues/new/choose).

## Points forts

- 📡 **Toutes les sources, une seule sortie** : la dernière qui se met à jouer prend la main. Trois lecteurs Music
  Assistant sur le même Pi, à mélanger comme trois platines.
- 🏠 **Jusqu'à 4 zones** : Music Assistant dans le salon, le téléphone sur la terrasse, en même temps.
- 🎚️ **Console de mixage** : trois sources par zone, chacune avec son niveau et son correcteur, limiteur par zone,
  transitions sans clic.
- 🎛️ **Matrice de sortie** : filtres Linkwitz-Riley jusqu'à 48 dB/octave, gain, retard et polarité par voie ; modèles
  prêts, de la stéréo aux systèmes actifs 2 × 4 voies.
- 🔊 **Sorties** : DAC I2S, carte USB, S/PDIF, Dolby Digital 5.1 par câble optique, jusqu'à 96 kHz / 24 bits.
- ⚡ **Latence minimale** : environ 15 ms en VBAN direct sur un réseau filaire. Sortie au bit près en stéréo sans traitement.
- 🧩 **Plugins** : égaliseurs, filtres résonants, sirène dub, synthé analogique, basse acid, boîte à rythmes, sampler, délai, écho et réverbération, surface MIDI, analyse audio,
  télécommande infrarouge, Home Assistant, WLED… ou les vôtres.

<p align="center">
  <img src="docs/img/interface-statut.png" width="385" alt="Onglet Statut : zones, sources, voies du DAC et mesures du Raspberry Pi">
  <img src="docs/img/interface-sortie.png" width="385" alt="Onglet Sortie et zones : chaîne audio, carte son, fréquence de sortie, zones activées, matrice de sortie et réponse des filtres">
</p>

## Installation

Il faut un Raspberry Pi 3, 4, 5 ou Zero 2 W sous Raspberry Pi OS Lite **trixie**, et une
[carte son](https://github.com/AlexandreLuce/AudioPiRx/wiki/Matériel-et-sortie).

```sh
sudo apt install -y git
git clone https://github.com/AlexandreLuce/AudioPiRx.git
cd AudioPiRx
sudo ./install.sh
sudo reboot
```

Ouvrez ensuite `http://<nom-du-pi>/`, choisissez un mot de passe, puis votre carte son dans l'onglet **Sortie & zones**.
Les mises à jour se font d'un clic dans l'onglet **Système**.

## Documentation

Tout est dans le **[wiki](https://github.com/AlexandreLuce/AudioPiRx/wiki)** :

| Je veux… | Page |
|---|---|
| Installer, revenir aux réglages d'usine, désinstaller | [Installation](https://github.com/AlexandreLuce/AudioPiRx/wiki/Installation) |
| Choisir ma carte son et la fréquence | [Matériel et sortie](https://github.com/AlexandreLuce/AudioPiRx/wiki/Matériel-et-sortie) |
| Régler un caisson, un système actif, plusieurs zones | [Matrice et systèmes actifs](https://github.com/AlexandreLuce/AudioPiRx/wiki/Matrice-et-systèmes-actifs) |
| Jouer depuis Music Assistant | [Sendspin et Music Assistant](https://github.com/AlexandreLuce/AudioPiRx/wiki/Sendspin-et-Music-Assistant) |
| Connaître le retard de chaque source | [Sources et latence](https://github.com/AlexandreLuce/AudioPiRx/wiki/Sources-et-latence) |
| Mélanger des sources | [Console et zones](https://github.com/AlexandreLuce/AudioPiRx/wiki/Console-et-zones) |
| Ajouter des effets et des commandes | [Plugins](https://github.com/AlexandreLuce/AudioPiRx/wiki/Plugins) |
| Protéger la page | [Accès et sécurité](https://github.com/AlexandreLuce/AudioPiRx/wiki/Accès-et-sécurité) |
| Mettre à jour ou revenir en arrière | [Mises à jour](https://github.com/AlexandreLuce/AudioPiRx/wiki/Mises-à-jour) |
| Régler un problème | [Dépannage](https://github.com/AlexandreLuce/AudioPiRx/wiki/Dépannage) |
| Comprendre, compiler, tester | [Fonctionnement interne](https://github.com/AlexandreLuce/AudioPiRx/wiki/Fonctionnement-interne), [Développement](https://github.com/AlexandreLuce/AudioPiRx/wiki/Développement) |

Nouveautés de chaque version : [journal](CHANGELOG.md). Faille de sécurité : à signaler en privé, voir
[SECURITY.md](SECURITY.md). Les plugins se modifient dans [AP-Plugins](https://github.com/AlexandreLuce/AP-Plugins).

## English

**AudioPiRx** turns a Raspberry Pi with a DAC into a multi-protocol network audio receiver, the counterpart of
[AudioPiTx](https://github.com/AlexandreLuce/AudioPiTx). It plays Sendspin (Music Assistant), VBAN, Snapcast, AirPlay, DLNA
and Bluetooth in up to 4 zones, on 2 to 8 DAC channels, with active crossovers, a mixing console and plugins (EQs, filters,
effects, MIDI). Direct VBAN adds about 15 ms on a wired network. Install with the commands above, then open `http://<pi>/`.
Pre-release, tested on two Raspberry Pi 3 B; the web page and the [wiki](https://github.com/AlexandreLuce/AudioPiRx/wiki) are in French. Security flaws: please report
them privately, see [SECURITY.md](SECURITY.md#security-policy).

## Licence

[MIT](LICENSE) © 2026 Alexandre Luce
