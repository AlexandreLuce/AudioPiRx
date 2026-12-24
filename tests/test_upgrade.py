"""Mise à niveau des réglages : ce que chaque version publiée a écrit est relu à l'identique par celle-ci.

    python3 tests/test_upgrade.py

Pour chaque étiquette vX.Y.Z du dépôt, la page web de cette version (tirée de git) écrit des réglages de sortie
(zones, matrice, filtres) et d'égaliseurs, chacun à une valeur autre que celle par défaut ; la page actuelle les relit.
Chaque réglage commun aux deux versions (même nom, même nature) doit garder sa valeur. Le fichier de configuration
de la version (/etc/default/audiopirx) passe par tools/conf-merge.sh comme dans install.sh : valeurs gardées, clés
nouvelles ajoutées. Sans étiquettes (clone superficiel) : rien à vérifier, signalé.
"""
import io, json, os, re, shutil, subprocess, sys, tarfile, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = tempfile.mkdtemp(prefix="audiopirx-upgrade-")
fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what, flush=True)
    fails += not ok


def git(*a):
    return subprocess.run(["git", "-C", ROOT, *a], capture_output=True, check=True).stdout


def vkey(t):
    return tuple(int(x) for x in re.findall(r"\d+", t))


WRITER = r'''
import json, os, sys
sys.path.insert(0, sys.argv[1])
import audiopirx_web as w


def other(kind, arg, d):
    """Une valeur permise, autre que celle par défaut."""
    if kind in ("num", "int"):
        lo, hi = arg
        for f in (0.37, 0.71, 0.13, 1.0, 0.0):
            v = lo + (hi - lo) * f
            v = int(round(v)) if kind == "int" else round(v, 2)
            if v != d:
                return v
        return d
    if kind == "flag":
        return 0 if str(d) in ("1", "True") else 1
    if kind == "choice":
        return next((c for c in reversed(arg) if c != d), d)
    return "Essai mise a niveau"


dsp = w.dsp_clean({k: other(kind, arg, d) for k, (_, kind, arg, d) in w.DSPDEF.items()})
eqv = {}
for k, (_, lo, hi, d) in w.EQ.items():
    if k in getattr(w, "EQ_FLAGS", set()):
        eqv[k] = 0 if d else 1
    else:
        eqv[k] = next((v for v in (round(lo + (hi - lo) * f, 1) for f in (0.37, 0.71, 0.13)) if v != d), d)
eq = w.eq_clean(eqv)
w.DSPSTORE.set(dsp)
w.DSPSTORE.flush()
w.EQSTORE.set(eq)
w.EQSTORE.flush()
kinds = {k: [v[1], list(v[2]) if isinstance(v[2], (list, tuple)) else v[2]] for k, v in w.DSPDEF.items()}
print(json.dumps({"dsp": dsp, "eq": eq, "kinds": kinds, "eqdef": {k: list(v[1:3]) for k, v in w.EQ.items()}}))
'''

tags = sorted((t for t in git("tag", "-l", "v*").decode().split() if re.match(r"^v\d+\.\d+\.\d+$", t)), key=vkey)
if not tags:
    print("info  aucune étiquette de version (clone superficiel ?) : rien à vérifier", flush=True)

env0 = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", PYTHONIOENCODING="utf-8")
env0.pop("NOTIFY_SOCKET", None)
sys.path.insert(0, os.path.join(ROOT, "web"))
cur_dir = os.path.join(TMP, "actuel")
os.makedirs(cur_dir)
os.environ.update(AUDIOPIRX_WEB_RUN=os.path.join(cur_dir, "run"), AUDIOPIRX_CONF=os.path.join(cur_dir, "conf"),
                  AUDIOPIRX_DSP_SAVED=os.path.join(cur_dir, "dsp"), AUDIOPIRX_EQ_SAVED=os.path.join(cur_dir, "eq"))
import audiopirx_web as w  # noqa: E402

with open(os.path.join(TMP, "writer.py"), "w", encoding="utf-8") as f:
    f.write(WRITER)
