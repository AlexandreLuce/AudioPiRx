/*
 * bench_dsp.c : charge du traitement du son d'AudioPiRx, période par période (mix.h, eq.h, fx.h, dsp.h).
 *
 *   gcc -O3 -fno-math-errno -Wall -o bench_dsp engine/bench_dsp.c -lm
 *   ./bench_dsp                  # les deux cas : temps par période et part du temps réel
 *   ./bench_dsp simple|bandes|max   # un seul cas (tests/test_bench.py compte simple et max sous callgrind)
 *
 * Chaque période (256 trames à 48 kHz, 5,33 ms) passe comme dans le moteur : mélange des sources A, B, C de chaque
 * zone avec leurs correcteurs (mix_run), égaliseurs, filtre et effets de la zone (eq_process), puis matrice de
 * sortie et filtres des voies (dsp_process_z).
 *   simple : 1 zone, une source, stéréo au bit près (rien à calculer : le cas le plus courant) ;
 *   bandes : simple, avec la mesure du niveau des 4 + 10 bandes (page ouverte sur les égaliseurs, bandmeter.h) ;
 *   max    : 4 zones, chacune avec ses 3 sources et leurs correcteurs, égaliseur paramétrique (4 bandes) et 10
 *            bandes, deux filtres résonants 24 dB, sirène qui sonne, délai à puces, écho, réverbération et limiteur ;
 *            8 voies en 2 × 4 voies, filtres LR8, retards, subsonique : le plus lourd que la page permette.
 * Seule la boucle mesurée (bench_run) est comptée par callgrind (--toggle-collect=bench_run), après une mise en
 * route qui laisse les fondus et les glissements de réglages finir.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bandmeter.h"
#include "dsp.h"
#include "eq.h"
#include "mix.h"

#define RATE    48000.0
#define PERIOD  256
#define WARM    400                                  /* ≈ 2 s : fondus et glissements finis */
#define MEASURE 400

static int32_t src_buf[4][3][2 * PERIOD], zbuf[4][2 * PERIOD], din[PERIOD * 4 * 2], outb[PERIOD * DSP_MAX_OUT];
static uint32_t rnd = 12345;

static void noise(int32_t *b, int n)                 /* bruit à -12 dBFS environ, 24 bits utiles */
{
    int i;
    for (i = 0; i < n; i++) {
        rnd = rnd * 1664525u + 1013904223u;
        b[i] = (int32_t)((rnd >> 8) & 0x3FFFFF) - 0x200000;
        b[i] *= 256;
    }
}

typedef struct {
    int nz, nsrc, bands;
    bandm_t bm;
    eq_t bt;                                         /* réglages vus par la mesure : les deux égaliseurs activés */
    mixz_t mg[4];
    eqp_t eqp[4];
    dsp_t d;
    double tg[4][MIX_NS], tone[4][MIX_NS][TONE_NB], k;
} bench_t;

