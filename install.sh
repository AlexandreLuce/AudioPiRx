#!/bin/bash
# Installation et mise à jour d'AudioPiRx (moteur audio, sources VBAN, Snapcast, AirPlay, DLNA, Bluetooth, page web,
# plugins) sur Raspberry Pi 2 à 5 (et Pi 400, 500, Zero 2 W, CM3 à CM5), Raspberry Pi OS Lite trixie, 32 ou 64 bits.
# Relancer ce script après un « git pull » met tout à jour ; les réglages (/etc/default/audiopirx, -dsp, -eq) sont
# conservés.
set -e
[ "$(id -u)" = 0 ] || { echo "Lancer avec sudo"; exit 1; }
cd "$(dirname "$0")"

# Matériel et système : avertissement seulement (l'installation continue)
MODEL=""; [ -r /proc/device-tree/model ] && MODEL=$(tr -d '\0' < /proc/device-tree/model)
. /etc/os-release
echo "Matériel : ${MODEL:-inconnu} · système : $PRETTY_NAME ($(dpkg --print-architecture))"
case "$MODEL" in
    "Raspberry Pi "[2345]*|"Raspberry Pi Zero 2"*|"Raspberry Pi Compute Module "[345]*) ;;
    *) echo "ATTENTION : modèle non prévu ; AudioPiRx fonctionne sur Raspberry Pi 2 à 5 (connecteur GPIO à 40 broches, I2S)." ;;
esac
[ "$VERSION_CODENAME" = trixie ] \
    || echo "ATTENTION : système « ${VERSION_CODENAME:-inconnu} » ; AudioPiRx est prévu pour Raspberry Pi OS trixie (Debian 13)."

# 1. Dépendances. Le cœur d'abord (moteur, VBAN, page web) ; puis chaque source, à part : une source absente des
#    dépôts n'empêche pas les autres
PKGS="build-essential libasound2-dev libasound2-plugins alsa-utils python3 avahi-daemon"
dpkg -s $PKGS >/dev/null 2>&1 || { apt-get update; apt-get install -y $PKGS; }
optional() {    # optional "description" paquet…
    local what=$1; shift
    dpkg -s "$@" >/dev/null 2>&1 && return 0
    { apt-get update -qq && apt-get install -y --no-install-recommends "$@"; } \
        || echo "ATTENTION : $what non installé (accès internet ?) ; relancer plus tard."
}
optional "Snapcast (snapclient)" snapclient
optional "AirPlay (shairport-sync)" shairport-sync
optional "DLNA (gmediarender)" gmediarender gstreamer1.0-alsa gstreamer1.0-plugins-base gstreamer1.0-plugins-good \
    gstreamer1.0-plugins-ugly gstreamer1.0-libav
optional "Bluetooth (bluez-alsa)" bluez bluez-alsa-utils python3-dbus python3-gi
optional "Sendspin (environnement Python)" python3-venv python3-numpy
# Les paquets lancent leur propre service, sur la carte par défaut : AudioPiRx lance les siens à la place
for s in snapclient shairport-sync gmediarender bluealsa-aplay; do
    systemctl disable --now "$s" 2>/dev/null || true
done

# 2. Moteur audio et source VBAN
# Compilé sur le Pi lui-même : optimisé pour son processeur (-mcpu=native), boucles des filtres déroulées (-O3),
# fonctions mathématiques en ligne (-fno-math-errno : lrint, sqrt sans errno). Pi 3 : ≈ 15 % de calcul en moins.
CPU_FLAGS="-O3 -fno-math-errno"
if [ "$(uname -m)" = armv7l ] && grep -qw neon /proc/cpuinfo && grep -qw vfpv4 /proc/cpuinfo; then
    CPU_FLAGS="$CPU_FLAGS -march=armv7-a -mfpu=neon-vfpv4"
elif echo 'int main(void){return 0;}' | gcc -mcpu=native -x c -o /dev/null - 2>/dev/null; then
    CPU_FLAGS="$CPU_FLAGS -mcpu=native"
fi
gcc -Wall $CPU_FLAGS -o /tmp/audiopirx-engine engine/audiopirx_engine.c -pthread -lasound -lm
gcc -Wall $CPU_FLAGS -pthread -o /tmp/audiopirx-vban vban/audiopirx_vban.c -lasound -lm
install -m 755 /tmp/audiopirx-engine /usr/local/bin/audiopirx-engine
install -m 755 /tmp/audiopirx-vban /usr/local/bin/audiopirx-vban
rm -f /tmp/audiopirx-engine /tmp/audiopirx-vban
install -m 755 bluetooth/audiopirx_btagent.py /usr/local/bin/audiopirx-btagent.py

