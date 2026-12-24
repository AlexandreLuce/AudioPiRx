"""Charge du traitement du son : repère une régression de calcul d'une version à l'autre (CI).

Compile engine/bench_dsp.c comme sur le Pi (-O3 -fno-math-errno), affiche le temps par période sur la machine, puis
compte les instructions d'une période sous valgrind (callgrind, boucle mesurée seule) : un nombre qui ne dépend ni de
la charge de la machine ni de sa vitesse, comparé à engine/bench_reference.txt. Plus de MARGE au-dessus : échec
(calcul ajouté sans le vouloir) ; nettement en dessous : la référence est à mettre à jour.

    python3 tests/test_bench.py                # essai (sans valgrind : temps seulement)
    python3 tests/test_bench.py --reference    # écrit la référence d'après cette machine (après un changement voulu)
"""
import os, re, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REF = os.path.join(ROOT, "engine", "bench_reference.txt")
CASES = ("simple", "max")
PERIODS = 400                                        # MEASURE de bench_dsp.c
MARGE = 0.10
fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "ÉCHEC ") + what, flush=True)
    fails += not ok


def read_ref():
    ref = {}
    try:
        for ln in open(REF, encoding="utf-8"):
            m = re.match(r"^(\w+)\s+(\d+)", ln)
            if m:
                ref[m.group(1)] = int(m.group(2))
    except OSError:
        pass
    return ref


def callgrind(exe, case, tmp):
    out = os.path.join(tmp, f"cg.{case}")
    subprocess.run(["valgrind", "--tool=callgrind", "--toggle-collect=bench_run", f"--callgrind-out-file={out}",
                    exe, case], check=True, capture_output=True, timeout=1200)
    txt = open(out, encoding="utf-8", errors="replace").read()
    m = re.search(r"^(?:summary|totals):\s+(\d+)", txt, re.M)
    return int(m.group(1)) // PERIODS if m else None


def main():
    tmp = tempfile.mkdtemp(prefix="audiopirx-bench-")
    try:
        exe = os.path.join(tmp, "bench_dsp")
        subprocess.run(["gcc", "-O3", "-fno-math-errno", "-Wall", "-Wextra", "-Werror", "-o", exe,
                        os.path.join(ROOT, "engine", "bench_dsp.c"), "-lm"], check=True)
        r = subprocess.run([exe], capture_output=True, text=True, check=True, timeout=300)
        print(r.stdout.strip())
        if not shutil.which("valgrind"):
            print("valgrind absent : instructions non comptées")
            return 0
        got = {c: callgrind(exe, c, tmp) for c in CASES}
        print("instructions par période : " + ", ".join(f"{c} {got[c]}" for c in CASES))
        check(all(got.values()), "callgrind : instructions comptées pour chaque cas")
        if "--reference" in sys.argv:
            with open(REF, "w", encoding="utf-8", newline="\n") as f:
                f.write("# Instructions par période de 256 trames (tests/test_bench.py, callgrind, gcc -O3 -fno-math-errno, "
                        "x86-64 de la CI)\n")
                for c in CASES:
                    f.write(f"{c} {got[c]}\n")
            print(f"référence écrite : {REF}")
            return 0
        ref = read_ref()
        if not ref:
            print("pas encore de référence (engine/bench_reference.txt) : --reference pour l'écrire")
            return 0
        for c in CASES:
            if c not in ref or not got[c]:
                continue
            ratio = got[c] / ref[c]
            check(ratio <= 1 + MARGE, f"{c} : {got[c]} instructions par période, référence {ref[c]} "
                  f"({(ratio - 1) * 100:+.1f} %, au plus +{MARGE * 100:.0f} %)")
            if ratio < 1 - MARGE:
                print(f"info  {c} : nettement moins de calcul que la référence : la mettre à jour (--reference)")
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
    print(f"\n{'Tout est bon' if not fails else 'À corriger'} : {fails} échec(s)")
    sys.exit(1 if fails else 0)
