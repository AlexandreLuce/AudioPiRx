"""Sauvegarde et restauration de la configuration d'AudioPiRx (onglet Système de la page web), reprises d'AudioPiTx.

Le fichier exporté (JSON) contient : sources en marche, zones et matrice de sortie (onglets Sortie et Mixage : sources,
niveaux, correcteurs, volumes, voies), égaliseurs, filtre et effets, Wi-Fi (point d'accès de secours, pays, réseaux
connus) et plugins installés avec leurs réglages. Sans l'option « mots de passe », les mots de passe (réglages de type
mot de passe des plugins, Wi-Fi) n'y figurent pas : à la restauration, les valeurs déjà présentes sur le Pi sont gardées.

Réglages d'usine (factory) : la même restauration, avec les valeurs d'installation, et les plugins retirés.

Ce qui est propre à un Pi n'est pas exporté : nom d'hôte, carte son (/etc/default/audiopirx : DAC, voies, fréquence),
identité Sendspin (appairages Music Assistant), jeton GitHub des mises à jour.

À la restauration, chaque valeur est vérifiée avec les mêmes règles que la page ; une valeur refusée est ignorée, le
reste est appliqué. Les plugins absents sont installés depuis le catalogue fourni (en arrière-plan) ; ceux venus d'une
autre source sont à réinstaller à la main.
"""
import re, threading, time

FORMAT = 1
_LOCK = threading.Lock()
JOB = {}                                    # restauration des plugins en cours


def _job(**kw):
    with _LOCK:
        JOB.update(kw, t=time.time())


def export(web, with_secrets=False):
    """web : module de la page (réglages et fonctions de lecture)."""
    plugins, wifi = web.plugins, web.wifi
    host = web.host_info()
    conf = web.read_kv(web.CONF)
    data = {
        "audiopirx": "configuration", "format": FORMAT, "version": web.VERSION, "release": web.RELEASE,
        "exported": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "from": {"hostname": host.get("hostname"), "model": host.get("model"),
                 "output": conf.get("RX_OUTPUT", ""), "channels": conf.get("RX_CHANNELS", "")},
        "secrets": bool(with_secrets),
        "sources": {sid: conf.get(flag) == "1" for sid, (_, flag, _u, _c) in web.SOURCES.items()},
        "dsp": web.read_dsp(),
        "eq": {k: v for k, v in web.read_eq().items() if k not in web.EQ_SERVER},
        "plugins": [],
    }
    lst = plugins.listing()
    catalog_ids = {c["id"] for c in lst["catalog"]}
    for p in lst["plugins"]:
        if p.get("error"):
            continue
        secret = {s["key"] for s in p.get("settings", []) if s.get("type") == "password"}
        data["plugins"].append({
            "id": p["id"], "name": p.get("name"), "version": p.get("version"),
            "source": "catalog" if p["id"] in catalog_ids else "external",
            "enabled": p.get("service", {}).get("UnitFileState") == "enabled",
            "settings": {k: v for k, v in (p.get("conf") or {}).items() if with_secrets or k not in secret},
        })
    if wifi.wifi_device():
        c = wifi.read_conf()
        w = {"ap": {"enabled": c["WIFI_AP_ENABLED"] == "1", "ssid": c["WIFI_AP_SSID"],
                    "delay": int(c["WIFI_AP_DELAY"])},
             "country": wifi.country()}
        if with_secrets:
            w["ap"]["password"] = c["WIFI_AP_PASSWORD"]
            w["networks"] = wifi.network_secrets()
        else:
            w["networks"] = [{"ssid": n["ssid"], "hidden": n["hidden"]} for n in wifi.known_networks()]
        data["wifi"] = w
    return data