static void setup(bench_t *b, int max, int bands)
{
    dsp_cfg_t c;
    eq_t e;
    int z, s, j, i;
    memset(b, 0, sizeof *b);
    b->nz = max ? 4 : 1;
    b->bands = bands;
    bm_init(&b->bm, RATE);
    bm_zone(&b->bm, 0);
    eq_default(&b->bt);
    b->bt.eq_on = b->bt.geq_on = 1;
    b->nsrc = max ? 3 : 1;
    b->k = mix_coef(PERIOD, RATE);
    eq_default(&e);
    if (max) {
        static const char *kv[][2] = {
            {"EQ_ON", "1"}, {"EQ_B1_GAIN", "3"}, {"EQ_B2_GAIN", "-2"}, {"EQ_B3_GAIN", "2"}, {"EQ_B4_GAIN", "-3"},
            {"GEQ_ON", "1"}, {"GEQ_1", "2"}, {"GEQ_3", "-1"}, {"GEQ_5", "1.5"}, {"GEQ_7", "-2"}, {"GEQ_9", "1"},
            {"FLT_ON", "1"}, {"FLT_BYPASS", "0"}, {"FLT_TYPE", "0"}, {"FLT_SLOPE", "1"}, {"FLT_FREQ", "3000"},
            {"FLT_RES", "40"}, {"FLT2_BYPASS", "0"}, {"FLT2_SLOPE", "1"}, {"SIR_ON", "1"}, {"SIR_LEVEL", "-30"},
            {"DLY_ON", "1"}, {"DLY_BYPASS", "0"}, {"DLY_MODE", "1"}, {"LIM_ON", "1"},
            {"FX_ON", "1"}, {"FX_BYPASS", "0"}, {"ECHO_LEVEL", "30"}, {"ECHO_TIME", "350"}, {"ECHO_FB", "40"}, {"ECHO_TONE", "4000"},
            {"ECHO_PING", "1"}, {"REV_LEVEL", "25"}, {"REV_SIZE", "60"}, {"REV_TIME", "2.5"}, {"REV_DAMP", "40"},
            {"REV_PRE", "20"}};
        for (i = 0; i < (int)(sizeof kv / sizeof kv[0]); i++)
            eq_parse_kv(&e, kv[i][0], kv[i][1]);
    }
    for (z = 0; z < b->nz; z++) {
        mix_init(&b->mg[z], RATE);
        eq_init(&b->eqp[z], RATE, &e);
        b->eqp[z].sir.gate = max;
        for (s = 0; s < MIX_NS; s++) {
            b->tg[z][s] = s < b->nsrc ? (s ? 0.5 : 1.0) : 0.0;
            for (j = 0; j < TONE_NB; j++)
                b->tone[z][s][j] = max ? (j == 1 ? -2.0 : 3.0) : 0.0;
        }
    }
    dsp_cfg_default(&c, max ? 8 : 2);
    if (max) {
        c.n_zones = 2;
        c.slope = 48;
        for (i = 0; i < 8; i++) {                    /* 2 × 4 voies : sub, grave, médium, aigu ; zones 1 et 2 */
            int band = (i / 2) % 4;
            c.o[i].zone = i / 4 < 1 ? 0 : 1;
            c.o[i].src = i % 2 ? SRC_R : SRC_L;
            c.o[i].hp = band == 0 ? 0.0 : band == 1 ? 80.0 : band == 2 ? 500.0 : 3500.0;
            c.o[i].lp = band == 0 ? 80.0 : band == 1 ? 500.0 : band == 2 ? 3500.0 : 0.0;
            c.o[i].gain_db = -1.5 * band;
            c.o[i].delay_ms = 0.3 * band;
            c.o[i].subsonic = band == 0 ? 20.0 : 0.0;
            c.o[i].invert = band == 2;
        }
    }
    dsp_init(&b->d, RATE, &c);
}

static void period(bench_t *b)
{
    int z, i;
    for (z = 0; z < b->nz; z++) {
        memcpy(zbuf[z], src_buf[z][0], sizeof zbuf[z]);
        mix_run(&b->mg[z], zbuf[z], b->nsrc > 1 ? src_buf[z][1] : NULL, b->nsrc > 2 ? src_buf[z][2] : NULL, PERIOD,
                b->tg[z], (const double (*)[TONE_NB])b->tone[z], b->k);
        eq_process(&b->eqp[z], zbuf[z], PERIOD);
        if (b->bands && z == 0)
            bm_run(&b->bm, &b->bt, zbuf[z], PERIOD);
        for (i = 0; i < PERIOD; i++) {
            din[(i * b->nz + z) * 2] = zbuf[z][2 * i];
            din[(i * b->nz + z) * 2 + 1] = zbuf[z][2 * i + 1];
        }
    }
    dsp_process_z(&b->d, din, b->nz, outb, PERIOD);
}

__attribute__((noinline)) void bench_run(bench_t *b, int n)
{
    int i;
    for (i = 0; i < n; i++)
        period(b);
}

static double run_case(const char *name, int max, int bands)
{
    static bench_t b;
    struct timespec t0, t1;
    double ns, budget = PERIOD / RATE * 1e9;
    int z, s;
    for (z = 0; z < 4; z++)
        for (s = 0; s < 3; s++)
            noise(src_buf[z][s], 2 * PERIOD);
    setup(&b, max, bands);
    for (z = 0; z < WARM; z++)
        period(&b);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    bench_run(&b, MEASURE);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / MEASURE;
    printf("%-7s %9.1f µs par période de %d trames (%5.2f %% du temps réel, sur un cœur)\n", name, ns / 1e3, PERIOD,
           100.0 * ns / budget);
    for (z = 0; z < b.nz; z++)
        eq_free(&b.eqp[z]);
    dsp_free(&b.d);
    return ns;
}

int main(int argc, char **argv)
{
    const char *only = argc > 1 ? argv[1] : "";
    if (*only && strcmp(only, "simple") && strcmp(only, "bandes") && strcmp(only, "max")) {
        fprintf(stderr, "usage : %s [simple|bandes|max]\n", argv[0]);
        return 2;
    }
    printf("périodes mesurées : %d (après %d de mise en route)\n", MEASURE, WARM);
    if (!*only || !strcmp(only, "simple"))
        run_case("simple", 0, 0);
    if (!*only || !strcmp(only, "bandes"))
        run_case("bandes", 0, 1);
    if (!*only || !strcmp(only, "max"))
        run_case("max", 1, 0);
    return 0;
}