# 3. Configuration (jamais écrasée ; nouvelles clés ajoutées)
# Réglages apparus depuis l'installation : ajoutés avec leur valeur par défaut (les valeurs déjà réglées sont gardées)
bash tools/conf-merge.sh conf/audiopirx.conf /etc/default/audiopirx
[ -f /etc/default/audiopirx-dsp ] || cp conf/audiopirx-dsp.conf /etc/default/audiopirx-dsp
[ -f /etc/default/audiopirx-eq ] || cp conf/audiopirx-eq.conf /etc/default/audiopirx-eq
grep -q '^DLNA_UUID=.' /etc/default/audiopirx \
    || sed -i "s/^DLNA_UUID=.*/DLNA_UUID=$(cat /proc/sys/kernel/random/uuid)/" /etc/default/audiopirx
. /etc/default/audiopirx

# 4. Overlay du DAC et module Loopback. Bloc AudioPiRx à la fin de config.txt, dans une section [all], réécrit à
#    chaque installation (changement de DAC_OVERLAY pris en compte)
BOOT=/boot/firmware; [ -d $BOOT/overlays ] || BOOT=/boot
CFG=$BOOT/config.txt
BEGIN="# AudioPiRx : DAC (bloc géré par install.sh, ne pas modifier)"
END="# AudioPiRx : fin du DAC"
sed -i "/^$BEGIN\$/,/^$END\$/d" $CFG
sed -i 's/^dtparam=audio=on/#dtparam=audio=on/' $CFG        # audio intégré (prise casque) coupé : le DAC seul
# Bloc : overlay du DAC (vide : carte USB ou HDMI, rien à charger) ; prise casque du Pi rallumée si c'est la sortie
# choisie (DAC_JACK=1). Le même bloc est écrit par la page web (onglet Sortie, « Carte son »).
BLOCK=""
[ -n "$DAC_OVERLAY" ] && BLOCK="dtoverlay=$DAC_OVERLAY"
# carte I2S jouant en carte supplémentaire (le DAC principal est alors USB, HDMI ou la prise casque)
[ -n "$DAC_EXTRA_OVERLAY" ] && [ "$DAC_EXTRA_OVERLAY" != "$DAC_OVERLAY" ] && BLOCK="${BLOCK:+$BLOCK
}dtoverlay=$DAC_EXTRA_OVERLAY"
[ "${DAC_JACK:-0}" = 1 ] && BLOCK="${BLOCK:+$BLOCK
}dtparam=audio=on"
if [ -n "$BLOCK" ]; then
    printf '%s\n[all]\n%s\n%s\n' "$BEGIN" "$BLOCK" "$END" >> $CFG
fi
# Loopback : 8 sous-voies ; VBAN 2/3 utilisent aussi les deux premières dans le sens inverse
echo "options snd-aloop index=10 id=Loopback pcm_substreams=8" > /etc/modprobe.d/audiopirx-loopback.conf
echo "snd-aloop" > /etc/modules-load.d/audiopirx.conf
modprobe snd-aloop 2>/dev/null || true

# 5. Sorties ALSA des sources converties à la fréquence du moteur ; VBAN 2/3 ont leurs voies Loopback inverses dédiées.
#    En AC-3, sortie optique encodée (plugin a52). La page réécrit cette configuration au changement de fréquence.
python3 -B web/audiopirx_dac.py --alsa > /etc/alsa/conf.d/60-audiopirx.conf.new
mv /etc/alsa/conf.d/60-audiopirx.conf.new /etc/alsa/conf.d/60-audiopirx.conf