def restore(web, d):
    """Applique un fichier exporté. Retourne la liste des messages [(niveau, texte)]."""
    if not isinstance(d, dict) or d.get("audiopirx") != "configuration":
        raise ValueError("ce fichier n'est pas une sauvegarde de configuration AudioPiRx")
    if d.get("format") != FORMAT:
        raise ValueError(f"format de sauvegarde {d.get('format')!r} inconnu (attendu : {FORMAT})")
    plugins, wifi = web.plugins, web.wifi
    rep = []

    # Sources en marche ou arrêtées
    src = d.get("sources")
    if isinstance(src, dict):
        conf, on, off, miss = web.read_kv(web.CONF), [], [], []
        for sid, want in src.items():
            if sid not in web.SOURCES or not isinstance(want, bool):
                continue
            label, flag = web.SOURCES[sid][0], web.SOURCES[sid][1]
            if want == (conf.get(flag) == "1"):
                continue
            try:
                web.set_source_enabled(sid, want)
                (on if want else off).append(label)
            except RuntimeError:
                miss.append(label)
        if on or off:
            rep.append(("ok", "Sources : " + " ; ".join(x for x in (
                "mises en marche : " + ", ".join(on) if on else "", "arrêtées : " + ", ".join(off) if off else "") if x)))
        if miss:
            rep.append(("warn", "Sources non installées sur ce Pi (relancer install.sh), laissées arrêtées : " + ", ".join(miss)))

    # Zones, mixage et matrice de sortie
    dsp = d.get("dsp")
    if isinstance(dsp, dict) and dsp:
        with web.LOCK:
            cur = web.read_dsp()
            cur.update({k: v for k, v in dsp.items() if k in web.DSP_TABLE})
            web.DSPSTORE.set(web.dsp_clean(cur))
        web.DSPSTORE.flush()
        n = web.read_kv(web.CONF).get("RX_CHANNELS", "")
        src_n = (d.get("from") or {}).get("channels", "")
        rep.append(("ok", "Zones, mixage et matrice de sortie appliqués"
                    + (f" (sauvegarde faite pour {src_n} voies, ce Pi en a {n} : vérifier l'onglet Sortie)"
                       if src_n and n and src_n != n else "")))

    # Égaliseurs, filtre, effets (en service selon les plugins)
    eq = d.get("eq")
    if isinstance(eq, dict) and eq:
        with web.LOCK:
            cur = web.read_eq()
            cur.update({k: v for k, v in eq.items() if k in web.EQ and k not in web.EQ_SERVER})
            web.EQSTORE.set(web.eq_clean(cur))
        web.EQSTORE.flush()
        rep.append(("ok", "Égaliseurs, filtre et effets appliqués"))

    # Wi-Fi
    w = d.get("wifi")
    if isinstance(w, dict):
        if not wifi.wifi_device():
            rep.append(("info", "Wi-Fi : ce Pi n'a pas de Wi-Fi, réglages Wi-Fi ignorés"))
        else:
            ap = dict(w.get("ap") if isinstance(w.get("ap"), dict) else {})
            if re.match(r"^AudioPiRx-[0-9A-F]{4}$", str(ap.get("ssid", ""))):
                ap.pop("ssid")                              # nom propre à l'autre Pi : ce Pi garde le sien
            try:
                c = wifi.clean_ap(ap, wifi.read_conf())
                wifi.write_conf(c)
                wifi.request("reload")
                rep.append(("ok", "Point d'accès de secours : réglages appliqués"))
            except ValueError as e:
                rep.append(("warn", f"Point d'accès de secours : {e}"))
            if w.get("country") and w["country"] != wifi.country():
                try:
                    wifi.set_country(w["country"])
                    rep.append(("ok", f"Pays Wi-Fi : {w['country']}"))
                except (ValueError, RuntimeError) as e:
                    rep.append(("warn", f"Pays Wi-Fi : {e}"))
            known = {n["ssid"] for n in wifi.known_networks()}
            added, skipped = [], []
            for n in w.get("networks") or []:
                if not isinstance(n, dict) or not n.get("ssid"):
                    continue
                if n.get("psk"):
                    try:
                        wifi.save_network(n["ssid"], n["psk"], bool(n.get("hidden")))
                        added.append(n["ssid"])
                    except (ValueError, RuntimeError) as e:
                        rep.append(("warn", f"Réseau « {n['ssid']} » : {e}"))
                elif n["ssid"] not in known:
                    skipped.append(n["ssid"])
            if added:
                rep.append(("ok", "Réseaux Wi-Fi enregistrés : " + ", ".join(added)))
            if skipped:
                rep.append(("info", "Réseaux sans mot de passe dans la sauvegarde, à ajouter à la main : "
                            + ", ".join(skipped)))

    # Plugins
    items = [dict(p, id=plugins.RENAMED.get(p["id"], p["id"])) for p in (d.get("plugins") or [])
             if isinstance(p, dict) and isinstance(p.get("id"), str) and plugins.ID_RX.match(p["id"])]
    if items:
        installed = set(plugins.installed_ids())
        catalog_ids = {c["id"] for c in plugins.catalog()}
        todo = [p for p in items if p["id"] in installed or p["id"] in catalog_ids]
        missing = [p.get("name") or p["id"] for p in items if p not in todo]
        if missing:
            rep.append(("warn", "Plugins à réinstaller à la main (ni installés, ni fournis) : " + ", ".join(missing)))
        if todo:
            with _LOCK:
                if JOB.get("state") == "running":
                    rep.append(("warn", "Plugins : une restauration est déjà en cours"))
                    return rep
                JOB.clear()
                JOB.update(state="running", msg="Plugins : restauration…", t=time.time(), log=[])
            threading.Thread(target=_plugins, args=(plugins, todo), daemon=True).start()
            rep.append(("info", f"Plugins : {len(todo)} en cours de restauration (installation éventuelle "
                                "depuis le catalogue, réglages, marche / arrêt), voir l'onglet Plugins"))
    return rep


