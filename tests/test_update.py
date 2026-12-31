"""Mises à jour : archive vérifiée avant install.sh (empreinte SHA-256, signature ssh), avec un faux GitHub local.

    python3 tests/test_update.py

Vérifie : archive jointe à la version dont l'empreinte est bonne, installée ; archive modifiée refusée ; version
ancienne sans empreinte installée avec un avertissement ; jeton envoyé à GitHub mais pas au stockage vers lequel
GitHub renvoie ; avec une clé de signature installée : SHA256SUMS signé exigé, mauvaise signature refusée (si
ssh-keygen -Y est là). install.sh n'est pas lancé (remplacé par un enregistreur).
"""
import hashlib, http.server, io, json, os, shutil, subprocess, sys, tarfile, tempfile, threading

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = tempfile.mkdtemp(prefix="audiopirx-update-")
TAG = "v9.9.9"
fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what, flush=True)
    fails += not ok


def make_tar(marker):
    b = io.BytesIO()
    with tarfile.open(fileobj=b, mode="w:gz") as t:
        for name, data in ((f"audiopirx-{TAG}/install.sh", b"#!/bin/bash\necho " + marker + b"\n"),
                           (f"audiopirx-{TAG}/web/audiopirx_web.py", b'VERSION = "9.9.9"\nRELEASE = "9.9.9"\n')):
            i = tarfile.TarInfo(name)
            i.size, i.mode = len(data), 0o755
            t.addfile(i, io.BytesIO(data))
    return b.getvalue()


SRV = {"files": {}, "assets": [], "auth": []}         # contenu servi ; en-têtes Authorization reçus


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, body=b"", ctype="application/octet-stream", loc=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        if loc:
            self.send_header("Location", loc)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        host = self.headers.get("Host", "")
        SRV["auth"].append((self.path, host, self.headers.get("Authorization")))
        if self.path.startswith("/repos/o/r/releases?"):
            rel = {"tag_name": TAG, "name": "AudioPiRx 9.9.9", "draft": False, "prerelease": True,
                   "tarball_url": f"{API}/repos/o/r/tarball/{TAG}",
                   "assets": [{"name": n, "url": f"{API}/repos/o/r/releases/assets/{k}", "size": len(SRV["files"][n])}
                              for k, n in enumerate(SRV["assets"])]}
            return self.send(200, json.dumps([rel]).encode(), "application/json")
        if self.path.startswith("/repos/o/r/releases/assets/"):
            if self.headers.get("Accept") != "application/octet-stream":
                return self.send(415)
            name = SRV["assets"][int(self.path.rsplit("/", 1)[1])]
            return self.send(302, loc=f"http://localhost:{PORT}/blob/{name}")     # autre hôte : stockage de GitHub
        if self.path.startswith("/blob/"):
            return self.send(200, SRV["files"][self.path[6:]])
        if self.path == f"/repos/o/r/tarball/{TAG}":
            return self.send(200, SRV["files"]["tarball"])
        if self.path == f"/o/r/{TAG}/release.json":
            return self.send(404)
        return self.send(404)


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
PORT = srv.server_address[1]
API = f"http://127.0.0.1:{PORT}"
threading.Thread(target=srv.serve_forever, daemon=True).start()

os.environ.update(AUDIOPIRX_UPDATE_API=API, AUDIOPIRX_UPDATE_RAW=API, AUDIOPIRX_UPDATE_REPO="o/r",
                  AUDIOPIRX_UPDATE_CONF=os.path.join(TMP, "conf"), AUDIOPIRX_UPDATE_LIB=os.path.join(TMP, "lib"),
                  AUDIOPIRX_UPDATE_RUN=os.path.join(TMP, "run"), AUDIOPIRX_UPDATE_SIGNERS=os.path.join(TMP, "signers"))
os.makedirs(os.environ["AUDIOPIRX_UPDATE_RUN"])
with open(os.environ["AUDIOPIRX_UPDATE_CONF"], "w") as f:
    f.write('UPDATE_CHECK="1"\nUPDATE_TOKEN="jeton_essai"\n')
sys.path.insert(0, os.path.join(ROOT, "web"))
import audiopirx_update as u  # noqa: E402

RAN, RC, HEALTH = [], {}, []                           # install.sh lancés ; code rendu par version ; santé vue


def fake_install(jb, root):
    txt = open(os.path.join(root, "install.sh")).read()
    RAN.append(txt)
    return next((c for k, c in RC.items() if k in txt), 0)


u._run_install = fake_install
HEALTHY = u.healthy                                     # la vraie, essayée à la fin
u.healthy = lambda say=print, limit=None: HEALTH.pop(0) if HEALTH else True