# 6. Bluetooth : bluez-alsa en récepteur A2DP seul, codecs SBC, aptX et aptX HD (s'il sait les décoder)
if dpkg -s bluez-alsa-utils >/dev/null 2>&1; then
    BA=$(command -v bluealsad || command -v bluealsa || true)
    BAUNIT=bluealsa.service; systemctl cat bluealsad.service >/dev/null 2>&1 && BAUNIT=bluealsad.service
    if [ -n "$BA" ]; then
        CODECS=""
        for c in aptX aptX-HD; do "$BA" --help 2>&1 | grep -qi -- "$c" && CODECS="$CODECS -c $c"; done
        install -d /etc/systemd/system/$BAUNIT.d
        printf '# AudioPiRx : récepteur A2DP seul (le téléphone envoie, le Pi joue)\n[Service]\nExecStart=\nExecStart=%s -S -p a2dp-sink -c SBC%s\n' \
            "$BA" "$CODECS" > /etc/systemd/system/$BAUNIT.d/audiopirx-recepteur.conf
        sed "s/bluealsa.service/$BAUNIT/g" systemd/audiopirx-bluetooth.service > /etc/systemd/system/audiopirx-bluetooth.service
    fi
fi

# 7. Utilisateur des lecteurs (Snapcast, AirPlay, DLNA, Bluetooth) : système, sans droits, groupe audio
getent passwd audiopirx >/dev/null || useradd --system --no-create-home --home-dir /nonexistent \
    --shell /usr/sbin/nologin --groups audio audiopirx

# 8. Page web et plugins. Aucun plugin n'est installé ici : on les ajoute depuis la page web (onglet Plugins). Les
#    plugins déjà installés (/opt/audiopirx-plugins/ID) ne sont pas touchés.
install -d /opt/audiopirx-web /opt/audiopirx-plugins/lib
install -m 644 web/audiopirx_web.py web/audiopirx_plugins.py web/audiopirx_hardware.py web/audiopirx_systemd.py \
    web/audiopirx_update.py web/audiopirx_wifi.py web/audiopirx_backup.py web/audiopirx_auth.py web/audiopirx_dac.py \
    web/audiopirx_diag.py web/audiopirx_health.py web/audiopirx_front.py web/audiopirx_page.py \
    engine/audiopirx_bus.py /opt/audiopirx-web/
# La page, en un seul fichier rassemblé à partir de web/page
python3 web/audiopirx_page.py /opt/audiopirx-web/index.html
chmod 644 /opt/audiopirx-web/index.html
# Accès à la page : empreinte du mot de passe et sessions, lisibles par root seul. Un mot de passe mis dans l'ancienne
# unité (AUDIOPIRX_WEB_PASSWORD, en clair) est repris avant que l'unité ne soit remplacée.
install -d -m 700 /etc/audiopirx
# Frontal de la page (port 80, mot de passe, sessions) : utilisateur à lui, sans autre droit ; fichier de l'accès chez
# lui. Lien à l'ancienne place : une version d'avant (retour en arrière) garde le même mot de passe
id -u audiopirx-page >/dev/null 2>&1 || useradd --system --user-group --no-create-home --home-dir /nonexistent \
    --shell /usr/sbin/nologin audiopirx-page
install -d -m 700 -o audiopirx-page -g audiopirx-page /var/lib/audiopirx-page
AUTH=/var/lib/audiopirx-page/web-auth.json
if [ -f /etc/audiopirx/web-auth.json ] && [ ! -L /etc/audiopirx/web-auth.json ]; then
    mv -f /etc/audiopirx/web-auth.json "$AUTH"
fi
AUDIOPIRX_AUTH="$AUTH" python3 /opt/audiopirx-web/audiopirx_auth.py --migrate \
    || echo "ATTENTION : mot de passe de la page non repris"
if [ -f "$AUTH" ]; then
    chown audiopirx-page:audiopirx-page "$AUTH"
    chmod 600 "$AUTH"
fi
ln -sfn "$AUTH" /etc/audiopirx/web-auth.json
# Versions des composants installés (page web, moteur, VBAN, Sendspin, plugins fournis) : comparées à la dernière
# version publiée par la vérification des mises à jour (onglet Système)
python3 web/audiopirx_update.py --manifest . /opt/audiopirx-web/release.json
# Signataires des versions : une mise à jour depuis la page doit être signée par l'un d'eux dès qu'une clé est là.
# Fichier du dépôt sans clé (commentaires seuls) : celui du Pi est gardé tel quel.
if grep -qv '^[[:space:]]*\(#\|$\)' conf/release-signers 2>/dev/null; then
    install -m 644 conf/release-signers /etc/audiopirx/release-signers