def factory(web):
    """Réglages d'usine : sources en marche comme à l'installation, zones, mixage, matrice, égaliseurs, filtre et effets
    par défaut, plugins retirés, installation hors catalogue interdite. Gardés : carte son et matériel
    (/etc/default/audiopirx), Wi-Fi, accès à la page, mises à jour, identité Sendspin. Retourne [(niveau, texte)]."""
    plugins = web.plugins
    with _LOCK:
        if JOB.get("state") == "running":
            raise RuntimeError("une restauration des plugins est en cours : réessayez quand elle sera finie")
    rep = restore(web, {"audiopirx": "configuration", "format": FORMAT, "sources": dict(web.FACTORY_SOURCES),
                        "dsp": web.dsp_clean({}),
                        "eq": {k: v for k, v in web.eq_clean({}).items() if k not in web.EQ_SERVER}})
    gone, kept = [], []
    for pid in list(plugins.installed_ids()):
        try:
            gone.append(plugins.uninstall(pid))
        except (KeyError, RuntimeError, OSError) as e:
            kept.append(f"{pid} ({e})")
    if gone:
        rep.append(("ok", "Plugins retirés : " + ", ".join(gone)))
    if kept:
        rep.append(("warn", "Plugins non retirés : " + ", ".join(kept)))
    with web.LOCK:
        web.update_kv(web.CONF, {"PLUGIN_URL_INSTALL": "0"})
    rep.append(("info", "Gardés : carte son, Wi-Fi, accès à la page, mises à jour, appairages Sendspin"))
    return rep


def _wait_install(plugins, timeout=1800):
    t0 = time.time()
    while time.time() - t0 < timeout:
        with plugins.LOCK:
            st = plugins.JOB.get("state")
            msg = plugins.JOB.get("msg", "")
        if st != "running":
            return st, msg
        time.sleep(1)
    return "error", "installation trop longue"


def _plugins(plugins, items):
    notes = []
    for p in items:
        pid, name = p["id"], p.get("name") or p["id"]
        try:
            if pid not in plugins.installed_ids():
                _job(msg=f"Plugins : installation de {name}…")
                _wait_install(plugins)                      # une installation à la fois
                plugins.start_install("catalog", pid)
                st, msg = _wait_install(plugins)
                if st != "ok":
                    notes.append(f"{name} : {msg}")
                    continue
            values = p.get("settings") if isinstance(p.get("settings"), dict) else {}
            if values:
                plugins.save_settings(pid, values)
            plugins.set_enabled(pid, bool(p.get("enabled")))
            notes.append(f"{name} : restauré, {'en marche' if p.get('enabled') else 'arrêté'}")
        except (ValueError, RuntimeError, KeyError, OSError) as e:
            notes.append(f"{name} : {e}")
    _job(state="ok", msg="Plugins : " + " ; ".join(notes), log=notes)
