"""Vérifie la syntaxe du JavaScript des pages (page web et pages des plugins) avec `node --check`.

    python3 tests/check_pages.py

Chaque bloc <script> sans attribut src est copié dans un fichier .js à part, puis passé à node. Les numéros de ligne
des erreurs sont ceux de la page ; pour la page web, rassemblée à partir de web/page, le morceau et sa ligne.
"""
import glob
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "web"))
import audiopirx_page as web_page  # noqa: E402

SCRIPT = re.compile(r"<script(?P<attrs>[^>]*)>(?P<code>.*?)</script[^>]*>", re.S | re.I)

fails = 0
WEB = os.path.join(ROOT, "web", "page", "index.html")
# morceaux oubliés dans le plan, ou inclus deux fois
parts = [os.path.basename(f) for f in web_page.files() if f != WEB]
plan = re.findall(r"<!-- inclure : (\S+) -->", open(WEB, encoding="utf-8").read())
if sorted(plan) != parts:
    fails += 1
    print("ÉCHEC web/page : morceaux du plan et fichiers différents : %s" % sorted(set(plan) ^ set(parts) or plan))
else:
    print("ok    web/page : %d morceaux, tous dans le plan" % len(parts))
pages = [WEB] + sorted(glob.glob(os.path.join(ROOT, "plugins", "*", "*.html")))
with tempfile.TemporaryDirectory() as tmp:
    for page in pages:
        text = web_page.build() if page == WEB else open(page, encoding="utf-8").read()
        rel = os.path.relpath(page, ROOT)
        n = 0
        for m in SCRIPT.finditer(text):
            if "src=" in m.group("attrs") or not m.group("code").strip():
                continue
            n += 1
            # même numéro de ligne que dans la page : autant de lignes vides que de lignes avant le bloc
            code = "\n" * text.count("\n", 0, m.start("code")) + m.group("code")
            js = os.path.join(tmp, "%s-%d.js" % (rel.replace(os.sep, "_"), n))
            open(js, "w", encoding="utf-8").write(code)
            r = subprocess.run(["node", "--check", js], capture_output=True, text=True)
            if r.returncode:
                fails += 1
                msg = (r.stderr or r.stdout).replace(js, rel)
                if page == WEB:
                    msg = re.sub(re.escape(rel) + r":(\d+)", lambda m: web_page.where(int(m.group(1))), msg)
                print("ÉCHEC %s, script %d :\n%s" % (rel, n, msg))
            else:
                print("ok    %s, script %d" % (rel, n))
        if not n:
            print("ok    %s (aucun script)" % rel)

print("\nTout est bon : 0 échec(s)" if not fails else "\n%d échec(s)" % fails)
sys.exit(1 if fails else 0)