for tag in tags:
    d = os.path.join(TMP, tag)
    src = os.path.join(d, "src")
    os.makedirs(os.path.join(d, "run"))
    with tarfile.open(fileobj=io.BytesIO(git("archive", "--format=tar", tag, "web", "engine", "conf", "plugins/sdk"))) as t:
        t.extractall(src)                              # sources de notre propre dépôt (étiquette git)
    env = dict(env0, AUDIOPIRX_WEB_RUN=os.path.join(d, "run"), AUDIOPIRX_CONF=os.path.join(d, "conf"),
               AUDIOPIRX_DSP_SAVED=os.path.join(d, "dsp"), AUDIOPIRX_EQ_SAVED=os.path.join(d, "eq"),
               AUDIOPIRX_AUTH=os.path.join(d, "auth.json"), AUDIOPIRX_LEVEL=os.path.join(d, "level"))
    shutil.copy(os.path.join(src, "conf", "audiopirx.conf"), os.path.join(d, "conf"))
    r = subprocess.run([sys.executable, os.path.join(TMP, "writer.py"), os.path.join(src, "web")], env=env,
                       capture_output=True, text=True, timeout=60, cwd=d)
    if r.returncode:
        check(False, f"{tag} : réglages écrits par cette version ({r.stderr.strip()[-300:]})")
        continue
    old = json.loads(r.stdout.strip().splitlines()[-1])

    # Sortie : chaque réglage commun, de même nature, garde sa valeur
    w.DSP_LIVE, w.DSP_SAVED = os.path.join(d, "run", "absent"), os.path.join(d, "dsp")
    new = w.read_dsp()
    same = [k for k in old["dsp"] if k in w.DSPDEF and w.DSPDEF[k][1] == old["kinds"][k][0]
            and (w.DSPDEF[k][1] not in ("num", "int") or list(w.DSPDEF[k][2]) == old["kinds"][k][1])
            and (w.DSPDEF[k][1] != "choice" or old["dsp"][k] in w.DSPDEF[k][2])]
    lost = [(k, old["dsp"][k], new.get(k)) for k in same if new.get(k) != old["dsp"][k]]
    gone = sorted(set(old["dsp"]) - set(w.DSPDEF))
    check(not lost and len(same) > 20, f"{tag} → actuelle : {len(same)} réglages de sortie relus à l'identique"
          + (f", perdus : {lost[:4]}" if lost else "") + (f" (retirés depuis : {', '.join(gone[:6])})" if gone else ""))

    # Égaliseurs
    w.EQ_LIVE, w.EQ_SAVED = os.path.join(d, "run", "absent"), os.path.join(d, "eq")
    neq = w.read_eq()
    common = [k for k in old["eq"] if k in w.EQ and list(w.EQ[k][1:3]) == old["eqdef"][k]]
    elost = [(k, old["eq"][k], neq.get(k)) for k in common if neq.get(k) != old["eq"][k]]
    check(not elost and len(common) > 20, f"{tag} → actuelle : {len(common)} réglages d'égaliseurs relus à l'identique"
          + (f", perdus : {elost[:4]}" if elost else ""))

    # Configuration : fusion d'install.sh (valeurs gardées, clés nouvelles ajoutées)
    conf = os.path.join(d, "conf")
    txt = re.sub(r"^RX_NAME=.*$", "RX_NAME=Salon essai", open(conf, encoding="utf-8").read(), flags=re.M)
    with open(conf, "w", encoding="utf-8", newline="\n") as f:
        f.write(txt.rstrip("\n") + "\nMON_REGLAGE=1")      # sans fin de ligne : la clé suivante ne doit pas s'y coller
    subprocess.run(["bash", os.path.join(ROOT, "tools", "conf-merge.sh"), os.path.join(ROOT, "conf", "audiopirx.conf"),
                    conf], check=True)
    txt = open(conf, encoding="utf-8").read()
    keys = re.findall(r"^([A-Z][A-Z0-9_]*)=", open(os.path.join(ROOT, "conf", "audiopirx.conf"), encoding="utf-8").read(), re.M)
    have = re.findall(r"^([A-Z][A-Z0-9_]*)=", txt, re.M)
    w.CONF = conf
    kv = w.read_kv(conf)
    check(set(keys) <= set(have) and kv.get("RX_NAME") == "Salon essai" and kv.get("MON_REGLAGE") == "1"
          and len(have) == len(set(have)),
          f"{tag} → actuelle : configuration complétée ({len(set(keys) - set(re.findall(r'^([A-Z][A-Z0-9_]*)=', open(os.path.join(src, 'conf', 'audiopirx.conf'), encoding='utf-8').read(), re.M)))} clé(s) ajoutée(s)), valeurs gardées, aucune en double")

if tags:
    check(vkey(tags[-1]) <= vkey("v" + w.RELEASE), f"dernière étiquette {tags[-1]} : pas plus récente que la version {w.RELEASE}")
shutil.rmtree(TMP, ignore_errors=True)
print("\nTout est bon : 0 échec(s)" if not fails else f"\nÀ corriger : {fails} échec(s)")
sys.exit(1 if fails else 0)