def publish(archive, sums=None, sig=None, assets=True):
    SRV["files"].clear()
    SRV["files"]["tarball"] = make_tar(b"tarball-github")
    SRV["assets"] = []
    if assets:
        name = f"audiopirx-{TAG}.tar.gz"
        SRV["files"][name] = archive
        SRV["files"]["SHA256SUMS"] = sums if sums is not None else \
            f"{hashlib.sha256(archive).hexdigest()}  {name}\n".encode()
        SRV["assets"] = [name, "SHA256SUMS"]
        if sig is not None:
            SRV["files"]["SHA256SUMS.sig"] = sig
            SRV["assets"].append("SHA256SUMS.sig")


def install():
    RAN.clear()
    SRV["auth"].clear()
    st = u.check()
    if st.get("error"):
        return {"state": "error", "error": "vérification : " + st["error"]}
    u.do_install()
    return u.job() or {}


good = make_tar(b"archive-jointe")

# 0. Vérification du jour et bouton « Vérifier » à la fois : aucun fichier provisoire partagé
bad = []


def hammer(k):
    for i in range(60):
        try:
            u._write(os.path.join(TMP, "essai"), str(k) * 5000)
        except FileNotFoundError as e:                  # fichier provisoire renommé par un autre fil
            bad.append(repr(e))
        except PermissionError:                         # Windows seul : cible en cours de remplacement
            pass


ts = [threading.Thread(target=hammer, args=(k,)) for k in range(4)]
for t in ts:
    t.start()
for t in ts:
    t.join()
txt = open(os.path.join(TMP, "essai")).read()
check(not bad and len(txt) == 5000 and len(set(txt)) == 1, f"écritures à la fois : fichier entier, aucune perdue ({len(bad)} erreur(s))")

# 1. Archive jointe, empreinte bonne
publish(good)
j = install()
check(j.get("state") == "ok" and RAN == ["#!/bin/bash\necho archive-jointe\n"],
      f"archive jointe à la version, empreinte SHA-256 bonne : installée ({j.get('error') or j.get('state')})")
check("empreinte SHA-256 vérifiée" in (j.get("log") or ""), "journal : empreinte vérifiée")
check(u.summary()["integrity"] == "sha256", "page : archive vérifiée par son empreinte SHA-256")
blob = [a for p, h, a in SRV["auth"] if p.startswith("/blob/")]
check(any(a == "Bearer jeton_essai" for p, h, a in SRV["auth"] if "/assets/" in p) and blob and not any(blob),
      "jeton envoyé à GitHub, pas au stockage vers lequel GitHub renvoie")

# 2. Archive modifiée après l'empreinte
publish(make_tar(b"archive-modifiee"), sums=f"{hashlib.sha256(good).hexdigest()}  audiopirx-{TAG}.tar.gz\n".encode())
j = install()
check(j.get("state") == "error" and "empreinte" in (j.get("error") or "") and not RAN,
      f"archive modifiée : refusée, install.sh pas lancé ({j.get('error')})")
check(not os.path.exists(os.path.join(u.WORK, "release.tar.gz")), "archive refusée effacée")

# 3. Archive absente de SHA256SUMS
publish(good, sums=b"0" * 64 + b"  autre.tar.gz\n")
j = install()
check(j.get("state") == "error" and "absent" in (j.get("error") or "") and not RAN,
      f"archive absente de SHA256SUMS : refusée ({j.get('error')})")

# 4. Version ancienne : archive de GitHub seule
publish(good, assets=False)
j = install()
check(j.get("state") == "ok" and RAN == ["#!/bin/bash\necho tarball-github\n"] and "non vérifiée" in (j.get("log") or ""),
      "version sans empreinte publiée (ancienne) : installée, avec l'avertissement « non vérifiée »")
check(u.summary()["integrity"] == "none", "page : version sans empreinte signalée")

# 5. Clé de signature installée
check(u.sums_for(f"{'a' * 64}  x.tar.gz\n{'b' * 64} *y.tar.gz\n", "y.tar.gz") == "b" * 64 and
      u.sums_for("n'importe quoi\n", "x") is None, "lecture de SHA256SUMS (mode texte et binaire)")
kg = shutil.which("ssh-keygen")
probe = subprocess.run([kg, "-Y", "sign"], capture_output=True, text=True) if kg else None
if os.name == "nt" or not kg or "Too few arguments" not in (probe.stderr + probe.stdout) and "usage" not in (probe.stderr + probe.stdout).lower():
    print("info  ssh-keygen -Y absent (ou Windows) : signatures non vérifiées ici", flush=True)
