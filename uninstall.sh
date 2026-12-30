#!/bin/bash
# Désinstallation d'AudioPiRx : défait ce qu'install.sh et la page ont posé sur le Pi.
#
#   sudo ./uninstall.sh                     # demande confirmation
#   sudo ./uninstall.sh --oui               # sans question
#   sudo ./uninstall.sh --garder-reglages   # réglages, mot de passe de la page et identité Sendspin gardés (réinstallation)
#
# Retiré : services AudioPiRx et plugins installés (leurs utilisateurs système, leurs données), moteur, VBAN, page,
# Sendspin, réglages ALSA (pcm des sources), module Loopback, journal borné, bloc du DAC dans config.txt (l'audio du
# Pi, dtparam=audio=on, est rallumé), point d'accès de secours (profil NetworkManager audiopirx-ap), utilisateurs
# audiopirx et audiopirx-page, versions gardées pour le retour en arrière.
# Gardé : paquets installés par apt (lecteurs, bluez-alsa…), à retirer à la main ; réseaux Wi-Fi connus (la connexion
# du Pi), même ajoutés depuis la page. Les lecteurs des paquets (snapclient, shairport-sync…) restent arrêtés.
# Un redémarrage du Pi termine le retrait de l'overlay du DAC.
set -u

KEEP_CONF=0 YES=0
for a in "$@"; do
    case "$a" in
        --oui) YES=1 ;;
        --garder-reglages) KEEP_CONF=1 ;;
        -h|--help) sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Option inconnue : $a (voir --help)" >&2; exit 2 ;;
    esac
done
[ "$(id -u)" = 0 ] || { echo "À lancer en root : sudo $0" >&2; exit 1; }
if [ "$YES" != 1 ]; then
    echo "AudioPiRx va être retiré de ce Pi$([ "$KEEP_CONF" = 1 ] && echo ' (réglages gardés)')."
    read -r -p "Continuer ? (oui/non) " r
    [ "$r" = oui ] || { echo "Rien n'a été fait."; exit 1; }
fi

say() { echo "== $*"; }
gone() { rm -rf -- "$@" 2>/dev/null || true; }

# 1. Plugins : chacun comme depuis la page (service, unité, réglages, jeton, données, utilisateur du bus D-Bus)
if [ -d /opt/audiopirx-plugins ] && [ -f /opt/audiopirx-web/audiopirx_plugins.py ]; then
    for d in /opt/audiopirx-plugins/*/; do
        id=$(basename "$d")
        [ -f "$d/plugin.json" ] || continue
        say "plugin $id"
        python3 -c 'import sys; sys.path.insert(0, "/opt/audiopirx-web"); import audiopirx_plugins as p; p._uninstall(sys.argv[1])' \
            "$id" || echo "   (retrait du plugin $id incomplet)"
    done
fi

# 2. Services
say "services"
units=$(systemctl list-unit-files 'audiopirx*' --no-legend 2>/dev/null | awk '{print $1}')
for u in $units; do
    systemctl disable --now "$u" 2>/dev/null || true
done
systemctl stop audiopirx-update.service 2>/dev/null || true
gone /etc/systemd/system/audiopirx-*.service /etc/systemd/system/audiopirx-*.service.d
gone /etc/systemd/system/bluealsa.service.d/audiopirx-recepteur.conf /etc/systemd/system/bluealsad.service.d/audiopirx-recepteur.conf
rmdir /etc/systemd/system/bluealsa.service.d /etc/systemd/system/bluealsad.service.d 2>/dev/null || true
systemctl daemon-reload
systemctl reset-failed 'audiopirx*' 2>/dev/null || true
systemctl try-restart bluealsa.service bluealsad.service 2>/dev/null || true

# 3. Programmes
say "programmes"
gone /usr/local/bin/audiopirx-engine /usr/local/bin/audiopirx-vban /usr/local/bin/audiopirx-btagent.py \
     /usr/local/lib/audiopirx /opt/audiopirx-web /opt/audiopirx-plugins /opt/audiopirx-sendspin

# 4. Réglages du système
say "ALSA, Loopback, journal, NetworkManager"
gone /etc/alsa/conf.d/60-audiopirx.conf /etc/modprobe.d/audiopirx-loopback.conf /etc/modules-load.d/audiopirx.conf \
     /etc/systemd/journald.conf.d/audiopirx.conf
modprobe -r snd-aloop 2>/dev/null || true
if command -v nmcli >/dev/null; then
    for uuid in $(nmcli -t -f NAME,UUID connection show 2>/dev/null | awk -F: '$1=="audiopirx-ap"{print $2}'); do
        nmcli connection delete uuid "$uuid" >/dev/null 2>&1 || true
    done
fi
if [ -f /etc/NetworkManager/dnsmasq-shared.d/audiopirx.conf ] || [ -f /etc/NetworkManager/conf.d/audiopirx-wifi-powersave.conf ]; then
    gone /etc/NetworkManager/dnsmasq-shared.d/audiopirx.conf /etc/NetworkManager/conf.d/audiopirx-wifi-powersave.conf
    systemctl reload NetworkManager 2>/dev/null || true
fi

# 5. config.txt : bloc du DAC retiré, audio du Pi rallumé (install.sh l'avait mis en commentaire)
BOOT=/boot/firmware; [ -d $BOOT/overlays ] || BOOT=/boot
CFG=$BOOT/config.txt
if [ -f "$CFG" ]; then
    say "config.txt"
    cp -p "$CFG" "$CFG.avant-desinstallation"
    sed -i '/^# AudioPiRx : DAC (bloc géré par install.sh, ne pas modifier)$/,/^# AudioPiRx : fin du DAC$/d' "$CFG"
    sed -i 's/^#dtparam=audio=on$/dtparam=audio=on/' "$CFG"
fi

# 6. Réglages et données d'AudioPiRx
if [ "$KEEP_CONF" = 1 ]; then
    say "réglages gardés : /etc/default/audiopirx*, /var/lib/audiopirx-page, /var/lib/audiopirx-sendspin*"
    gone /var/lib/audiopirx/src
else
    say "réglages et données"
    gone /etc/default/audiopirx /etc/default/audiopirx-* /etc/audiopirx /var/lib/audiopirx /var/lib/audiopirx-page \
         /var/lib/audiopirx-sendspin* /var/lib/private/audiopirx-sendspin*
fi
gone /dev/shm/audiopirx-* /run/audiopirx /run/audiopirx-*

# 7. Utilisateurs (sans droits) des lecteurs et du frontal de la page
if [ "$KEEP_CONF" != 1 ]; then
    for u in audiopirx audiopirx-page; do
        getent passwd "$u" >/dev/null && { userdel "$u" 2>/dev/null || echo "   (utilisateur $u non retiré)"; }
        getent group "$u" >/dev/null && groupdel "$u" 2>/dev/null
    done
fi

echo
echo "AudioPiRx est retiré. Redémarrez le Pi (sudo reboot) pour terminer le retrait de l'overlay du DAC."
echo "Paquets apt gardés (lecteurs, bluez-alsa, outils de compilation) : à retirer à la main si besoin."