fi
install -m 644 plugins/sdk/audiopirx_plugin.py engine/audiopirx_bus.py /opt/audiopirx-plugins/lib/
rm -rf /opt/audiopirx-web/plugins
install -d /opt/audiopirx-web/plugins
for d in plugins/*/; do
    [ -f "${d}plugin.json" ] && cp -r "${d%/}" /opt/audiopirx-web/plugins/
done
find /opt/audiopirx-web/plugins -name __pycache__ -prune -exec rm -rf {} +
chmod -R u=rwX,go=rX /opt/audiopirx-web/plugins

# Lecteurs Sendspin (un programme, trois services) : aiosendspin (versions figées, celles de Music Assistant) dans son propre environnement ;
# numpy du système pour le volume
if command -v python3 >/dev/null && python3 -c 'import venv' 2>/dev/null; then
    install -d /opt/audiopirx-sendspin /usr/local/lib/audiopirx
    install -m 644 engine/audiopirx_bus.py /usr/local/lib/audiopirx/
    install -m 755 sendspin/audiopirx_sendspin.py /opt/audiopirx-sendspin/
    install -m 644 sendspin/requirements.txt /opt/audiopirx-sendspin/
    [ -x /opt/audiopirx-sendspin/venv/bin/python ] || python3 -m venv --system-site-packages /opt/audiopirx-sendspin/venv
    /opt/audiopirx-sendspin/venv/bin/pip install -q --disable-pip-version-check \
        --extra-index-url https://www.piwheels.org/simple -r /opt/audiopirx-sendspin/requirements.txt \
        || echo "ATTENTION : aiosendspin non installé (accès internet ?) ; relancer plus tard."
fi

# 9. Services. Journal borné (carte SD) : pris en compte au prochain démarrage de journald (redémarrage du Pi)
install -d /etc/systemd/journald.conf.d
install -m 644 conf/journald-audiopirx.conf /etc/systemd/journald.conf.d/audiopirx.conf
for u in systemd/*.service; do
    [ "$(basename "$u")" = audiopirx-bluetooth.service ] && [ -f /etc/systemd/system/audiopirx-bluetooth.service ] && continue
    cp "$u" /etc/systemd/system/
done
# Ancien mot de passe en clair d'un complément d'unité : repris plus haut, retiré ici
for f in /etc/systemd/system/audiopirx-web.service.d/*.conf; do
    [ -f "$f" ] && grep -q AUDIOPIRX_WEB_PASSWORD "$f" && sed -i '/AUDIOPIRX_WEB_PASSWORD/d' "$f"
done
# Noms acceptés par la page (AUDIOPIRX_WEB_HOSTS) d'un complément de l'unité de la page : passés au frontal
for f in /etc/systemd/system/audiopirx-web.service.d/*.conf; do
    if [ -f "$f" ] && grep -q AUDIOPIRX_WEB_HOSTS "$f" && [ ! -e /etc/systemd/system/audiopirx-front.service.d/hosts.conf ]; then
        install -d /etc/systemd/system/audiopirx-front.service.d
        { echo "[Service]"; grep AUDIOPIRX_WEB_HOSTS "$f"; } > /etc/systemd/system/audiopirx-front.service.d/hosts.conf
    fi
done
systemctl daemon-reload
systemctl enable audiopirx-engine audiopirx-web
systemctl restart audiopirx-engine audiopirx-web audiopirx-front
source_unit() {     # source_unit DRAPEAU commande unités…
    local flag=$1 cmd=$2; shift 2
    if grep -q "^$flag=1" /etc/default/audiopirx && command -v "$cmd" >/dev/null; then
        { systemctl enable "$@" && systemctl restart "$@"; } || echo "ATTENTION : $* ne démarre pas (journalctl -u $1)"
    else
        systemctl disable --now "$@" 2>/dev/null || true
    fi
}
if grep -qE '^(VBAN_ENABLED|VBAN2_ENABLED|VBAN3_ENABLED)=1' /etc/default/audiopirx && command -v audiopirx-vban >/dev/null; then
    { systemctl enable audiopirx-vban && systemctl restart audiopirx-vban; } || echo "ATTENTION : audiopirx-vban ne démarre pas (journalctl -u audiopirx-vban)"
else
    systemctl disable --now audiopirx-vban 2>/dev/null || true
fi
source_unit SNAPCAST_ENABLED snapclient audiopirx-snapcast
source_unit AIRPLAY_ENABLED shairport-sync audiopirx-airplay
source_unit DLNA_ENABLED gmediarender audiopirx-dlna
source_unit SENDSPIN_ENABLED /opt/audiopirx-sendspin/venv/bin/python audiopirx-sendspin
source_unit SENDSPIN2_ENABLED /opt/audiopirx-sendspin/venv/bin/python audiopirx-sendspin2
source_unit SENDSPIN3_ENABLED /opt/audiopirx-sendspin/venv/bin/python audiopirx-sendspin3
if grep -q '^BLUETOOTH_ENABLED=1' /etc/default/audiopirx && command -v bluealsa-aplay >/dev/null; then
    rfkill unblock bluetooth 2>/dev/null || true
    systemctl restart "$BAUNIT" 2>/dev/null || true
fi
source_unit BLUETOOTH_ENABLED bluealsa-aplay audiopirx-btagent audiopirx-bluetooth

# Wi-Fi (Pi 3, 4, 5, Zero 2 W ; NetworkManager), comme AudioPiTx : point d'accès de secours quand le Pi n'a plus de
# réseau. Réglages propres à chaque Pi (nom, mot de passe tiré au hasard) créés une fois dans /etc/default/audiopirx-wifi.
# Portail captif : sur le point d'accès, toute adresse mène à la page (DNS du point d'accès).
if systemctl is-active -q NetworkManager; then
    python3 /opt/audiopirx-web/audiopirx_wifi.py --init
    if [ -d /etc/NetworkManager ]; then
        install -d /etc/NetworkManager/dnsmasq-shared.d
        echo "address=/#/10.42.0.1" > /etc/NetworkManager/dnsmasq-shared.d/audiopirx.conf
        # Économie d'énergie du Wi-Fi coupée par défaut, pour tout réseau ajouté plus tard (les réseaux déjà
        # connus sont corrigés par « --init » ci-dessus et à chaque démarrage du service audiopirx-wifi) : sinon le
        # son reçu arrive par rafales
        install -d /etc/NetworkManager/conf.d
        printf '# AudioPiRx : le son arrive par rafales si la carte Wi-Fi s'"'"'endort entre deux trames\n[connection]\nwifi.powersave = 2\n' \
            > /etc/NetworkManager/conf.d/audiopirx-wifi-powersave.conf
    fi
    systemctl enable audiopirx-wifi
    systemctl restart audiopirx-wifi
else
    systemctl disable --now audiopirx-wifi 2>/dev/null || true
fi

# 10. Sources installées gardées pour « Réinstaller la version précédente » (onglet Système) : la version installée
#     (current) et la précédente (previous). Un retour en arrière lance install.sh depuis previous : les deux
#     s'échangent. Réglage des mises à jour (jeton GitHub du dépôt privé) : /etc/default/audiopirx-update, root seul.
KEEP=/var/lib/audiopirx/src
HERE=$(pwd -P)
install -d -m 755 /var/lib/audiopirx
install -d -m 700 "$KEEP"
if [ -f /etc/default/audiopirx-update ]; then
    chmod 600 /etc/default/audiopirx-update
else
    install -m 600 /dev/null /etc/default/audiopirx-update
    printf '%s\n' "# Mises à jour d'AudioPiRx : vérification quotidienne sur GitHub (onglet Système)" 'UPDATE_CHECK="1"' \
        "# Dépôt privé : jeton GitHub en lecture seule (contenu du dépôt), envoyé à GitHub seulement" 'UPDATE_TOKEN=""' \
        > /etc/default/audiopirx-update
fi
if [ "$HERE" = "$KEEP/previous" ]; then
    rm -rf "$KEEP/swap"
    [ -d "$KEEP/current" ] && mv "$KEEP/current" "$KEEP/swap"
    mv "$KEEP/previous" "$KEEP/current"
    [ -d "$KEEP/swap" ] && mv "$KEEP/swap" "$KEEP/previous"
elif [ "$HERE" != "$KEEP/current" ]; then
    rm -rf "$KEEP/next"
    install -d "$KEEP/next"
    tar -C "$HERE" --exclude=./.git --exclude=./docs --exclude=__pycache__ -cf - . | tar -C "$KEEP/next" --no-same-owner -xf -
    rm -rf "$KEEP/previous"
    [ -d "$KEEP/current" ] && mv "$KEEP/current" "$KEEP/previous"
    mv "$KEEP/next" "$KEEP/current"
fi

echo
echo "OK. Première installation, ou DAC changé : redémarrez (sudo reboot)."
echo "Page web : http://$(hostname -I | cut -d' ' -f1)"
echo "Essai des voies sans source : speaker-test -D audiopirx_test -c 2 -t sine -f 440"