else:
    def key(n):
        p = os.path.join(TMP, n)
        subprocess.run([kg, "-q", "-t", "ed25519", "-N", "", "-f", p, "-C", n], check=True)
        return p

    def sign(k, data):
        p = os.path.join(TMP, "sums")
        with open(p, "wb") as f:
            f.write(data)
        subprocess.run([kg, "-q", "-Y", "sign", "-f", k, "-n", "audiopirx-release", p], check=True)
        with open(p + ".sig", "rb") as f:
            sig = f.read()
        os.unlink(p + ".sig")
        return sig

    k1, k2 = key("cle1"), key("cle2")
    with open(k1 + ".pub") as f:
        pub = f.read().split()
    with open(u.SIGNERS, "w", encoding="utf-8") as f:
        f.write(f"# signataires\naudiopirx namespaces=\"audiopirx-release\" {pub[0]} {pub[1]}\n")
    sums = f"{hashlib.sha256(good).hexdigest()}  audiopirx-{TAG}.tar.gz\n".encode()
    publish(good, sums=sums, sig=sign(k1, sums))
    j = install()
    check(j.get("state") == "ok" and RAN and "signature de SHA256SUMS vérifiée" in (j.get("log") or ""),
          f"clé installée, SHA256SUMS signé par elle : installée ({j.get('error') or 'ok'})")
    check(u.summary()["integrity"] == "signed", "page : empreinte signée")
    publish(good, sums=sums)
    j = install()
    check(j.get("state") == "error" and "non signé" in (j.get("error") or "") and not RAN,
          f"clé installée, SHA256SUMS sans signature : refusée ({j.get('error')})")
    publish(good, sums=sums, sig=sign(k2, sums))
    j = install()
    check(j.get("state") == "error" and "signature refusée" in (j.get("error") or "") and not RAN,
          f"clé installée, signature d'une autre clé : refusée ({(j.get('error') or '')[:80]})")
    other = make_tar(b"archive-modifiee")
    publish(other, sums=sums, sig=sign(k1, sums))
    j = install()
    check(j.get("state") == "error" and "empreinte" in (j.get("error") or "") and not RAN,
          "clé installée, bonne signature mais archive modifiée : refusée")
    publish(good, assets=False)
    j = install()
    check(j.get("state") == "error" and "sans empreinte signée" in (j.get("error") or "") and not RAN,
          f"clé installée, version ancienne sans empreinte : refusée ({j.get('error')})")
    check(u.summary()["integrity"] == "refused", "page : installation refusée annoncée (bouton caché)")
    with open(u.SIGNERS, "w", encoding="utf-8") as f:
        f.write("# aucune clé\n\n")
    check(u.signers() == "", "fichier des signataires sans clé (commentaires seuls) : aucune signature exigée")

# 6. Retour automatique à la version d'avant
with open(u.SIGNERS, "w", encoding="utf-8") as f:
    f.write("")
for d, word in (("current", "version-installee"), ("previous", "version-precedente")):
    os.makedirs(os.path.join(u.SRC, d), exist_ok=True)
    with open(os.path.join(u.SRC, d, "install.sh"), "w") as f:
        f.write(f"#!/bin/bash\necho {word}\n")
publish(good)
RC.clear()
RC["archive-jointe"] = 1                               # install.sh de la nouvelle version s'arrête en route
j = install()
check(j.get("state") == "error" and j.get("rolled_back") and "version d'avant réinstallée" in (j.get("error") or "")
      and [r.split()[-1] for r in RAN] == ["archive-jointe", "version-installee"],
      f"install.sh arrêté en route : version d'avant (current) réinstallée ({j.get('error')})")
RC.clear()
HEALTH[:] = [False, True]                              # nouvelle version installée, mais le moteur ne tient pas
j = install()
check(j.get("state") == "error" and j.get("rolled_back") and "ne démarre pas" in (j.get("error") or "")
      and [r.split()[-1] for r in RAN] == ["archive-jointe", "version-precedente"],
      f"nouvelle version qui ne démarre pas : version précédente réinstallée ({j.get('error')})")
HEALTH[:] = [True]
j = install()
check(j.get("state") == "ok" and not j.get("rolled_back") and len(RAN) == 1, "nouvelle version qui démarre : gardée")

# Santé : moteur relancé en boucle, page qui ne répond pas
real = (u._active, u._restarts, u._page_answers)
cnt = [0]


def restarts(unit):
    cnt[0] += 1
    return str(cnt[0])


u._active, u._page_answers, u._restarts, u.HEALTH_STABLE_S = (lambda unit: "active"), (lambda: True), restarts, 1
msgs = []
check(not HEALTHY(msgs.append, 3) and "relancé" in msgs[-1], f"santé : moteur relancé en boucle vu ({msgs[-1]})")
u._restarts = lambda unit: "0"
check(HEALTHY(msgs.append, 5), "santé : page et moteur stables pendant le temps voulu")
u._page_answers = lambda: False
check(not HEALTHY(msgs.append, 3) and "ne répond pas" in msgs[-1], "santé : page qui ne répond pas vue")
u._active, u._restarts, u._page_answers = real

srv.shutdown()
shutil.rmtree(TMP, ignore_errors=True)
print("\nTout est bon : 0 échec(s)" if not fails else f"\nÀ corriger : {fails} échec(s)")
sys.exit(1 if fails else 0)
