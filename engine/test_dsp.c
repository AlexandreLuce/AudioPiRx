/*
 * test_dsp.c : vérifie le traitement du son d'AudioPiRx (dsp.h, eq.h), sans Raspberry Pi ni carte son.
 *
 *   gcc -O2 -Wall -o test_dsp engine/test_dsp.c -lm && ./test_dsp
 *
 * - stéréo à 0 dB : sortie identique à l'entrée au bit près ; mono : (G + D) / 2 ;
 * - 2, 3 et 4 voies en LR2, LR4, LR8 : somme des voies plate, voies à −6 dB à la coupure, atténuation hors bande ;
 * - 2.1 (G, D, Sub) et 2 × 4 voies sur 8 sorties : voies à leur place dans les trames ;
 * - retard, polarité, gain, subsonique, écrêtage compté, fondu sans saut lors d'un changement de branchement ;
 * - égaliseurs : hors service sans effet (bit près), bande paramétrique et bande du 10 bandes à +6 dB ;
 * - égaliseurs fidèles à leur courbe jusqu'à 20 kHz ; filtre double et kills ; sirène dub ; délai analogique ;
 *   limiteur ; valeur non finie rattrapée ; au bit près dès que rien n'agit ;
 * - mélange des sources A, B, C d'une zone et correcteur graves / médiums / aigus de chacune ;
 * - mixage (mixer.h) : bypass au bit près, chaque départ vers son seul effet, retours, coupures, avant ou après le fader,
 *   place des filtres, silence exact, passage aux effets en série sans clic, réglages extrêmes ;
 * - réglages changés pendant la lecture (égaliseurs, correcteur, fréquences des voies) : pas de claquement ;
 * - latence (reserve.h) : VBAN direct simulé (paquets de 256 trames, gigue, horloges à ±300 ppm) : réserve tenue à
 *   10 ms sans manque ; à-coups du réseau : la réserve grandit, puis redescend au minimum.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "bandmeter.h"
#include "dsp.h"
#include "eq.h"
#include "mix.h"
#include "reserve.h"
#define TB3_NO_FILE                     /* la lecture du fichier du plugin : essayée dans AP-Plugins */
#include "../plugins/bass33/bass33.h"
#define TR8_NO_FILE
#include "../plugins/beat88/beat88.h"
#define SMP_NO_FILE
#include "../plugins/sampler/sampler.h"

#define FS 48000.0
#define LATE 78                                      /* retard du limiteur à 48 kHz, trames */
#define N  32768

static int failures;

static void check(int ok, const char *what, double got)
{
    printf("%s  %-66s %10.4f\n", ok ? "ok  " : "ÉCHEC", what, got);
    if (!ok)
        failures++;
}

static double H[DSP_MAX_OUT][N];

/* Réponse impulsionnelle de chaque voie de sortie (gl, gr : impulsion sur G, sur D). */
static void impulse(const dsp_cfg_t *c, int gl, int gr)
{
    static int32_t in[2 * N], out[DSP_MAX_OUT * N];
    dsp_t d;
    int i, k;
    memset(in, 0, sizeof in);
    in[0] = gl ? 1 << 28 : 0;                         /* 1/8 de la pleine échelle : marge pour +12 dB */
    in[1] = gr ? 1 << 28 : 0;
    dsp_init(&d, FS, c);
    dsp_process(&d, in, out, N);
    for (k = 0; k < c->n_out; k++)
        for (i = 0; i < N; i++)
            H[k][i] = out[i * c->n_out + k] / 268435456.0;
    dsp_free(&d);
}

static double mag_db(const double *h, double f)
{
    double re = 0.0, im = 0.0, w = 2.0 * M_PI * f / FS;
    int i;
    for (i = 0; i < N; i++) {
        re += h[i] * cos(w * i);
        im -= h[i] * sin(w * i);
    }
    return 10.0 * log10(re * re + im * im + 1e-300);
}

static double sum_db(int from, int n, double f)
{
    static double s[N];
    int i, k;
    for (i = 0; i < N; i++)
        for (s[i] = 0.0, k = from; k < from + n; k++)
            s[i] += H[k][i];
    return mag_db(s, f);
}

/* Voies d'une entrée découpée aux coupures e[0..ne-1], sur les sorties first à first + ne. */
static void bands(dsp_cfg_t *c, int src, int first, const double *e, int ne)
{
    int i;
    for (i = 0; i <= ne; i++) {
        c->o[first + i].src = src;
        c->o[first + i].hp = i ? e[i - 1] : 0.0;
        c->o[first + i].lp = i < ne ? e[i] : 0.0;
    }
}

static void test_stereo_mono(void)
{
    static int32_t in[2 * 4096], out[2 * 4096];
    dsp_cfg_t c;
    dsp_t d;
    int i, bp, worst = 0;
    srand(1);
    for (i = 0; i < 2 * 4096; i++)
        in[i] = (int32_t)(((uint32_t)rand() << 16) ^ (uint32_t)rand());
    dsp_cfg_default(&c, 2);
    dsp_init(&d, FS, &c);
    bp = dsp_process(&d, in, out, 4096);
    check(bp == 1 && memcmp(in, out, sizeof in) == 0, "stéréo 0 dB : identique au bit près", bp);
    c.volume_db[0] = -6.0;
    dsp_set(&d, &c);
    for (i = 0; i < 20; i++)
        bp = dsp_process(&d, in, out, 4096);
    check(bp == 0 && fabs(out[10] / (double)in[10] - 0.501187) < 1e-4, "stéréo −6 dB : gain 0,5012 après lissage",
          out[10] / (double)in[10]);
    dsp_free(&d);

    for (i = 0; i < 2 * 4096; i++)
        in[i] /= 4;
    dsp_cfg_default(&c, 2);
    c.o[0].src = c.o[1].src = SRC_M;
    dsp_init(&d, FS, &c);
    dsp_process(&d, in, out, 4096);
    for (i = 0; i < 4096; i++) {
        int e = abs((int)(((int64_t)in[2 * i] + in[2 * i + 1]) / 2 - out[2 * i]));
        if (out[2 * i] != out[2 * i + 1])
            e = INT32_MAX;
        if (e > worst)
            worst = e;
    }
    check(worst <= 1, "mono : (G + D) / 2 sur les deux voies, écart max (LSB)", worst);
    dsp_free(&d);
}

/* ne + 1 voies d'une même entrée : somme plate, chaque coupure à −6 dB, atténuation deux octaves plus loin. */
static void test_ways(int slope, const double *e, int ne)
{
    static const double att[3] = { -20.0, -42.0, -85.0 };
    dsp_cfg_t c;
    char what[120];
    double worst = 0.0, f, v, lo, hi;
    int i, k = slope == 12 ? 0 : slope == 24 ? 1 : 2;

    dsp_cfg_default(&c, ne + 1);
    c.slope = slope;
    bands(&c, SRC_L, 0, e, ne);
    impulse(&c, 1, 0);
    for (f = 20.0; f <= 20000.0; f *= 1.0471285)
        if (fabs(v = sum_db(0, ne + 1, f)) > fabs(worst))
            worst = v;
    snprintf(what, sizeof what, "LR%d, %d voies, coupures %.0f…%.0f Hz : somme plate, écart max (dB)", slope / 6,
             ne + 1, e[0], e[ne - 1]);
    check(fabs(worst) < 0.01, what, worst);
    for (i = 0; i < ne; i++) {                       /* LR2 : pentes douces, les coupures voisines s'en mêlent */
        double tol = slope == 12 ? 0.5 : 0.3;
        lo = mag_db(H[i], e[i]);
        hi = mag_db(H[i + 1], e[i]);
        snprintf(what, sizeof what, "LR%d, coupure %5.0f Hz : voies voisines à −6 dB (±%.1f)", slope / 6, e[i], tol);
        check(fabs(lo + 6.02) < tol && fabs(hi + 6.02) < tol, what, fabs(lo + 6.02) > fabs(hi + 6.02) ? lo : hi);
    }
    lo = mag_db(H[0], e[0] * 4.0);
    hi = mag_db(H[ne], e[ne - 1] / 4.0);
    snprintf(what, sizeof what, "LR%d : grave à 4 fc et aigu à fc/4 sous %.0f dB", slope / 6, att[k]);
    check(lo < att[k] && hi < att[k], what, lo > hi ? lo : hi);
}

static void test_layouts(void)
{
    static const double e3[3] = { 100.0, 800.0, 5000.0 };
    dsp_cfg_t c;
    int k, ok;

    /* 2.1 : G et D au-dessus de 80 Hz, Sub = M en dessous, sur 3 voies ; son sur G seul */
    dsp_cfg_default(&c, 3);
    c.o[0].hp = c.o[1].hp = 80.0;
    c.o[2].src = SRC_M;
    c.o[2].lp = 80.0;
    impulse(&c, 1, 0);
    check(fabs(mag_db(H[2], 80.0) + 6.02 + 6.02) < 0.05 && mag_db(H[1], 1000.0) < -200.0 && fabs(mag_db(H[0], 2000.0)) < 0.01,
          "2.1 : Sub = (G + D) / 2 à −6 dB à 80 Hz, D muette, G plate à 2 kHz", mag_db(H[2], 80.0));

    /* 2 × 4 voies sur 8 sorties : G sur 1, 3, 5, 7 ; D sur 2, 4, 6, 8 ; son sur D seul */
    dsp_cfg_default(&c, 8);
    for (k = 0; k < 4; k++) {
        c.o[2 * k].src = SRC_L;
        c.o[2 * k + 1].src = SRC_R;
        c.o[2 * k].hp = c.o[2 * k + 1].hp = k ? e3[k - 1] : 0.0;
        c.o[2 * k].lp = c.o[2 * k + 1].lp = k < 3 ? e3[k] : 0.0;
    }
    impulse(&c, 0, 1);
    ok = 1;
    for (k = 0; k < 4; k++)
        ok &= mag_db(H[2 * k], 1000.0) < -200.0;
    check(ok && fabs(mag_db(H[1], 20.0)) < 0.05 && fabs(mag_db(H[7], 19000.0)) < 0.05,
          "2 × 4 voies : G muettes, grave D plat à 20 Hz, aigu D plat à 19 kHz", mag_db(H[7], 19000.0));
}

/* 2 zones : zone 1 sur les voies 1-2, zone 2 sur les voies 3-4, volumes séparés. */
static void test_zones(void)
{
    static int32_t in[4 * 64], out[4 * 64];
    dsp_cfg_t c;
    dsp_t d;
    int i, ok = 1;
    dsp_cfg_default(&c, 4);
    c.n_zones = 2;
    c.o[2].zone = c.o[3].zone = 1;
    c.o[2].src = SRC_L;
    c.o[3].src = SRC_R;
    c.volume_db[1] = -6.0206;                          /* gain 0,5 */
    for (i = 0; i < 64; i++) {
        in[4 * i] = 1000 * i;  in[4 * i + 1] = -1000 * i;    /* zone 1 : G, D */
        in[4 * i + 2] = 3000 * i; in[4 * i + 3] = 7000 * i;  /* zone 2 : G, D */
    }
    dsp_init(&d, FS, &c);
    dsp_process_z(&d, in, 2, out, 64);
    for (i = 0; i < 64; i++)
        ok &= out[4 * i] == 1000 * i && out[4 * i + 1] == -1000 * i
           && abs(out[4 * i + 2] - 1500 * i) <= 1 && abs(out[4 * i + 3] - 3500 * i) <= 1;
    check(ok, "2 zones : zone 1 sur les voies 1-2, zone 2 (−6 dB) sur les voies 3-4", ok);
    dsp_free(&d);
}

static void test_options(void)
{
    static double a0[N], a1[N];
    dsp_cfg_t c;
    double e = 0.0;
    int i;

    dsp_cfg_default(&c, 2);
    c.o[0].src = c.o[1].src = SRC_M;
    c.o[0].lp = c.o[1].hp = 120.0;
    impulse(&c, 1, 1);
    memcpy(a0, H[0], sizeof a0);
    memcpy(a1, H[1], sizeof a1);

    c.o[0].delay_ms = 1.0;                             /* 48 échantillons */
    c.o[1].invert = 1;
    impulse(&c, 1, 1);
    for (i = 0; i < N - 48; i++)
        e += fabs(a0[i] - H[0][i + 48]) + fabs(a1[i] + H[1][i]);
    check(e < 1e-4, "retard du grave 1 ms (48 éch.) et aigu inversé", e);

    c.o[0].delay_ms = 0.0;
    c.o[1].invert = 0;
    c.o[0].gain_db = -6.0;
    impulse(&c, 1, 1);
    check(fabs(mag_db(H[0], 40.0) - mag_db(a0, 40.0) + 6.0) < 0.01, "gain du grave −6 dB",
          mag_db(H[0], 40.0) - mag_db(a0, 40.0));

    c.o[0].gain_db = 0.0;
    c.o[0].subsonic = 25.0;
    impulse(&c, 1, 1);
    e = mag_db(H[0], 25.0) - mag_db(a0, 25.0);
    check(e < -2.9 && e > -3.2, "subsonique 25 Hz : −3 dB à 25 Hz", e);
    check(fabs(mag_db(H[1], 1000.0) - mag_db(a1, 1000.0)) < 1e-6, "subsonique : hors groupe, aigu inchangé",
          mag_db(H[1], 1000.0) - mag_db(a1, 1000.0));
}

static void test_clip_and_fade(void)
{
    static int32_t in[2 * 4800], out[2 * 4800];
    dsp_cfg_t c;
    dsp_t d;
    int i, k, jump = 0;

    dsp_cfg_default(&c, 2);
    c.o[0].src = SRC_M;
    c.o[0].lp = 120.0;
    c.o[0].gain_db = 12.0;
    for (i = 0; i < 4800; i++)
        in[2 * i] = in[2 * i + 1] = (int32_t)(1.9e9 * sin(2.0 * M_PI * 50.0 * i / FS));
    dsp_init(&d, FS, &c);
    dsp_process(&d, in, out, 4800);
    check(d.clips > 0, "grave +12 dB sur un sinus fort : écrêtage compté", (double)d.clips);
    dsp_free(&d);

    /* stéréo -> mono 2 voies sur un sinus de 1 kHz : aucun saut (pas d'un sinus à 1e9 : 1,3e8 au plus) */
    dsp_cfg_default(&c, 2);
    for (i = 0; i < 4800; i++)
        in[2 * i] = in[2 * i + 1] = (int32_t)(1.0e9 * sin(2.0 * M_PI * 1000.0 * i / FS));
    dsp_init(&d, FS, &c);
    dsp_process(&d, in, out, 480);
    c.o[0].src = c.o[1].src = SRC_M;
    c.o[0].lp = c.o[1].hp = 120.0;
    dsp_set(&d, &c);
    dsp_process(&d, in + 960, out + 960, 4800 - 480);
    for (i = 1; i < 4800; i++)
        for (k = 0; k < 2; k++)
            if (llabs((int64_t)out[2 * i + k] - out[2 * (i - 1) + k]) > 2.0e8)
                jump++;
    check(jump == 0 && d.cfg.o[0].src == SRC_M && d.fade == 1.0, "stéréo -> 2 voies : fondu sans saut", jump);
    dsp_free(&d);
}

/* Réponse d'un égaliseur à une impulsion (voie gauche), module en dB à f. */
static double eq_gain_at(const eq_t *e, double f)
{
    static int32_t buf[2 * N];
    static double h[N];
    eqp_t p;
    int i;
    memset(buf, 0, sizeof buf);
    buf[0] = buf[1] = 1 << 28;
    eq_init(&p, FS, e);
    eq_process(&p, buf, N);
    eq_free(&p);
    for (i = 0; i < N; i++)
        h[i] = buf[2 * i] / 268435456.0;
    return mag_db(h, f);
}

static void test_eq(void)
{
    static int32_t in[2 * 1024], out[2 * 1024];
    eq_t e;
    eqp_t p;
    int i, r;
    for (i = 0; i < 2 * 1024; i++)
        in[i] = out[i] = (int32_t)(((uint32_t)rand() << 16) ^ (uint32_t)rand());
    eq_default(&e);
    e.b[1].gain = 6.0;                                 /* réglé, mais plugin désactivé : sans effet */
    eq_init(&p, FS, &e);
    r = eq_process(&p, out, 1024);
    eq_free(&p);
    check(r == 0 && memcmp(in, out, sizeof in) == 0, "égaliseurs hors service : identique au bit près", r);

    eq_default(&e);                                    /* en service, mais à plat : bandes neutres non calculées */
    e.eq_on = e.geq_on = 1;
    eq_init(&p, FS, &e);
    r = eq_process(&p, out, 1024);
    eq_free(&p);
    check(r == 0 && memcmp(in, out, sizeof in) == 0, "égaliseurs en service à plat : identique au bit près", r);

    eq_default(&e);
    e.eq_on = 1;
    e.b[1].gain = 6.0;
    e.b[1].freq = 1000.0;
    check(fabs(eq_gain_at(&e, 1000.0) - 6.0) < 0.05, "paramétrique : bande 2 à +6 dB à 1 kHz (dB)", eq_gain_at(&e, 1000.0));
    check(fabs(eq_gain_at(&e, 100.0)) < 0.3, "paramétrique : 100 Hz presque inchangé (dB)", eq_gain_at(&e, 100.0));

    eq_default(&e);
    e.geq_on = 1;
    e.geq[5] = 6.0;
    check(fabs(eq_gain_at(&e, 1000.0) - 6.0) < 0.05, "10 bandes : bande 1 kHz à +6 dB (dB)", eq_gain_at(&e, 1000.0));
    e.geq_bypass = 1;
    check(fabs(eq_gain_at(&e, 1000.0)) < 0.001, "10 bandes en bypass : 0 dB (dB)", eq_gain_at(&e, 1000.0));
}

/* ------------------------------------------------------------------ Filtre résonant, écho, réverbération (fx.h) */

/* Gain (dB) d'une sinusoïde à f traversant la chaîne d'une zone, mesuré sur la dernière demi-seconde (après fondus). */
static double chain_sine_db(const eq_t *e, double f)
{
    enum { L = 48000 };
    static int32_t buf[2 * L];
    eqp_t p;
    double si = 0, so = 0;
    int i;
    for (i = 0; i < L; i++)
        buf[2 * i] = buf[2 * i + 1] = (int32_t)lrint(0.25 * 2147483648.0 * sin(2 * M_PI * f * i / FS));
    eq_init(&p, FS, e);
    for (i = 0; i < L; i += 128)
        eq_process(&p, buf + 2 * i, 128);
    eq_free(&p);
    for (i = L / 2; i < L; i++) {
        double x = 0.25 * sin(2 * M_PI * f * i / FS), y = buf[2 * i] / 2147483648.0;
        si += x * x;
        so += y * y;
    }
    return 10.0 * log10(so / si);
}

static void test_fx(void)
{
    enum { L = 3 * 48000 };
    static int32_t buf[2 * L];
    eq_t e;
    eqp_t p;
    double sum = 0, early = 0, late = 0, peak = 0, g;
    int i, j, r, ok = 1;

    eq_default(&e);
    e.flt_on = 1;
    e.flt_bypass = 0;
    e.flt_res = 0;                                     /* passe-bas 1 kHz, 12 dB/oct, Butterworth */
    g = chain_sine_db(&e, 100.0);
    check(fabs(g) < 0.1, "filtre passe-bas 1 kHz : 100 Hz inchangé (dB)", g);
    g = chain_sine_db(&e, 1000.0);
    check(fabs(g + 3.01) < 0.1, "filtre passe-bas 1 kHz : -3 dB à 1 kHz (dB)", g);
    g = chain_sine_db(&e, 8000.0);
    check(g < -34.0, "filtre passe-bas 1 kHz : 8 kHz atténué (dB)", g);
    e.flt_type = FLT_HP;
    e.flt_slope = 1;
    g = chain_sine_db(&e, 125.0);
    check(g < -65.0, "filtre passe-haut 24 dB/oct : 3 octaves sous la coupure (dB)", g);
    e.flt_bypass = 1;
    g = chain_sine_db(&e, 125.0);
    check(fabs(g) < 1e-6, "filtre en bypass : inchangé (dB)", g);

    /* écho : envoi 50 %, 100 ms, sans répétition, tonalité ouverte ; impulsion à 0,5 s */
    eq_default(&e);
    e.fx_on = 1;
    e.fx_bypass = 0;
    e.rev_level = 0;
    e.echo_level = 50;
    e.echo_time = 100;
    e.echo_fb = 0;
    e.echo_tone = 20000;
    memset(buf, 0, sizeof buf);
    buf[2 * 24000] = buf[2 * 24000 + 1] = 1 << 28;
    eq_init(&p, FS, &e);
    for (i = 0; i < L; i += 128)
        eq_process(&p, buf + 2 * i, 128);
    for (i = 24000 + LATE + 4800 - 2; i < 24000 + LATE + 4800 + 200; i++)   /* avance du limiteur, qui protège le son traité */
        sum += buf[2 * i] / 268435456.0;
    check(fabs(sum - 0.5) < 0.01, "écho : retour à 100 ms, moitié du son", sum);
    check(buf[2 * (24000 + LATE)] == 1 << 28, "écho : son direct inchangé, 1,6 ms plus tard", buf[2 * (24000 + LATE)]);
    e.fx_bypass = 1;                                   /* bypass : retour au bit près une fois la ligne vide */
    eq_set(&p, &e);
    for (i = 0; i < 2 * L; i++)
        buf[i] = (int32_t)(((uint32_t)rand() << 16) ^ (uint32_t)rand()) >> 4;
    for (i = 0; i < L - 128; i += 128)
        eq_process(&p, buf + 2 * i, 128);
    {
        static int32_t ref[2 * 128];
        memcpy(ref, buf + 2 * (L - 128), sizeof ref);
        r = eq_process(&p, buf + 2 * (L - 128), 128);
        check(r == 0 && !p.fx.eact && memcmp(ref, buf + 2 * (L - 128), sizeof ref) == 0,
              "écho en bypass : traîne éteinte, identique au bit près", r);
    }
    eq_free(&p);

    /* silence : une fois les traînes éteintes, plus rien n'est calculé (effets en service, envoi ouvert) */
    eq_default(&e);
    e.fx_on = e.flt_on = e.eq_on = 1;
    e.fx_bypass = e.flt_bypass = 0;
    e.b[1].gain = 3;
    eq_init(&p, FS, &e);
    for (i = 0; i < 2 * 4800; i++)
        buf[i] = (int32_t)(((uint32_t)rand() << 16) ^ (uint32_t)rand()) >> 4;
    memset(buf + 2 * 4800, 0, sizeof buf - 2 * 4800 * sizeof(int32_t));
    for (i = 0; i < L; i += 128)
        eq_process(&p, buf + 2 * i, 128);
    for (j = 0; j < 3; j++) {                         /* 9 s de silence : traînes sous -150 dB */
        memset(buf, 0, sizeof buf);
        for (i = 0; i < L; i += 128)
            r = eq_process(&p, buf + 2 * i, 128);
    }
    check(r == 0 && !p.fx.eact && !p.fx.ract, "silence après la traîne : plus aucun calcul", r);
    eq_free(&p);

    /* réverbération : 100 %, 2 s ; impulsion à 0,5 s : traîne bornée qui décroît */
    eq_default(&e);
    e.fx_on = 1;
    e.fx_bypass = 0;
    e.echo_level = 0;
    e.rev_level = 100;
    e.rev_time = 2.0;
    memset(buf, 0, sizeof buf);
    buf[2 * 24000] = buf[2 * 24000 + 1] = 1 << 28;
    eq_init(&p, FS, &e);
    for (i = 0; i < L; i += 128)
        eq_process(&p, buf + 2 * i, 128);
    eq_free(&p);
    for (i = 24000 + LATE + 1; i < L; i++) {
        double y = buf[2 * i] / 268435456.0, v = y * y;
        if (!isfinite(y)) ok = 0;
        if (fabs(y) > peak) peak = fabs(y);
        if (i < 24000 + 24000) early += v;
        else if (i >= 24000 + 48000 && i < 24000 + 72000) late += v;
    }
    check(ok && peak < 1.0 && early > 1e-4, "réverbération : traîne présente et bornée", peak);
    /* RT60 2 s : -15 dB par demi-seconde ; entre [0 ; 0,5 s] et [1 ; 1,5 s], environ -30 dB */
    g = 10.0 * log10(late / early);
    check(g < -20.0 && g > -40.0, "réverbération : décroissance proche de la RT60 (dB)", g);
}

/* ------------------------------------------------------------------ Égaliseurs fidèles, filtre double, sirène,
 * délai, limiteur, filet (eq.h, fx.h, siren.h, delay.h, limiter.h) */

#define FULL 2147483648.0

static int32_t rnd24(void) { return (int32_t)(((uint32_t)rand() << 17) ^ ((uint32_t)rand() << 8)) & (int32_t)0xFFFFFF00; }

/* Passe n trames par périodes de 128, comme le moteur ; nombre de périodes où le son a été modifié. */
static int run_eq(eqp_t *p, int32_t *b, int n)
{
    int i, mod = 0;
    for (i = 0; i < n; i += 128)
        mod += eq_process(p, b + 2 * i, n - i < 128 ? n - i : 128);
    return mod;
}

static double coef_db(const dsp_coef_t *c, double f, double fs)
{
    const double w = 2 * M_PI * f / fs, c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    const double nr = c->b0 + c->b1 * c1 + c->b2 * c2, ni = c->b1 * s1 + c->b2 * s2;
    const double dr = 1 + c->a1 * c1 + c->a2 * c2, di = c->a1 * s1 + c->a2 * s2;
    return 10 * log10((nr * nr + ni * ni) / (dr * dr + di * di));
}

static void test_eq_match(void)
{
    static const double RATES[3] = { 44100, 48000, 96000 };
    double worst[3] = { 0 }, old = 0, inv = 0, f;
    int r, t, i, g;
    printf("\nÉgaliseurs fidèles jusqu'à 20 kHz\n");
    for (r = 0; r < 3; r++)
        for (t = 0; t < 3; t++)                       /* plateau grave, cloche, plateau aigu */
            for (i = 0; i < 12; i++)
                for (g = -12; g <= 12; g += 6) {
                    const double f0 = fmin(20.0 * pow(1000.0, i / 11.0), 0.45 * RATES[r]), q = t == EQ_PEAK ? 1.41 : 0.71;
                    const dsp_coef_t c = eq_design_m(t, RATES[r], f0, g, q), d = eq_design_m(t, RATES[r], f0, -g, q);
                    const dsp_coef_t o = eq_design(t, RATES[r], f0, g, q);
                    for (f = 20; f <= 20000; f *= 1.12) {
                        const double ref = 10 * log10(eq_h2(t, pow(10, g / 40.0), q, f / f0)), y = coef_db(&c, f, RATES[r]);
                        worst[r] = fmax(worst[r], fabs(y - ref));
                        inv = fmax(inv, fabs(y + coef_db(&d, f, RATES[r])));
                        if (r == 1)
                            old = fmax(old, fabs(coef_db(&o, f, RATES[r]) - ref));
                    }
                }
    check(worst[0] < 0.5, "44,1 kHz : écart au plus à la courbe analogique (dB)", worst[0]);
    check(worst[1] < 0.5, "48 kHz : écart au plus (dB)", worst[1]);
    check(worst[2] < 0.05, "96 kHz : écart au plus (dB)", worst[2]);
    check(old > 3.0, "  (avant : filtres bilinéaires, 48 kHz)", old);
    check(inv < 1e-6, "+G puis -G : s'annulent (dB)", inv);
}

static void test_flt2(void)
{
    enum { L = 48000 };
    static int32_t b[2 * L];
    eq_t e;
    eqp_t p;
    double g, jump = 0, prev = 0;
    int i, r;
    printf("\nFiltre résonant double et kills\n");
    eq_default(&e);
    e.flt_on = 1;
    e.flt_bypass = 0;
    e.flt_slope = 1;                                  /* passe-bas 1 kHz, 24 dB */
    e.flt_kill = 1;
    g = chain_sine_db(&e, 125.0);
    check(g < -65.0, "kill du passe-bas : 125 Hz retiré (dB)", g);
    g = chain_sine_db(&e, 8000.0);
    check(fabs(g) < 0.1, "  8 kHz passe (dB)", g);
    e.flt_type = FLT_HP;
    g = chain_sine_db(&e, 8000.0);
    check(g < -65.0, "kill du passe-haut : 8 kHz retiré (dB)", g);
    e.flt_type = FLT_BP;
    g = chain_sine_db(&e, 1000.0);
    check(g < -50.0, "kill du passe-bande : 1 kHz retiré (dB)", g);
    g = chain_sine_db(&e, 60.0);
    check(fabs(g) < 0.5, "  60 Hz passe (dB)", g);
    eq_default(&e);                                   /* deux filtres : passe-bas 4 kHz et passe-haut 200 Hz */
    e.flt_on = 1;
    e.flt_bypass = e.flt2_bypass = 0;
    e.flt_slope = e.flt2_slope = 1;
    e.flt_res = e.flt2_res = 0;
    e.flt_freq = 4000;
    e.flt2_freq = 200;
    g = chain_sine_db(&e, 25.0);
    check(g < -65.0, "deux filtres : 25 Hz retiré par le second (dB)", g);
    g = chain_sine_db(&e, 900.0);
    check(fabs(g) < 0.1, "  900 Hz passe (dB)", g);
    e.flt_bypass = 1;
    g = chain_sine_db(&e, 16000.0);
    check(fabs(g) < 0.1, "  premier en bypass : 16 kHz passe (dB)", g);

    /* kill enclenché, relâché, type changé, sur un sinus de 100 Hz : pas de saut (pas du sinus : 0,0033) */
    eq_default(&e);
    e.flt_on = 1;
    e.flt_bypass = 0;
    for (i = 0; i < L; i++)
        b[2 * i] = b[2 * i + 1] = (int32_t)lrint(0.25 * FULL * sin(2 * M_PI * 100.0 * i / FS));
    eq_init(&p, FS, &e);
    for (i = 0; i < L; i += 128) {
        if (i == 128 * 75) e.flt_kill = 1;
        if (i == 128 * 150) e.flt_kill = 0;
        if (i == 128 * 225) e.flt_type = FLT_HP;
        if (i == 128 * 300) e.flt_bypass = 1;
        eq_set(&p, &e);
        r = eq_process(&p, b + 2 * i, 128);
    }
    eq_free(&p);
    for (i = 1; i < L; prev = b[2 * i] / FULL, i++)
        jump = fmax(jump, fabs(b[2 * i] / FULL - prev) * (i > 1));
    check(jump < 0.0066, "kill, type et bypass changés en jouant : aucun saut", jump);
    check(r == 0, "  puis bypass : au bit près", r);
}

static void test_siren(void)
{
    enum { L = 48000 };
    static int32_t b[2 * L], ref[2 * L];
    eq_t e;
    eqp_t p;
    double pk = 0, jump = 0;
    int i, r, cross = 0;
    printf("\nSirène dub\n");
    eq_default(&e);
    e.sir_on = 1;
    e.sir_depth = 0;
    for (i = 0; i < 2 * L; i++)
        b[i] = ref[i] = rnd24();
    eq_init(&p, FS, &e);
    r = run_eq(&p, b, L);
    check(r == 0 && !memcmp(b, ref, sizeof b), "en service, muette : au bit près", r);
    memset(b, 0, sizeof b);
    p.sir.gate = 1;
    r = run_eq(&p, b, L);
    for (i = 1; i < L; i++) {
        cross += i > L / 2 && (b[2 * i] >= 0) != (b[2 * i - 2] >= 0);
        pk = fmax(pk, fabs(b[2 * i] / FULL));
    }
    check(r == 375 && abs(cross - 600) <= 2, "sans source, déclenchée : 600 Hz (passages par zéro en 0,5 s)", cross);
    check(pk > 0.12 && pk < 0.15, "  crête proche de -18 dBFS", pk);
    p.sir.gate = 0;                                   /* relâchement 600 ms, puis plus rien */
    memset(b, 0, sizeof b);
    run_eq(&p, b, L);
    memcpy(b, ref, sizeof b);
    r = run_eq(&p, b, L);
    check(!p.sir.act && r == 0 && !memcmp(b, ref, sizeof b), "relâchée, éteinte : de nouveau au bit près", r);
    eq_free(&p);
    /* sinus lent, départ et relâchement : pas de clic */
    e.sir_wave = SIR_SINE;
    e.sir_pitch = 100;
    eq_init(&p, FS, &e);
    memset(b, 0, sizeof b);
    for (i = 0; i < L; i += 128) {
        p.sir.gate = i > 4800 && i < 24000;
        eq_process(&p, b + 2 * i, 128);
    }
    eq_free(&p);
    for (i = 1; i < L; i++)
        jump = fmax(jump, fabs((double)b[2 * i] - b[2 * i - 2]) / FULL);
    check(jump < 0.0025, "départ et relâchement sans clic (plus grand pas)", jump);
    /* zone sans traitement : la sirène n'y sonne pas */
    e.sir_on = 1;
    eq_all_off(&e);
    eq_init(&p, FS, &e);
    p.sir.gate = 1;
    memset(b, 0, sizeof b);
    r = run_eq(&p, b, L);
    eq_free(&p);
    check(r == 0, "zone sans traitement : muette", r);
}

/* Joue le son 8 bits réglé dans e sur un silence, par la chaîne d'une zone : crête, moyenne, plus grand pas, durée (ms), et
 * hauteur (passages par zéro montants) entre w[0] et w[1], puis entre w[2] et w[3] (ms). */
typedef struct { double pk, mean, jump, ms, hz[2]; int ok; } chpres_t;

static chpres_t chip_play(eq_t e, double fs, const double *w)
{
    chpres_t r = { 0 };
    double y[2][128], prev = 0, first[2] = { -1, -1 }, last[2] = { 0, 0 };
    long n = 0, cnt[2] = { 0, 0 }, end = 0;
    sir_t s;
    int i, k;
    e.sir_on = 1;
    eq_sanitize(&e, fs);
    memset(&s, 0, sizeof s);
    chp_start(&s, &e, fs);
    r.ok = 1;
    while (s.act && n < (long)(4 * fs)) {
        memset(y, 0, sizeof y);
        sir_block(&s, &e, fs, y[0], y[1], 128);
        for (i = 0; i < 128; i++, n++) {
            const double v = y[0][i], t = n * 1000.0 / fs;
            r.ok &= isfinite(v) && v == y[1][i];
            r.pk = fmax(r.pk, fabs(v));
            r.jump = fmax(r.jump, fabs(v - prev));
            r.mean += v;
            if (fabs(v) > 1e-5)
                end = n;
            for (k = 0; w && k < 2; k++)
                if (t >= w[2 * k] && t < w[2 * k + 1] && prev <= 0 && v > 0) {
                    if (first[k] < 0) first[k] = n; else cnt[k]++;
                    last[k] = n;
                }
            prev = v;
        }
    }
    for (k = 0; k < 2; k++)
        r.hz[k] = cnt[k] ? cnt[k] * fs / (last[k] - first[k]) : 0;
    r.mean /= fmax(1, end);
    r.ms = end * 1000.0 / fs;
    r.ok &= !s.act;                                   /* fini de lui-même */
    return r;
}

/* n périodes de 128 trames de silence par la zone p ; crête, plus grand pas (prev : dernière trame d'avant). */
static double chip_run(eqp_t *p, int n, int ask, int held, double *jump, double *prev)
{
    static int32_t b[2 * 128];
    double pk = 0;
    int i;
    for (; n > 0; n--, ask = 0) {
        memset(b, 0, sizeof b);
        chp_sync(&p->sir, &p->tgt, FS, ask, held);
        eq_process(p, b, 128);
        for (i = 0; i < 128; i++) {
            const double v = b[2 * i] / FULL;
            pk = fmax(pk, fabs(v));
            *jump = fmax(*jump, fabs(v - *prev));
            *prev = v;
        }
    }
    return pk;
}

static void test_chip(void)
{
    enum { L = 24000 };
    static const char *const WN[CHP_NWAVE] = { "impulsion 12,5 %", "impulsion 25 %", "carré", "triangle", "bruit", "bruit métallique" };
    static const double RATES[4] = { 44100, 48000, 96000, 192000 };
    static const char *KV[9][2] = { { "CHP_WAVE", "4" }, { "CHP_PITCH", "900" }, { "CHP_SLIDE", "-30" }, { "CHP_SEQ", "3" },
        { "CHP_RATE", "8.5" }, { "CHP_LEN", "1200" }, { "CHP_HOLD", "5" }, { "CHP_LEVEL", "-12" }, { "CHP_SEL", "4" } };
    static const double notes[4] = { 5, 65, 80, 400 }, ends[4] = { 5, 30, 960, 995 };
    static int32_t b[2 * L], ref[2 * L];
    const double lvl = pow(10, -18 / 20.0);
    double jump = 0, prev = 0, pk;
    chpres_t r;
    eq_t e;
    eqp_t p;
    int i, k, q, ok, fin;
    printf("\nSons 8 bits\n");
    eq_default(&e);
    for (i = 0, ok = 1; i < 9; i++)
        ok &= eq_parse_kv(&e, KV[i][0], KV[i][1]);
    check(ok && e.chp_wave == CHP_NOISE && e.chp_pitch == 900 && e.chp_slide == -30 && e.chp_seq == 3 && e.chp_rate == 8.5
          && e.chp_len == 1200 && e.chp_hold == 5 && e.chp_level == -12 && e.chp_sel == 4, "réglages lus", ok);
    e.chp_wave = 9; e.chp_seq = -1; e.chp_sel = 12;
    e.chp_pitch = e.chp_len = 1e9; e.chp_slide = -99; e.chp_rate = 0; e.chp_hold = 200; e.chp_level = 20;
    eq_sanitize(&e, FS);
    check(e.chp_wave == CHP_P50 && e.chp_seq == 0 && e.chp_sel == 0 && e.chp_pitch == 5000 && e.chp_len == 3000 && e.chp_slide == -48
          && e.chp_rate == 1 && e.chp_hold == 100 && e.chp_level == SIR_LEVEL_MAX, "réglages bornés", e.chp_level);

    eq_default(&e);                                   /* son par défaut : 880 Hz puis une quinte au-dessus, 450 ms */
    r = chip_play(e, 96000, notes);
    check(r.ok && fabs(r.hz[0] / 880 - 1) < 0.005, "première note : 880 Hz", r.hz[0]);
    check(fabs(r.hz[1] / 1318.51 - 1) < 0.005, "seconde note : 1 318,5 Hz", r.hz[1]);
    check(fabs(r.ms - 450) < 10, "durée : 450 ms", r.ms);
    for (i = 0; i < CHP_NWAVE; i++) {
        char name[96];
        eq_default(&e);
        e.chp_wave = i; e.chp_seq = 0; e.chp_pitch = 440; e.chp_len = 1000; e.chp_hold = 100;
        r = chip_play(e, 96000, NULL);
        snprintf(name, sizeof name, "%s : crête à -18 dBFS, sans composante continue", WN[i]);
        check(r.ok && fabs(20 * log10(r.pk) + 18) < 0.1 && fabs(r.mean) < 0.05 * lvl, name, 20 * log10(r.pk));
    }
    eq_default(&e);
    e.chp_seq = 0; e.chp_pitch = 1000; e.chp_slide = -12; e.chp_len = 1000; e.chp_hold = 100;
    r = chip_play(e, 96000, ends);
    check(fabs(r.hz[0] / 1000 - 1) < 0.03 && fabs(r.hz[1] / 500 - 1) < 0.03, "glissé d'une octave : 1 000 à 500 Hz", r.hz[1]);
    for (k = 0, ok = fin = 1; k < 4; k++)             /* tous les motifs, toutes les ondes, réglages extrêmes */
        for (i = 0; i < CHP_NWAVE; i++)
            for (q = 0; q < CHP_NSEQ; q++) {
                eq_default(&e);
                e.chp_wave = i; e.chp_seq = q; e.chp_rate = 40; e.chp_len = 60; e.chp_hold = 50 * (q % 3); e.chp_level = -3;
                e.chp_pitch = q & 1 ? 5000 : 30;
                e.chp_slide = q & 2 ? 48 : -48;
                r = chip_play(e, RATES[k], NULL);
                fin &= r.ok;
                ok &= r.pk < pow(10, -3 / 20.0) * 1.001 && r.pk > 0.3;
            }
    check(fin, "réglages extrêmes, 44,1 à 192 kHz : valeurs finies, son terminé", fin);
    check(ok, "  jamais au-dessus du niveau réglé", ok);

    /* dans la chaîne d'une zone : au bit près avant et après */
    eq_default(&e);
    e.sir_on = 1;
    e.chp_len = 100;
    for (i = 0; i < 2 * L; i++)
        b[i] = ref[i] = rnd24();
    eq_init(&p, FS, &e);
    i = run_eq(&p, b, L);
    check(i == 0 && !memcmp(b, ref, sizeof b), "en service, sans demande : au bit près", i);
    chp_sync(&p.sir, &p.tgt, FS, CHP_ONCE, 0);
    i = run_eq(&p, b, L);
    check(i > 0 && memcmp(b, ref, sizeof b), "son demandé : ajouté au son reçu (périodes)", i);
    memcpy(b, ref, sizeof b);
    i = run_eq(&p, b, L);
    check(i == 0 && !p.sir.act && !memcmp(b, ref, sizeof b), "son fini : de nouveau au bit près", i);
    memset(b, 0, sizeof b);
    i = run_eq(&p, b, L);
    for (k = 0; k < 2 * L && !b[k]; k++) { }
    check(i == 0 && k == 2 * L, "silence, rien qui sonne : silence exact", k);

    /* maintenu : rejoué sans silence ni clic, réglages et onde suivis, arrêté en 20 ms */
    e.chp_wave = CHP_TRI; e.chp_seq = 0; e.chp_pitch = 110; e.chp_len = 70; e.chp_hold = 100;
    eq_set(&p, &e);
    pk = chip_run(&p, 750, CHP_HELD, 1, &jump, &prev);
    check(p.sir.chp.loop && fabs(pk / lvl - 1) < 0.02, "maintenu 2 s (son de 70 ms) : au niveau", pk);
    check(jump < 0.12 * lvl, "  sans clic d'un tour à l'autre (plus grand pas)", jump);
    e.chp_wave = CHP_P25; e.chp_pitch = 220;
    eq_set(&p, &e);
    chip_run(&p, 19, 0, 1, &jump, &prev);
    check(p.sir.chp.wave == CHP_P25 && p.sir.chp.pitch == 220, "  hauteur et onde changées : suivies en 50 ms", p.sir.chp.pitch);
    chip_run(&p, 8, CHP_STOP, 0, &jump, &prev);
    check(!p.sir.act, "  arrêté : fini en 20 ms", p.sir.act);
    chip_run(&p, 10, CHP_HELD, 1, &jump, &prev);
    e.eq_on = 1;                                      /* calcul remis à zéro pendant un son maintenu : il reprend */
    e.b[1].gain = 6;
    eq_set(&p, &e);
    chip_run(&p, 60, 0, 1, &jump, &prev);
    p.st[0][1].z1 = NAN;
    chip_run(&p, 1, 0, 1, &jump, &prev);
    pk = chip_run(&p, 40, 0, 1, &jump, &prev);
    check(p.blown == 1 && p.sir.chp.loop && pk > 0.9 * lvl, "  remise à zéro du calcul : il reprend", pk);
    chip_run(&p, 4, CHP_ONCE, 0, &jump, &prev);
    check(p.sir.chp.act && !p.sir.chp.loop, "  autre son joué une fois : le maintenu ne reprend pas", p.sir.chp.loop);
    p.sir.gate = 1;
    chip_run(&p, 1, CHP_ONCE, 0, &jump, &prev);
    check(p.sir.osc && p.sir.chp.act, "sirène et son 8 bits ensemble", p.sir.act);
    eq_free(&p);

    /* zone sans traitement : muette ; traitements allumés ensuite : un son maintenu y est pris en route, puis coupé */
    eq_default(&e);
    e.sir_on = 1;
    eq_all_off(&e);
    eq_init(&p, FS, &e);
    pk = chip_run(&p, 20, CHP_HELD, 1, &jump, &prev);
    check(pk == 0, "zone sans traitement : muette", pk);
    e.sir_on = 1;
    eq_set(&p, &e);
    pk = chip_run(&p, 20, 0, 1, &jump, &prev);
    check(pk > 0.9 * lvl, "  traitements allumés : le son maintenu y sonne", pk);
    eq_all_off(&e);
    eq_set(&p, &e);
    chip_run(&p, 8, 0, 1, &jump, &prev);
    pk = chip_run(&p, 20, 0, 1, &jump, &prev);
    check(pk == 0 && !p.sir.act, "  éteints de nouveau : muette", pk);
    eq_free(&p);
}

/* Synthé (synth.h) : son calculé par le moteur, ajouté à la voie de la sirène ; ici, un sinus à sa place. */
static void test_synth(void)
{
    enum { L = 24000 };
    static int32_t b[2 * L], ref[2 * L];
    static double y[L];
    eq_t e;
    eqp_t p;
    double pk[3] = { 0 };
    int i, k, r;
    printf("\nInstruments des plugins\n");
    {   /* somme des instruments : au bit près, un seul inchangé, aucun : rien */
        static double a[64], b2[64], b3[64], b4[64];
        double *b[INS_N] = { a, b2, b3, b4 };
        int on[INS_N] = { 0 }, ok = 1;
        for (i = 0; i < 64; i++) { a[i] = i / 128.0; b2[i] = -i / 512.0; }
        check(ins_sum(b, on, 64) == NULL, "instruments muets : rien à ajouter", 0);
        on[INS_BASS33] = 1;
        check(ins_sum(b, on, 64) == b2 && b2[4] == -4 / 512.0 && a[4] == 4 / 128.0, "un seul instrument : sa période telle quelle", 0);
        on[INS_SYNTH] = 1;
        ok = ins_sum(b, on, 64) == a;
        for (i = 0; i < 64; i++) ok &= a[i] == i / 128.0 - i / 512.0;
        check(ok, "deux instruments : additionnés", 0);
        for (i = 0; i < 64; i++) { a[i] = i / 128.0; b3[i] = i / 1024.0; }
        on[INS_BEAT88] = 1;
        ok = ins_sum(b, on, 64) == a;
        for (i = 0; i < 64; i++) ok &= a[i] == i / 128.0 - i / 512.0 + i / 1024.0;
        check(ok, "trois instruments : additionnés", 0);
        for (i = 0; i < 64; i++) { a[i] = i / 128.0; b4[i] = -i / 2048.0; }
        on[INS_SAMPLER] = 1;
        ok = ins_sum(b, on, 64) == a;
        for (i = 0; i < 64; i++) ok &= a[i] == i / 128.0 - i / 512.0 + i / 1024.0 - i / 2048.0;
        check(ok, "quatre instruments : additionnés", 0);
    }
    {   /* basse acid : relevé, silence sans plugin */
        static tb3_t t;
        static double o[256];
        char js[96];
        tb3_init(&t, 48000);
        for (i = 0; i < 256; i++) o[i] = 7;
        check(!tb3_render(&t, o, 256) && o[0] == 7 && o[255] == 7, "basse acid sans plugin : muette, tampon intact", 0);
        snprintf(js, sizeof js, TB3_JSON, TB3_JSON_ARGS(&t));
        check(!strncmp(js, "[0,-1.000,", 10), "basse acid : relevé au repos", 0);
    }
    {   /* boîte à rythmes : relevé, silence sans plugin */
        static tr8_t t;
        static double o[256];
        char js[96];
        tr8_init(&t, 48000);
        for (i = 0; i < 256; i++) o[i] = 7;
        check(!tr8_render(&t, o, 256) && o[0] == 7 && o[255] == 7, "boîte à rythmes sans plugin : muette, tampon intact", 0);
        snprintf(js, sizeof js, TR8_JSON, TR8_JSON_ARGS(&t));
        check(!strcmp(js, "[0,-1.000,0,0,0]"), "boîte à rythmes : relevé au repos", 0);
    }
    {   /* sampler : relevé, silence sans plugin */
        static smp_t t;
        static double o[256];
        char js[96];
        smp_init(&t, 48000);
        for (i = 0; i < 256; i++) o[i] = 7;
        check(!smp_render(&t, o, 256) && o[0] == 7 && o[255] == 7, "sampler sans plugin : muet, tampon intact", 0);
        snprintf(js, sizeof js, SMP_JSON, SMP_JSON_ARGS(&t));
        check(!strcmp(js, "[0,-1.000,0,0,0,0]"), "sampler : relevé au repos", 0);
    }
    for (i = 0; i < L; i++)
        y[i] = 0.25 * sin(2 * M_PI * 440 * i / FS);
    for (k = 0; k < 3; k++) {                        /* effets en série, délai seul, mixage */
        eq_default(&e);
        e.dly_on = k == 1;
        e.dly_bypass = 0;
        e.dly_mix = 50;
        e.mix_on = k == 2;
        e.mix_bypass = 0;
        eq_init(&p, FS, &e);
        for (i = 0; i < 2 * L; i++)
            b[i] = 0;
        p.sir.ext = y;
        r = run_eq(&p, b, L);
        for (i = L / 2; i < 2 * L; i++)
            pk[k] = fmax(pk[k], fabs(b[i] / FULL));
        check(r == (L + 127) / 128 && !p.sir.act && p.sir.ext == y + L, "sans source : période suivie jusqu'au bout", r);
        p.sir.ext = NULL;
        if (k == 1) {
            memset(b, 0, sizeof b);
            run_eq(&p, b, L);
            for (i = 0, r = 0; i < 2 * L; i++)
                r += b[i] != 0;
            check(r > L / 2, "  le délai le répète après son arrêt", r);
        } else if (k == 0) {
            memset(b, 0, sizeof b);
            run_eq(&p, b, L);
            for (i = 0; i < 2 * L; i++)
                b[i] = ref[i] = rnd24();
            r = run_eq(&p, b, L);
            check(r == 0 && !memcmp(b, ref, sizeof b), "  muet de nouveau : au bit près", r);
        }
        eq_free(&p);
    }
    check(fabs(pk[0] - 0.25) < 0.003, "niveau exact, effets en série", pk[0]);
    check(fabs(pk[2] - 0.25) < 0.003, "niveau exact, par le mixage", pk[2]);
}

static void test_delay(void)
{
    enum { L = 2 * 48000 };
    static int32_t b[2 * L], ref[2 * 4800];
    eq_t e;
    eqp_t p;
    double pk = 0, late = 0, first = 0, y;
    int i, j, r = 0, at = 0;
    printf("\nDélai analogique\n");
    eq_default(&e);
    e.dly_on = 1;
    e.dly_bypass = 0;
    e.dly_time = 200;
    e.dly_fb = 50;
    e.dly_mix = 50;
    e.dly_mod = 0;
    e.dly_drive = 0;
    e.dly_tone = 20000;
    eq_init(&p, FS, &e);
    memset(b, 0, sizeof b);
    r = run_eq(&p, b, L);
    check(r == 0, "en service, sans son : aucun calcul", r);
    b[2 * 1000] = b[2 * 1000 + 1] = 1 << 28;
    run_eq(&p, b, L);
    check(fabs(b[2 * (1000 + LATE)] / 268435456.0 - M_SQRT1_2) < 1e-6 && !b[2 * 1000],   /* avance du limiteur */
          "premier son après un silence : mélange et limiteur en place, sans fondu", b[2 * (1000 + LATE)] / 268435456.0);
    for (i = 1000 + LATE + 1; i < L; i++) {
        y = fabs(b[2 * i] / 268435456.0);
        if (i < 1000 + 14000 && y > first) {
            first = y;
            at = i - 1000 - LATE;
        }
        if (i > 1000 + 14000 && i < 1000 + 24000)
            late = fmax(late, y);
    }
    check(at >= 9600 && at <= 9604, "première répétition à 200 ms (trames)", at);
    check(late / first > 0.3 && late / first < 0.55, "deuxième : la moitié environ", late / first);
    for (j = 0; j < 3; j++) {
        memset(b, 0, sizeof b);
        r = run_eq(&p, b, L);
    }
    check(r == 0 && !p.dly.act, "répétitions éteintes : plus aucun calcul, hors bypass", r);
    e.dly_bypass = 1;
    eq_set(&p, &e);
    memset(b, 0, 2 * 128 * sizeof b[0]);              /* mis en bypass pendant le silence : au bit près dès le premier son */
    run_eq(&p, b, 128);
    for (i = 0; i < 2 * 4800; i++)
        b[i] = ref[i] = rnd24();
    r = run_eq(&p, b, 4800);
    check(r == 0 && !memcmp(b, ref, sizeof ref), "bypass : au bit près", r);
    /* auto-oscillation : 110 %, tenue par la saturation ; rien ne naît du silence */
    e.dly_bypass = 0;
    e.dly_fb = 110;
    e.dly_drive = 50;
    e.dly_mode = DLY_BBD;
    e.dly_time = 20;
    eq_set(&p, &e);
    for (j = 0; j < 4; j++) {
        memset(b, 0, sizeof b);
        r = run_eq(&p, b, L);
    }
    check(r == 0, "110 % sans son : rien ne naît du silence", r);
    for (i = 0; i < 2 * 4800; i++)
        b[i] = rnd24() / 4;
    for (j = 0; j < 4; j++) {
        run_eq(&p, b, L);
        if (j == 3)
            for (i = 0; i < 2 * L; i++)
                pk = fmax(pk, fabs(b[i] / FULL));
        memset(b, 0, sizeof b);
    }
    check(pk > 0.05 && pk < 1.0, "110 % : auto-oscillation bornée (crête)", pk);
    e.dly_on = 0;                                     /* plugin désactivé : coupé en 20 ms */
    eq_set(&p, &e);
    memset(b, 0, sizeof b);
    run_eq(&p, b, 4800);
    r = run_eq(&p, b + 2 * 4800, 4800);
    check(r == 0 && !p.dly.act, "plugin désactivé : retour coupé aussitôt", r);
    eq_free(&p);
    /* écho de 1,5 s suivi d'une réverbération courte : chaque répétition est réverbérée, même la source muette */
    eq_default(&e);
    e.fx_on = 1;
    e.fx_bypass = 0;
    e.echo_level = 100;
    e.echo_time = 1500;
    e.echo_fb = 0;
    e.rev_level = 100;
    e.rev_size = 0;
    e.rev_time = 0.2;
    e.rev_pre = 0;
    eq_init(&p, FS, &e);
    memset(b, 0, sizeof b);
    b[2 * 1000] = b[2 * 1000 + 1] = 1 << 28;
    run_eq(&p, b, L);
    eq_free(&p);
    for (i = 1000 + 72000 + 500, pk = 0; i < 1000 + 72000 + 4000; i++)
        pk += pow(b[2 * i] / 268435456.0, 2);
    check(pk > 1e-3, "écho puis silence : sa répétition est encore réverbérée (énergie)", pk);
}

static void test_limiter(void)
{
    enum { L = 48000 };
    static int32_t b[2 * L], ref[2 * L];
    eq_t e;
    eqp_t p;
    double pk = 0, dev = 0, lo = 9, hi = 0;
    int i, r, same;
    printf("\nLimiteur\n");
    eq_default(&e);
    e.lim_on = 1;
    for (i = 0; i < 2 * L; i++)                       /* sous le plafond : retardé, sinon identique */
        b[i] = ref[i] = rnd24() / 4 & (int32_t)0xFFFFFF00;
    eq_init(&p, FS, &e);
    run_eq(&p, b, L);
    for (i = LATE, same = 1; i < L; i++)
        same &= b[2 * i] == ref[2 * (i - LATE)] && b[2 * i + 1] == ref[2 * (i - LATE) + 1];
    check(same && p.lim_gr == 0.0, "rien à retenir : son retardé de 78 trames, sinon identique", same);
    e.eq_on = 1;                                      /* +12 dB sur un bruit fort */
    e.gain = 12;
    eq_set(&p, &e);
    for (i = 0; i < 2 * L; i++)
        b[i] = rnd24();
    run_eq(&p, b, L);
    for (i = 0; i < 2 * L; i++)
        pk = fmax(pk, fabs(b[i] / FULL));
    check(pk <= LIM_CEIL + 1e-9 && pk > 0.6, "bruit à pleine échelle, +12 dB : plafond de -1 dBFS tenu", pk);
    check(p.lim_gr > 0.7, "  réduction relevée (dB)", -20 * log10(1 - p.lim_gr));
    for (i = 0; i < L; i++)                           /* sinus tenu à +12 dB : gain fixe, donc pas de distorsion */
        b[2 * i] = b[2 * i + 1] = (int32_t)lrint(0.5 * FULL * sin(2 * M_PI * 1000.0 * i / FS));
    run_eq(&p, b, L);
    for (i = L / 2; i < L; i += 48) {
        double m = 0;
        int k;
        for (k = 0; k < 48; k++)
            m = fmax(m, fabs(b[2 * (i + k)] / FULL));
        lo = fmin(lo, m);
        hi = fmax(hi, m);
    }
    dev = 20 * log10(hi / lo);
    check(dev < 0.02 && hi > 0.88, "sinus tenu trop fort : gain constant (variation, dB)", dev);
    for (i = 0; i < 4; i++) {                         /* 13 dB à relâcher : environ 2 s */
        memset(b, 0, sizeof b);
        r = run_eq(&p, b, L);
    }
    check(r == 0, "silence, gain relâché : plus aucun calcul", r);
    /* bouton éteint, son traité trop fort (+6 dB) : protégé, sans déformation de l'onde ni échantillon saturé une fois
     * le limiteur entré (résidu hors fondamentale) */
    e.lim_on = 0;
    e.gain = 6;
    eq_set(&p, &e);
    for (r = 0; r < 2; r++) {
        for (i = 0; i < L; i++)
            b[2 * i] = b[2 * i + 1] = (int32_t)lrint(0.8 * FULL * sin(2 * M_PI * 1000.0 * i / FS));
        if (r)
            p.sat[0] = p.sat[1] = 0;
        run_eq(&p, b, L);
    }
    {
        double A = 0, B = 0, d = 0, n = L / 2;
        for (i = L / 2, pk = 0; i < L; i++) {
            A += 2 / n * b[2 * i] / FULL * sin(2 * M_PI * 1000.0 * i / FS);
            B += 2 / n * b[2 * i] / FULL * cos(2 * M_PI * 1000.0 * i / FS);
            pk = fmax(pk, fabs(b[2 * i] / FULL));
        }
        for (i = L / 2; i < L; i++) {
            const double x = b[2 * i] / FULL - A * sin(2 * M_PI * 1000.0 * i / FS) - B * cos(2 * M_PI * 1000.0 * i / FS);
            d += x * x / n;
        }
        dev = 10 * log10(d / ((A * A + B * B) / 2));
    }
    check(dev < -80 && pk <= LIM_SAFE + 1e-9 && pk > 0.98, "bouton éteint, son traité à +4 dB : distorsion (dB)", dev);
    check(p.sat[0] + p.sat[1] == 0 && p.lim_gr > 0.3, "  aucun échantillon saturé, réduction relevée", p.lim_gr);
    e.eq_on = 0;
    eq_set(&p, &e);
    memcpy(b, ref, sizeof b);
    run_eq(&p, b, L);
    memcpy(b, ref, sizeof b);
    r = run_eq(&p, b, L);
    check(r == 0 && !memcmp(b, ref, sizeof b), "éteint : au bit près", r);
    memset(b, 0, sizeof b);
    eq_free(&p);
}

/* ------------------------------------------------ limiteur : crêtes entre les échantillons (True Peak), repris d'AudioPiTx */
enum { TN = 30000 };
static double tpx[2][TN], tpy[2][TN];

/* Son tpx poussé de gain dB, par appels de blk trames ; bouton allumé (on) ou protection du son traité. */
static double tp_run(double fs, double gain, int on, int blk)
{
    static int32_t b[2 * TN];
    static eqp_t p;
    eq_t e;
    int i, ch;
    eq_default(&e);
    e.eq_on = 1;
    e.gain = gain;
    e.lim_on = on;
    eq_init(&p, fs, &e);
    for (i = 0; i < TN; i++)
        for (ch = 0; ch < 2; ch++)
            b[2 * i + ch] = (int32_t)lrint(fmax(-1.0, fmin(0.9999999, tpx[ch][i])) * 8388608.0) * 256;
    for (i = 0; i < TN; i += blk)
        eq_process(&p, b + 2 * i, TN - i < blk ? TN - i : blk);
    for (i = 0; i < TN; i++)
        for (ch = 0; ch < 2; ch++)
            tpy[ch][i] = b[2 * i + ch] / FULL;
    eq_free(&p);
    return p.lim_gr;
}

/* Crête vraie d'une voie, mesurée à part du moteur : 16 points entre deux échantillons, sinus cardinal de 64 trames sous
 * une fenêtre de Hann. */
static double true_peak(const double *x, int n)
{
    static double h[16][64];
    double top = 1e-12;
    int i, k, q;
    for (q = 0; h[0][31] == 0.0 && q < 16; q++)
        for (k = 0; k < 64; k++) {
            const double t = k - 31 - (15 - q) / 16.0;   /* h[0][31] : rempli par la première passe, sans arrêter la boucle */
            h[15 - q][k] = (t == 0 ? 1 : sin(M_PI * t) / (M_PI * t)) * (0.5 + 0.5 * cos(M_PI * t / 32.5));
        }
    for (i = 32; i < n - 33; i++)
        for (q = 0; q < 16; q++) {
            double v = 0;
            for (k = 0; k < 64; k++)
                v += h[q][k] * x[i - 31 + k];
            top = fmax(top, fabs(v));
        }
    return 20 * log10(top);
}

/* Pics espacés de per trames et, juste au milieu, une bouffée dont les crêtes vraies dépassent les échantillons de 3 dB */
static double between(long n, long per)
{
    const long a = n % per;
    return a == 0 ? 3.0 : labs(a - per / 2) < 8 ? 1.5 * sin(M_PI / 2 * (double)(n % 4) + M_PI / 4) : 0.0;
}

static void test_true_peak(void)
{
    static const double RATES[] = { 44100, 48000, 96000, 192000 };
    static const char *const NAME[] = { "sinus à fs/4 entre les échantillons", "19 et 20 kHz", "carré de 997 Hz sous 20 kHz",
                                        "60 sons purs au hasard" };
    enum { AT = 20000, LEN = 5000 };
    static double ref[TN];
    char what[160];
    int r, s, i, f, on, k, ok;
    printf("\nLimiteur : crêtes entre les échantillons\n");
    srand(7);
    for (r = 0; r < 4; r++)
        for (s = 0; s < 4; s++) {
            const double fs = RATES[r];
            double fr[60], ph[60], am[60], top = 0;
            int n = 0;
            if (s == 0) { fr[0] = fmin(fs / 4, 20000); ph[0] = M_PI / 4; am[n++] = 1; }
            if (s == 1) { fr[0] = 19000; fr[1] = 20000; ph[0] = ph[1] = 0; am[0] = am[1] = 1; n = 2; }
            if (s == 2)
                for (k = 1; 997 * k < 20000; k += 2) { fr[n] = 997 * k; ph[n] = 0; am[n++] = 1.0 / k; }
            if (s == 3)
                for (; n < 60; n++) {
                    fr[n] = 40 * pow(500, rand() / (RAND_MAX + 1.0));
                    ph[n] = rand() / (RAND_MAX + 1.0) * 2 * M_PI;
                    am[n] = 1;
                }
            for (i = 0; i < TN; i++) {
                double v = 0;
                for (f = 0; f < n; f++)
                    v += am[f] * sin(2 * M_PI * fmod(fr[f] * i / fs, 1.0) + ph[f]);
                tpx[0][i] = v;
                top = fmax(top, fabs(v));
            }
            for (i = 0; i < TN; i++)
                tpx[1][i] = -0.5 * (tpx[0][i] *= 0.7 / top);
            for (on = 1; on >= 0; on--) {             /* +6 dB ; plafond à -1 ou à -0,1 dB, 0,15 dB au plus au-dessus */
                const double goal = on ? -1.0 : -0.1;
                double tp;
                tp_run(fs, 6, on, 128);
                tp = true_peak(tpy[0] + AT, LEN);
                snprintf(what, sizeof what, "%.0f Hz, %s, %s : crête vraie (dB)", fs, NAME[s], on ? "allumé" : "protection");
                /* au hasard : le gain peut encore remonter, la crête est plus basse */
                check(tp < goal + 0.15 && (s == 3 || tp > goal - 0.2), what, tp);
            }
        }
    /* le découpage en blocs ne change rien */
    for (i = 0; i < TN; i++) {
        tpx[0][i] = i < 12000 && (i / 1500) % 2 == 0 ? rnd24() / FULL : 0;
        tpx[1][i] = 0.3 * tpx[0][i];
    }
    tp_run(FS, 6, 1, 239);
    memcpy(ref, tpy[0], sizeof ref);
    for (k = 0, ok = 1; k < 4; k++) {
        static const int BLK[] = { 1, 7, 256, 1000 };
        tp_run(FS, 6, 1, BLK[k]);
        for (i = 0; i < TN; i++)
            ok &= fabs(ref[i] - tpy[0][i]) < 3e-7;
    }
    check(ok, "même son par appels de 1, 7, 239, 256 ou 1000 trames", ok);
    /* Crêtes cherchées seulement là où elles comptent : à chaque trame, la plus haute de la fenêtre du minimum (dès qu'elle
     * dépasse le plafond) est exactement celle du calcul complet. Le son sorti ne suffit pas à le voir : après une crête,
     * le gain qui remonte cache les plus petites. */
    for (r = 0; r < 4; r++) {
        enum { PN = 400000 };
        static lim_t part, full;
        static float pk[2][PN + LIM_BLK + 4];
        static double x[2][LIM_BLK];
        double low[2] = { 0, 0 }, gain = 1.0;
        long n, bad = 0, over = 0;
        memset(&part, 0, sizeof part);
        memset(&full, 0, sizeof full);
        lim_init(&part, RATES[r], 1);
        lim_init(&full, RATES[r], 1);
        full.quiet = 0.0;                             /* aucune économie : filtre calculé pour chaque trame */
        full.w2 = 1e9;
        for (n = 0; n < PN; ) {
            const int len = rand() % 3 ? LIM_BLK : 1 + rand() % LIM_BLK, kind = (int)(n / 5000) % 6;
            if (kind == 5)                            /* pics espacés juste au-delà de la fenêtre */
                gain = 1.0;
            else if (rand() % 8 == 0)
                gain = pow(10.0, rand() / (RAND_MAX + 1.0) * 0.8 - 0.1);
            for (i = 0; i < len; i++)
                for (k = 0; k < 2; k++) {
                    const double w = rnd24() / FULL, u = 2 * M_PI * (double)(n + i) / RATES[r];
                    x[k][i] = gain * (kind == 0 ? w : kind == 1 ? 0.6 * sin(80 * u) + 0.4 * sin(440.3 * u) :
                                      kind == 2 ? 0.5 * sin(9000 * u + k) + 0.5 * sin(15300.7 * u) :
                                      kind == 5 ? between(n + i, part.win + 6) :
                                      kind == 3 ? (fabs(w) > 0.997 ? w : 0.02 * w) : (low[k] = 0.98 * low[k] + 0.1 * w) + 0.05 * w);
                }
            lim_peaks(&part, LIM_CEIL, x[0], x[1], len, pk[0] + n);
            lim_peaks(&full, LIM_CEIL, x[0], x[1], len, pk[1] + n);
            n += len;
        }
        for (n = part.win; n < PN; n++) {
            float a = (float)LIM_CEIL, c = a;
            for (i = 0; i < (int)part.win; i++) {
                a = fmaxf(a, pk[0][n - i]);
                c = fmaxf(c, pk[1][n - i]);
            }
            bad += a != c;
            over += c > (float)LIM_CEIL;
        }
        snprintf(what, sizeof what, "%.0f Hz : recherche des crêtes allégée, mêmes crêtes retenues (trames fausses)", RATES[r]);
        check(bad == 0 && over > PN / 4, what, (double)bad);
    }
    {   /* 60 Hz et 7 kHz (4:1), 9 dB trop fort : le gain ne suit pas l'onde des graves */
        static const double F[] = { 6880, 6940, 7060, 7120, 7000 };
        double lv[5], im = 0;
        for (i = 0; i < TN; i++)
            tpx[0][i] = tpx[1][i] = 0.56 * sin(2 * M_PI * fmod(60.0 * i / FS, 1.0)) + 0.14 * sin(2 * M_PI * fmod(7000.0 * i / FS, 1.0));
        tp_run(FS, 12, 1, 128);
        for (k = 0; k < 5; k++) {
            double a = 0, c = 0;
            for (i = TN - 24000; i < TN; i++) {      /* une demi-seconde : nombre entier de périodes */
                a += tpy[0][i] * cos(2 * M_PI * fmod(F[k] * i / FS, 1.0));
                c += tpy[0][i] * sin(2 * M_PI * fmod(F[k] * i / FS, 1.0));
            }
            lv[k] = hypot(a, c);
        }
        for (k = 0; k < 4; k++)
            im = fmax(im, lv[k] / lv[4]);
        check(20 * log10(im) < -90, "60 Hz et 7 kHz, 9 dB trop fort : intermodulation (dB)", 20 * log10(im));
    }
    for (r = 0; r < 4; r++) {                         /* après une crête, le son qui continue redevient exact */
        static int32_t in[2 * 256], past[1024];
        static eqp_t p;
        const double fs = RATES[r];
        eq_t e;
        long n, bad = 0, seen = 0;
        int j;
        eq_default(&e);
        e.lim_on = 1;
        eq_init(&p, fs, &e);
        for (n = 0; n < (long)(3 * fs); n += 256) {
            for (j = 0; j < 256; j++) {               /* pleine échelle pendant 0,3 s, puis petit son */
                const double v = (n < (long)(0.3 * fs) ? 0.9999 : 0.05) * sin((double)(n + j) * (double)(n + j) * 1e-6);
                in[2 * j] = in[2 * j + 1] = past[(n + j) & 1023] = (int32_t)lrint(v * 8388607.0) * 256;
            }
            eq_process(&p, in, 256);
            for (j = 0; j < 256 && n > (long)(2.9 * fs); j++, seen++)
                bad += in[2 * j] != past[(n + j - (long)p.lim.delay) & 1023] || in[2 * j + 1] != in[2 * j];
        }
        snprintf(what, sizeof what, "%.0f Hz, 2,5 s après une crête : son exact, retard de %.2f ms (trames différentes)", fs,
                 p.lim.delay / fs * 1000);
        check(bad == 0 && seen > 1000 && p.lim_gr > 0.05 && p.lim.r == 1.0 && !p.lim.busy, what, (double)bad);
        eq_free(&p);
    }
}

/* Pi 2 : limiteur sans crête vraie */
static void test_lim_pi2(void)
{
    static const double RATES[] = { 44100, 48000, 96000, 192000 };
    static const int DELAY[] = { 62, 62, 126, 254 };
    static const struct { const char *model; int pi2; } M[] = {
        { "Raspberry Pi 2 Model B Rev 1.1", 1 }, { "Raspberry Pi 2 Model B Rev 1.2", 1 }, { "Raspberry Pi 3 Model B Rev 1.2", 0 },
        { "Raspberry Pi Zero 2 W Rev 1.0", 0 }, { "Raspberry Pi 4 Model B Rev 1.5", 0 }, { "", 0 } };
    char what[120];
    int i, k, r, ok = 1;
    printf("\nLimiteur du Pi 2\n");
    for (k = 0; k < (int)(sizeof M / sizeof M[0]); k++) {
        FILE *f = fopen("test_dsp_model.txt", "wb");
        if (!f) {
            ok = 0;
            break;
        }
        fwrite(M[k].model, 1, strlen(M[k].model) + 1, f);
        fclose(f);
        ok &= lim_pi2("test_dsp_model.txt") == M[k].pi2;
    }
    remove("test_dsp_model.txt");
    check(ok && !lim_pi2("test_dsp_absent.txt"), "Pi 2 reconnu, pas les autres modèles", ok);
    lim_simple = 1;
    for (r = 0; r < 4; r++) {
        static double x[2][TN], y[2][TN];
        static lim_t l;
        double pk = 0;
        long bad = 0;
        for (k = 0; k < 2; k++) {                     /* bruit 12 dB trop fort, puis son faible */
            memset(&l, 0, sizeof l);
            lim_init(&l, RATES[r], 1);
            for (i = 0; i < TN; i++) {
                x[0][i] = y[0][i] = k ? 0.8 * sin((double)i * i * 1e-6) : 4.0 * rnd24() / FULL;
                x[1][i] = y[1][i] = -0.5 * x[0][i];
            }
            for (i = 0; i < TN; i += LIM_BLK)
                lim_block(&l, 1, LIM_CEIL, RATES[r], y[0] + i, y[1] + i, TN - i < LIM_BLK ? TN - i : LIM_BLK);
            for (i = 0; i < TN && !k; i++)
                pk = fmax(pk, fmax(fabs(y[0][i]), fabs(y[1][i])));
            for (i = DELAY[r]; i < TN && k; i++)
                bad += y[0][i] != x[0][i - DELAY[r]] || y[1][i] != x[1][i - DELAY[r]];
        }
        snprintf(what, sizeof what, "%.0f Hz : échantillons sous -1 dBFS, son faible intact (crête, dB)", RATES[r]);
        check(pk <= LIM_CEIL + 1e-7 && pk > 0.99 * LIM_CEIL && !bad && l.delay == (uint32_t)DELAY[r], what, 20 * log10(pk));
    }
    lim_simple = 0;
}

/* Plusieurs zones traitées à 88,2 kHz ou plus : échantillons seuls, sans que le passage s'entende */
static void test_lim_share(void)
{
    static double x[2][TN], y[2][TN];
    static int32_t b[2][2 * 256];
    static eqp_t p[2];
    static lim_t l;
    char what[120];
    int k, i, n, z, ok = 1;
    printf("\nLimiteurs de plusieurs zones\n");
    for (k = 0; k < 4; k++) {                         /* 96 kHz, deux zones ; 48 kHz ; seconde muette ; seconde non traitée */
        const double fs = k == 1 ? 48000 : 96000;
        eq_t e;
        eq_default(&e);
        for (z = 0; z < 2; z++) {
            e.eq_on = !(k == 3 && z);
            e.gain = 6;
            eq_init(&p[z], fs, &e);
        }
        for (n = 0; n < 40; n++) {
            eq_lim_share(p, 2);
            for (z = 0; z < 2; z++) {
                for (i = 0; i < 2 * 256; i++)
                    b[z][i] = k == 2 && z ? 0 : rnd24();
                eq_process(&p[z], b[z], 256);
            }
        }
        ok &= p[0].lim.light == (k == 0) && p[1].lim.light == (k == 0);
        for (n = 0; k == 0 && n < 1000; n++) {        /* la seconde zone se tait : la première retrouve la recherche complète */
            eq_lim_share(p, 2);
            for (i = 0; i < 2 * 256; i++) {
                b[0][i] = rnd24();
                b[1][i] = 0;
            }
            eq_process(&p[0], b[0], 256);
            eq_process(&p[1], b[1], 256);
        }
        ok &= !p[0].lim.light;
        eq_free(&p[0]);
        eq_free(&p[1]);
    }
    check(ok, "allégés à partir de deux zones traitées à 96 kHz, et tant que cela dure", ok);
    for (k = 0; k < 3; k++) {                         /* bruit trop fort ; son faible ; crêtes entre les échantillons */
        double pk = 0, step = 0, was = 0;
        long bad = 0;
        memset(&l, 0, sizeof l);
        lim_init(&l, 96000, 1);
        for (i = 0; i < TN; i++) {
            x[0][i] = y[0][i] = k == 0 ? 4.0 * rnd24() / FULL : k == 1 ? 0.35 * sin((double)i * i * 1e-6) :
                                1.6 * sin(M_PI / 2 * (i % 4) + M_PI / 4);
            x[1][i] = y[1][i] = -0.5 * x[0][i];
        }
        for (i = 0; i < TN; i += 128) {
            l.light = k == 0 || (i / 6000) % 2;       /* allégé sans arrêt, ou une fois sur deux (62 ms) */
            lim_block(&l, 1, LIM_CEIL, 96000, y[0] + i, y[1] + i, TN - i < 128 ? TN - i : 128);
        }
        for (i = (int)l.delay; i < TN; i++) {
            const double in = x[0][i - (int)l.delay], g = y[0][i] / (k == 2 ? in : 1.0);
            pk = fmax(pk, fabs(y[0][i]));
            bad += y[0][i] != in;
            if (k == 2 && i > (int)l.delay)
                step = fmax(step, fabs(g - was));
            was = g;
        }
        if (k == 0)
            check(pk <= LIM_CEIL + 1e-7 && pk > 0.99 * LIM_CEIL, "allégé : échantillons sous -1 dBFS (crête, dB)", 20 * log10(pk));
        else if (k == 1)
            check(!bad, "d'un mode à l'autre, son faible : intact au bit près (trames changées)", (double)bad);
        else {
            snprintf(what, sizeof what, "  crêtes entre les échantillons : gain sans marche (plus grand pas par trame)");
            check(step < 0.012 && step > 1e-4, what, step);
        }
    }
}

/* Valeur non finie dans l'état d'un filtre : silence d'un bloc, traitements remis à zéro, le son revient. */
static void test_blown(void)
{
    static int32_t b[2 * 4800];
    static char js[3800];
    eq_t e;
    eqp_t p;
    double g = 0;
    int i, r;
    printf("\nFilet de sécurité\n");
    eq_default(&e);
    e.eq_on = e.fx_on = e.dly_on = e.flt_on = 1;
    e.fx_bypass = e.dly_bypass = e.flt_bypass = 0;
    e.b[1].gain = 6;
    e.flt_freq = 20000;
    eq_init(&p, FS, &e);
    for (i = 0; i < 4800; i++)
        b[2 * i] = b[2 * i + 1] = (int32_t)lrint(0.1 * FULL * sin(2 * M_PI * 440.0 * i / FS));
    p.st[0][1].z1 = NAN;
    run_eq(&p, b, 4800);
    for (i = 4000; i < 4800; i++)
        g = fmax(g, fabs(b[2 * i] / FULL));
    check(p.blown == 1 && b[0] == 0 && g > 0.05 && g < 0.5, "état non fini : une seule remise à zéro, le son revient", g);
    eq_free(&p);
    eq_default(&e);                                   /* réglages extrêmes : le relevé tient dans le tampon du moteur */
    for (i = 0; i < EQ_NB; i++)
        e.b[i] = (eq_band_t){ 1, 1, 1, -12, 19999.9, 0.333 };
    for (i = 0; i < EQ_NG; i++)
        e.geq[i] = -12;
    r = eq_json(&e, 1, 1, 1, js, sizeof js);
    check(r > 0 && r < 3300 && js[r - 1] == '}', "relevé des réglages : tient avec de la marge (octets)", r);
    e.flt2_gain = NAN;                                /* réglage illisible : borné, jamais un NaN */
    eq_parse_kv(&e, "DLY_TIME", "nan");
    eq_sanitize(&e, FS);
    check(e.flt2_gain == -24.0 && e.dly_time == DLY_MIN_MS, "réglage « nan » : ramené dans les bornes", e.dly_time);
}

/* ------------------------------------------------------------------ Latence (reserve.h) */

typedef struct { long under; unsigned long corr; double avg_ms, max_dev_ms; long res_max, res_end; } simres_t;

/* VBAN direct simulé, même logique que src_take : paquets de 256 trames émis à FS (1 + ppm), arrivant avec une gigue
 * de 0 à jit_ms ; à-coups de spike_ms toutes les 10 s pendant les spike_s premières secondes ; DAC à FS, périodes
 * de 128 trames. Statistiques après 5 s. */
static simres_t sim_vban(double ppm, double jit_ms, double spike_ms, double spike_s, double secs)
{
    const long P = 128, PK = 256, band = (long)(FS / 1000);
    const double alpha = P / (SKEW_AVG * FS);
    reserve_t r;
    skew_t k = { 0 };
    simres_t o = { 0 };
    uint32_t rng = 12345;
    long j = 0, n, nper = (long)(secs * FS / P), cnt = 0;
    unsigned long long w = 0, rp = 0;
    double arr_prev = 0, arr = 0, sum = 0, tgt_sum = 0;
    int primed = 0;

    reserve_init(&r, (long)(0.010 * FS), (long)(0.200 * FS), (long)(0.003 * FS), 0);
    skew_reset(&k, r.cur);
    for (n = 0; n < nper; n++) {
        double t = (double)n * P / FS;
        int64_t tms = (int64_t)(t * 1000);
        long av, target;
        for (;;) {                                         /* paquets arrivés à l'heure t */
            double send = (double)(j + 1) * PK / (FS * (1.0 + ppm * 1e-6)), d;
            rng = rng * 1664525u + 1013904223u;
            d = jit_ms * 1e-3 * (rng >> 8) / 16777216.0;
            if (spike_ms > 0 && send < spike_s && fmod(send, 10.0) < (double)PK / FS)
                d += spike_ms * 1e-3;
            arr = send + d > arr_prev ? send + d : arr_prev;
            if (arr > t)
                break;
            arr_prev = arr;
            w += PK;
            j++;
        }
        av = (long)(w - rp);
        reserve_relax(&r, tms);
        target = r.cur;
        if (!primed && av >= target + P) {
            primed = 1;
            skew_reset(&k, target);
        }
        if (av > target + (8 * P > target ? 8 * P : target)) {
            rp += (unsigned long long)(av - target - P);
            av = target + P;
        }
        if (primed) {
            long want = P;
            skew_step(&k, av - P, target, band, alpha);
            if (k.g.dir && (k.g.k += P) >= k.g.len) {      /* fin du glissement : une trame de plus ou de moins */
                want += k.g.dir;
                k.g.dir = 0;
                skew_moved(&k, want - P);
            }
            if (av < want) {
                rp += (unsigned long long)av;
                primed = 0;
                reserve_miss(&r, tms);
                if (t > 5.0)
                    o.under++;
            } else {
                rp += (unsigned long long)want;
            }
        }
        if (r.cur > o.res_max)
            o.res_max = r.cur;
        if (t > 5.0 && primed) {
            double dev = fabs(k.avg - target) * 1000.0 / FS;
            sum += k.avg;
            tgt_sum += target;
            cnt++;
            if (t > 10.0 && spike_ms <= 0 && dev > o.max_dev_ms)
                o.max_dev_ms = dev;
        }
    }
    o.corr = k.corr;
    o.avg_ms = cnt ? (sum - tgt_sum) / cnt * 1000.0 / FS : 0.0;   /* écart moyen à la réserve visée */
    o.res_end = r.cur;
    return o;
}

/* Glissement d'une trame (glide.h) : à la bonne place entre les trames, à -90 dB près, puis de nouveau au bit près. */
static void test_glide(void)
{
    enum { P = 128, GN = 64 * P, MG = GL_PRE + GL_POST };
    static int32_t src[2 * (GN + 2 * MG)], dst[2 * (GN + 64)], in[2 * (MG + P)];
    static const double F[3] = { 1000.0, 10000.0, 18000.0 };
    glide_t g = { 0, 0, 0 };
    char what[96];
    long i, j, o, used, moved;
    int32_t last = 0;
    int c, ok;
    printf("\nRattrapage d'horloge, une trame à la fois\n");
    glide_init();
    for (j = 0; j < 3; j++)
        for (c = -1; c <= 1; c += 2) {
            double e = 0, m = 0;
            long pos = 0;
            for (i = 0; i < GN + 2 * MG; i++) {
                src[2 * i] = (int32_t)lrint(sin(2 * M_PI * F[j] * (i - MG) / FS) * 0.5 * 8388607.0) * 256;
                src[2 * i + 1] = -src[2 * i];
            }
            glide_start(&g, c, GL_LEN);
            for (o = 0; o < 16 * P; o += P, pos += used)           /* source : une période écrite, lue à la demande */
                glide_run(&g, dst + 2 * o, P, src + 2 * (MG + pos), P + 2, 2, &used);
            for (i = 0; i < 16 * P; i++) {
                const double x = i >= GL_LEN ? 1.0 : 0.5 - 0.5 * cos(M_PI * (i + 1) / (GL_LEN + 1.0));
                const double y = sin(2 * M_PI * F[j] * (i + c * x) / FS) * 0.5, d = dst[2 * i] / 2147483648.0 - y;
                e += d * d;
                m += y * y;
            }
            snprintf(what, sizeof what, "%+d trame, sinus de %.0f Hz : écart au son idéal (dB)", c, F[j]);
            check(10 * log10(e / m) < -90.0 && pos == 16 * P + c && !g.dir, what, 10 * log10(e / m));
        }
    /* carte supplémentaire : périodes reçues, trames écrites en nombre variable ; compteur retrouvé intact */
    for (c = -1; c <= 1; c += 2) {
        memset(in, 0, sizeof in);
        moved = 0;
        for (o = i = 0; i < GN; i += P) {
            for (j = 0; j < P; j++)
                in[2 * (MG + j)] = in[2 * (MG + j) + 1] = (int32_t)(i + j) * 131072;
            if (i == 4 * P || i == 20 * P + 0)
                glide_start(&g, c, i == 4 * P ? GL_LEN : GL_FAST);
            j = glide_run(&g, dst + 2 * o, P + 1, in + 2 * GL_PRE, P, 2, &used);
            moved += P - j;
            o += j;
            memmove(in, in + 2 * P, 2 * MG * sizeof in[0]);
        }
        for (i = GL_POST + 1, ok = 1; i < o; i++) {                /* rampe : jamais un pas de travers */
            const double d = (dst[2 * i] - dst[2 * i - 2]) / 131072.0;
            ok &= d > 0.98 && d < 1.02 && dst[2 * i] == dst[2 * i + 1];
            last = dst[2 * i];
        }
        snprintf(what, sizeof what, "carte supplémentaire, deux fois %+d trame : rampe sans marche, compte juste", c);
        check(ok && moved == 2 * c && o == GN - 2 * c && last == (int32_t)(GN - 1 - GL_POST) * 131072, what, (double)moved);
    }
}

/* Sorties 16 et 24 bits (dsp.h) : au bit près si le son y tient, sinon tramé (moyenne juste, sans distorsion). */
static void test_quant(void)
{
    enum { GN = 48000 };
    static int32_t in[GN], o24[GN];
    static int16_t o16[GN];
    uint32_t rng = 1;
    double a = 0, b = 0, h3 = 0, h3i = 0;
    int i, ok = 1, ok2 = 1;
    printf("\nSorties 16 et 24 bits\n");
    for (i = 0; i < GN; i++)
        in[i] = (int32_t)((uint32_t)rand() << 17);
    dsp_to16(in, o16, GN, &rng);
    dsp_to24(in, o24, GN, &rng);
    for (i = 0; i < GN; i++) {
        ok &= (int32_t)((uint32_t)(int32_t)o16[i] << 16) == in[i];
        ok2 &= (int32_t)((uint32_t)o24[i] << 8) == in[i];
    }
    check(ok && ok2, "son en 16 bits : au bit près sur les deux", ok);
    for (i = 0; i < GN; i++)                                         /* sinus d'un pas de haut, sous le tramage */
        in[i] = (int32_t)lrint(65536.0 * sin(2 * M_PI * 1000.0 * i / FS));
    dsp_to16(in, o16, GN, &rng);
    for (i = 0; i < GN; i++) {
        a += o16[i] * sin(2 * M_PI * 1000.0 * i / FS) * 2 / GN;
        h3 += o16[i] * sin(2 * M_PI * 3000.0 * i / FS) * 2 / GN;
        h3i += o16[i] * cos(2 * M_PI * 3000.0 * i / FS) * 2 / GN;
    }
    check(fabs(a - 1.0) < 0.03 && hypot(h3, h3i) < 0.03, "16 bits, son d'un seul pas : rendu, sans harmonique 3", a);
    for (i = 0; i < GN; i++)
        in[i] = 1000 * 256 + 64;
    dsp_to24(in, o24, GN, &rng);
    for (i = 0; i < GN; i++)
        b += (double)o24[i] / GN;
    check(fabs(b - 1000.25) < 0.02, "24 bits : moyenne juste, au quart de pas", b);
    in[0] = INT32_MAX;
    in[1] = INT32_MIN + 1;
    for (i = 0, ok = 1; i < 100; i++) {
        dsp_to16(in, o16, 2, &rng);
        dsp_to24(in, o24, 2, &rng);
        ok &= o16[0] >= 32766 && o16[1] <= -32767 && o24[0] >= 8388606 && o24[1] <= -8388607;
    }
    check(ok, "pleine échelle : jamais de repli", ok);
}

static void test_latency(void)
{
    double drift[3] = { 300.0, -300.0, 0.0 };
    simres_t o;
    int i, ok;
    char what[96];

    for (i = 0; i < 3; i++) {
        double want = fabs(drift[i]) * 1e-6 * FS * 115.0;  /* trames d'écart sur 115 s */
        o = sim_vban(drift[i], 2.0, 0.0, 0.0, 120.0);
        snprintf(what, sizeof what, "VBAN direct %+.0f ppm, gigue 2 ms : aucun manque", drift[i]);
        check(o.under == 0, what, (double)o.under);
        snprintf(what, sizeof what, "  réserve moyenne - visée, après 10 s (ms, |x| < 1,5)");
        check(o.max_dev_ms < 1.5, what, o.max_dev_ms);
        snprintf(what, sizeof what, "  réserve restée au minimum, 10 ms");
        check(o.res_end == (long)(0.010 * FS), what, o.res_end * 1000.0 / FS);
        snprintf(what, sizeof what, "  trames retirées ou doublées (attendu %.0f)", want);
        ok = drift[i] != 0.0 ? fabs((double)o.corr - want) < 0.15 * want + 60 : o.corr < 100;
        check(ok, what, (double)o.corr);
    }
    o = sim_vban(100.0, 2.0, 30.0, 60.0, 600.0);
    check(o.under >= 1 && o.under <= 7, "à-coups de 30 ms pendant 60 s : manques (1 à 7)", (double)o.under);
    check(o.res_max * 1000.0 / FS >= 20.0 && o.res_max * 1000.0 / FS < 50.0, "  la réserve a grandi (ms, 20 à 50)",
          o.res_max * 1000.0 / FS);
    check(o.res_end == (long)(0.010 * FS), "  puis, sans à-coup, redescendue au minimum (ms)", o.res_end * 1000.0 / FS);
}

/* Gain en régime établi d'une sinusoïde passée par la source A d'une zone (correcteur tdb) : dB. */
static double tone_gain(const double tdb[MIX_NS][TONE_NB], double f)
{
    enum { MN = 128 };
    static int32_t a[2 * MN];
    mixz_t m;
    double tg[MIX_NS] = { 1.0, 0.0, 0.0 }, k = mix_coef(MN, FS), pk = 0.0;
    long p, i, t = 0;
    mix_init(&m, FS);
    for (p = 0; p < 1200; p++) {
        for (i = 0; i < MN; i++, t++)
            a[2 * i] = a[2 * i + 1] = (int32_t)lrint(1.0e8 * sin(2.0 * M_PI * f * t / FS));
        mix_run(&m, a, NULL, NULL, MN, tg, tdb, k);
        if (p >= 900)
            for (i = 0; i < 2 * MN; i++)
                if (fabs((double)a[i]) > pk)
                    pk = fabs((double)a[i]);
    }
    return 20.0 * log10(pk / 1.0e8 + 1.0e-12);
}

/* Mélange des sources d'une zone (page Mixage) : intact au bit près sans B ni C, somme exacte, arrondi doux au-delà
 * de -1 dBFS, glissement des gains sans saut, correcteur graves / médiums / aigus. */
static void test_mix(void)
{
    enum { MN = 128 };
    int32_t a[2 * MN], b[2 * MN], c[2 * MN], ref[2 * MN];
    mixz_t g;
    double k = mix_coef(MN, 48000), prev, maxjump = 0.0, tg[MIX_NS] = { 1.0, 1.0, 1.0 };
    double flat[MIX_NS][TONE_NB] = { { 0 } }, t6[MIX_NS][TONE_NB] = { { 0 } };
    long i, p;
    int same, inside = 1, mono = 1;
    printf("\nMélange des sources d'une zone\n");
    for (i = 0; i < 2 * MN; i++)
        a[i] = ref[i] = (int32_t)((i * 7919L) % 200001L - 100000L) * 1000;
    mix_init(&g, FS);
    same = mix_run(&g, a, NULL, NULL, MN, tg, flat, k);
    check(same && !memcmp(a, ref, sizeof a), "sans B ni C, A à 0 dB, correcteur à plat : intacte au bit près", same);
    for (i = 0; i < 2 * MN; i++) {
        b[i] = 1000;
        c[i] = -300;
    }
    g.g[1] = 1.0;
    mix_run(&g, a, b, NULL, MN, tg, flat, k);
    for (i = 0, same = 1; i < 2 * MN; i++)
        same &= a[i] == ref[i] + 1000;
    check(same, "A et B à 0 dB : somme exacte, échantillon par échantillon", same);
    memcpy(a, ref, sizeof a);
    g.g[2] = 1.0;
    mix_run(&g, a, b, c, MN, tg, flat, k);
    for (i = 0, same = 1; i < 2 * MN; i++)
        same &= a[i] == ref[i] + 700;
    check(same, "A, B et C à 0 dB : somme exacte", same);
    check(mix_sat(1.5e9) == 1500000000 && mix_sat(-1.5e9) == -1500000000, "sous -1 dBFS : arrondi doux sans effet", 0);
    for (i = 0; i < 2000; i++) {
        double v = 1.9e9 + i * 2.0e6;                 /* de -1 dBFS à près de 3 fois la pleine échelle */
        int32_t y = mix_sat(v), y2 = mix_sat(v + 2.0e6);
        inside &= y <= INT32_MAX && y >= 1900000000;
        mono &= y2 >= y;
        if (mix_sat(-v) != -y)
            mono = 0;
    }
    check(inside && mono, "au-delà de -1 dBFS : courbe douce, croissante, symétrique, sans dépasser la pleine échelle", 0);
    check(mix_sat(4.0e9) > 2140000000, "3,4 fois la pleine échelle : près de la pleine échelle", mix_sat(4.0e9) / 2147483648.0);
    /* rampe : de 0 dB à -20 dB sur A, avec un signal constant ; aucun saut d'une trame à la suivante */
    mix_init(&g, FS);
    prev = 1.0e8;
    tg[0] = 0.1;
    for (p = 0; p < 60; p++) {
        for (i = 0; i < 2 * MN; i++)
            a[i] = 100000000;
        mix_run(&g, a, NULL, NULL, MN, tg, NULL, k);
        for (i = 0; i < MN; i++) {
            double d = fabs(a[2 * i] - prev);
            if (d > maxjump)
                maxjump = d;
            prev = a[2 * i];
        }
    }
    check(maxjump < 1.0e8 * 0.9 * k / MN * 1.01 + 2, "gain qui glisse : pas plus d'un pas de rampe entre deux trames", maxjump);
    check(fabs(g.g[0] - 0.1) < 1e-12, "gain arrivé exactement à la valeur visée", g.g[0]);
    /* B retirée : son gain retombe à 0 ; C partie : gain nul aussitôt */
    g.g[1] = 0.5;
    g.g[2] = 0.5;
    tg[0] = 1.0;
    tg[1] = 0.0;
    for (p = 0; p < 60; p++)
        mix_run(&g, a, b, NULL, MN, tg, NULL, k);
    for (p = 0, prev = 1.0; prev != 0.0 && p < 60; p++)
        prev = mix_step(prev, 0.0, k);
    check(p * MN < 0.030 * FS && fabs(mix_coef(MN, FS) - k) < 1e-9, "gain arrivé à sa valeur en moins de 30 ms (ms)", p * MN / 48.0);
    check(g.g[1] == 0.0 && g.g[2] == 0.0, "fondu de sortie de B, C partie : gains exactement nuls", g.g[1] + g.g[2]);
    /* correcteur de tonalité de la source A */
    t6[0][0] = 6.0;
    check(fabs(tone_gain(t6, 20.0) - 6.0) < 0.35, "graves +6 dB : +6 dB à 20 Hz", tone_gain(t6, 20.0));
    check(fabs(tone_gain(t6, 100.0) - 3.0) < 0.3, "  +3 dB à 100 Hz (milieu du plateau)", tone_gain(t6, 100.0));
    check(fabs(tone_gain(t6, 5000.0)) < 0.1, "  aigus intacts (5 kHz)", tone_gain(t6, 5000.0));
    t6[0][0] = 0.0;
    t6[0][1] = -6.0;
    check(fabs(tone_gain(t6, 1000.0) + 6.0) < 0.05, "médiums -6 dB : -6 dB à 1 kHz", tone_gain(t6, 1000.0));
    check(fabs(tone_gain(t6, 30.0)) < 0.3, "  graves à peine touchés (30 Hz)", tone_gain(t6, 30.0));
    t6[0][1] = 0.0;
    t6[0][2] = 9.0;
    prev = 10 * log10(eq_h2(EQ_HIGHSHELF, pow(10, 9.0 / 40), 0.70710678, 2.0));
    check(fabs(tone_gain(t6, 20000.0) - prev) < 0.3, "aigus +9 dB : +8,3 dB à 20 kHz, comme la courbe analogique", tone_gain(t6, 20000.0));
    prev = 10 * log10(eq_h2(EQ_HIGHSHELF, pow(10, 9.0 / 40), 0.70710678, 1.4));
    check(fabs(tone_gain(t6, 14000.0) - prev) < 0.1, "  à 14 kHz aussi", tone_gain(t6, 14000.0));
    check(fabs(tone_gain(t6, 200.0)) < 0.1, "  graves intacts (200 Hz)", tone_gain(t6, 200.0));
    t6[0][2] = 40.0;
    check(tone_gain(t6, 20000.0) < 12.5, "correcteur borné à +12 dB", tone_gain(t6, 20000.0));
    /* retour à plat : le son redevient identique au bit près une fois l'état éteint */
    mix_init(&g, FS);
    t6[0][2] = 6.0;
    tg[0] = 1.0;
    for (p = 0; p < 200; p++) {
        for (i = 0; i < 2 * MN; i++)
            a[i] = (p & 1) ? 50000000 : -50000000;
        mix_run(&g, a, NULL, NULL, MN, tg, t6, k);
    }
    for (p = 0, same = 0; p < 400 && !same; p++) {
        for (i = 0; i < 2 * MN; i++)
            a[i] = ref[i];
        same = mix_run(&g, a, NULL, NULL, MN, tg, flat, k);
    }
    check(same && !memcmp(a, ref, sizeof a), "correcteur remis à plat : de nouveau intact au bit près (périodes)", (double)p);
}

/* ------------------------------------------------------------------ Réglages changés pendant la lecture */

#define KL 48000
#define KP 100                                        /* période : KL / 2 en est un multiple */
static int32_t kb[2 * KL];

/* Le réglage change à la trame KL / 2, à quatre endroits de l'onde (ph, en tours) : le claquement en dépend ; pire des quatre. */
#define KPH 4

static void click_tone(double f, double ph)          /* sinus à -20 dBFS sur les deux voies ; phase ph à la trame KL / 2 */
{
    int i;
    for (i = 0; i < KL; i++)
        kb[2 * i] = kb[2 * i + 1] = (int32_t)lrint(0.1 * 2147483648.0 * sin(2 * M_PI * (f * (i - KL / 2) / FS + ph)));
}

/* Crête (dBFS) au-dessus de 4 kHz de la voie ch de x (nch voies) après la trame KL / 2, où le réglage change : ce qu'on entend
 * d'un claquement, le son lui-même étant plus bas (passe-haut du 8e ordre). */
static double click_db(const int32_t *x, int nch, int ch)
{
    static const double Q[4] = { 0.50979558, 0.60134489, 0.89997622, 2.56291545 };
    dsp_bq_t s[4];
    dsp_coef_t c[4];
    double pk = 1e-12, v;
    int i, j;
    memset(s, 0, sizeof s);
    for (j = 0; j < 4; j++)
        c[j] = dsp_design(SEC_HP, FS, 4000.0, Q[j]);
    for (i = 0; i < KL; i++) {
        for (v = x[i * nch + ch] / 2147483648.0, j = 0; j < 4; j++)
            v = dsp_biquad(&c[j], &s[j], v);
        if (i >= KL / 2)
            pk = fmax(pk, fabs(v));
    }
    return 20 * log10(pk);
}

static double click_eq(const eq_t *a, const eq_t *b, double f)
{
    double v = -240;
    eqp_t p;
    int i, k;
    for (k = 0; k < KPH; k++) {
        click_tone(f, k / (2.0 * KPH));
        eq_init(&p, FS, a);
        for (i = 0; i < KL; i += KP) {
            if (i == KL / 2)
                eq_set(&p, b);
            eq_process(&p, kb + 2 * i, KP);
        }
        eq_free(&p);
        v = fmax(v, click_db(kb, 2, 0));
    }
    return v;
}

static double click_mix(double g0, double g1, double f)
{
    double ta[MIX_NS][TONE_NB] = { { g0, g0, g0 } }, tb[MIX_NS][TONE_NB] = { { g1, g1, g1 } }, tg[MIX_NS] = { 1.0, 0.0, 0.0 };
    double v = -240;
    mixz_t m;
    int i, k;
    for (k = 0; k < KPH; k++) {
        click_tone(f, k / (2.0 * KPH));
        mix_init(&m, FS);
        for (i = 0; i < KL; i += KP)
            mix_run(&m, kb + 2 * i, NULL, NULL, KP, tg, i < KL / 2 ? ta : tb, mix_coef(KP, FS));
        v = fmax(v, click_db(kb, 2, 0));
    }
    return v;
}

/* Deux voies d'une coupure f0, qui passe à f1 : pire des deux. *flat : plus grand écart (dB) de la crête de leur somme, période du
 * son par période ; *end : écart au filtre qui aurait toujours été à f1, à la fin (dBFS) ; *ok : ni fondu, ni glissement en cours. */
static double click_ways(int slope, double f0, double f1, double f, double *flat, double *end, int *ok)
{
    static int32_t out[2 * KL], ref[2 * KL];
    const int per = (int)(FS / f);
    double v = -240;
    dsp_cfg_t c;
    dsp_t d;
    int i, j, k;
    dsp_cfg_default(&c, 2);
    c.slope = slope;
    for (*flat = *end = 0, *ok = 1, k = 0; k < KPH; k++) {
        click_tone(f, k / (2.0 * KPH));
        bands(&c, SRC_L, 0, &f1, 1);
        dsp_init(&d, FS, &c);
        dsp_process(&d, kb, ref, KL);
        dsp_free(&d);
        bands(&c, SRC_L, 0, &f0, 1);
        dsp_init(&d, FS, &c);
        for (i = 0; i < KL; i += KP) {
            if (i == KL / 2) {
                bands(&c, SRC_L, 0, &f1, 1);
                dsp_set(&d, &c);
            }
            dsp_process(&d, kb + 2 * i, out + 2 * i, KP);
            *ok &= d.fade == 1.0;
        }
        *ok &= !d.gliding;
        dsp_free(&d);
        for (i = KL / 4; i + per <= KL; i += per) {
            double m = 1e-12;
            for (j = i; j < i + per; j++)
                m = fmax(m, fabs(((double)out[2 * j] + out[2 * j + 1]) / 2147483648.0));
            *flat = fmax(*flat, fabs(20 * log10(m / 0.1)));
        }
        for (i = 2 * (KL - 4800); i < 2 * KL; i++)
            *end = fmax(*end, fabs(((double)out[i] - ref[i]) / 2147483648.0));
        v = fmax(v, fmax(click_db(out, 2, 0), click_db(out, 2, 1)));
    }
    *end = 20 * log10(*end + 1e-12);
    return v;
}

static void click_check(double v, double max, const char *what) { check(v < max, what, v); }

static void test_clicks(void)
{
    static const double W[4][2] = { { 500, 2000 }, { 2000, 500 }, { 80, 120 }, { 3000, 300 } };
    static const int S[3] = { 12, 24, 48 };
    eq_t a, b;
    double v, flat, end;
    char what[120];
    int i, s, ok;
    printf("\nRéglages changés pendant la lecture (son à -20 dBFS, crête au-dessus de 4 kHz)\n");
    eq_default(&a);
    a.geq_on = 1;
    b = a;
    for (i = 0; i < EQ_NG; i++) {
        a.geq[i] = -12;
        b.geq[i] = 12;
    }
    click_check(click_eq(&a, &b, 100), -60, "10 bandes, de -12 à +12 dB, 100 Hz (dBFS)");
    click_check(click_eq(&a, &b, 1000), -40, "  1 kHz");
    for (i = 0; i < EQ_NG; i++)
        a.geq[i] = 0;
    click_check(click_eq(&a, &b, 100), -60, "  bandes neutres qui repartent, 0 à +12 dB, 100 Hz");
    click_check(click_eq(&b, &a, 100), -60, "  +12 dB à 0, 100 Hz");
    eq_default(&a);
    a.eq_on = 1;
    b = a;
    for (i = 0; i < EQ_NB; i++) {
        a.b[i].gain = -12;
        b.b[i].gain = 12;
        b.b[i].freq = fmin(a.b[i].freq * 3, 15000);
    }
    click_check(click_eq(&a, &b, 100), -60, "paramétrique, gains et fréquences ensemble, 100 Hz");
    click_check(click_eq(&a, &b, 1000), -40, "  1 kHz");
    click_check(click_mix(-12, 12, 100), -60, "correcteur d'une source, de -12 à +12 dB, 100 Hz");
    click_check(click_mix(-12, 12, 1000), -45, "  1 kHz");
    click_check(click_mix(0, 12, 100), -60, "  à plat (son intact), puis +12 dB, 100 Hz");
    for (s = 0; s < 3; s++)
        for (i = 0; i < 4; i++) {
            v = click_ways(S[s], W[i][0], W[i][1], 100, &flat, &end, &ok);
            snprintf(what, sizeof what, "LR%d, coupure de %.0f à %.0f Hz, 100 Hz", S[s] / 6, W[i][0], W[i][1]);
            check(ok && v < -80, what, v);
            v = click_ways(S[s], W[i][0], W[i][1], 1000, &flat, &end, &ok);
            check(ok && v < -65, "  1 kHz", v);
            check(flat < (S[s] == 48 ? 1.0 : 0.5), "  somme des deux voies tenue pendant le glissement, écart (dB)", flat);
            check(end < -150, "  ensuite : comme une coupure réglée ainsi depuis le début (dBFS)", end);
        }
}

/* ------------------------------------------------------------------ Mixage : départs et retours d'effets (mixer.h) */

#define XN 96000                                     /* 2 s à 48 kHz : un nombre entier de périodes de 256 trames */
#define XP 256
static int32_t xa[2 * XN], xb[2 * XN], xc[2 * XN], xo[2 * XN], xr[2 * XN];
static double xtap[6 * XP];
static eqp_t xp;
static mixz_t xm;

/* Mixage en service, faders et retours à 0 dB, départs fermés ; effets et sirène en service, hors bypass, sans couleur. */
static eq_t mx_eq(void)
{
    static const char *kv[][2] = { {"MIX_ON", "1"}, {"MIX_BYPASS", "0"}, {"MIX_SIR_ECHO", "0"}, {"MIX_SIR_REV", "0"},
        {"FX_ON", "1"}, {"FX_BYPASS", "0"}, {"ECHO_TIME", "100"}, {"ECHO_FB", "0"}, {"ECHO_TONE", "20000"}, {"REV_TIME", "0.5"},
        {"REV_PRE", "0"}, {"DLY_ON", "1"}, {"DLY_BYPASS", "0"}, {"DLY_TIME", "100"}, {"DLY_FB", "0"}, {"DLY_TONE", "20000"},
        {"DLY_LOW", "20"}, {"DLY_DRIVE", "0"}, {"DLY_MOD", "0"}, {"FLT_ON", "1"}, {"FLT_BYPASS", "0"}, {"FLT_FREQ", "1000"},
        {"FLT_RES", "0"}, {"SIR_ON", "1"}, {"SIR_WAVE", "0"}, {"SIR_DEPTH", "0"}, {"SIR_PITCH", "500"}, {"SIR_LEVEL", "-12"},
        {"SIR_TONE", "20000"}, {"SIR_RELEASE", "50"}, {"SIR_SWEEP", "0"} };
    eq_t e;
    int i;
    eq_default(&e);
    for (i = 0; i < (int)(sizeof kv / sizeof kv[0]); i++)
        eq_parse_kv(&e, kv[i][0], kv[i][1]);
    return e;
}

static void mx_new(const eq_t *e)
{
    eq_free(&xp);
    eq_init(&xp, FS, e);
    mix_init(&xm, FS);
}

/* Trames f0 à f1 des sources (b, c : NULL si absentes) par la zone, comme le moteur ; résultat dans xo. */
static void mx_go(const int32_t *b, const int32_t *c, long f0, long f1)
{
    static const double tg[3] = { 1, 1, 1 };
    long n;
    int j;
    memcpy(xo + 2 * f0, xa + 2 * f0, 2 * (size_t)(f1 - f0) * sizeof *xo);
    for (n = f0; n < f1; n += XP) {
        double fd[3];
        for (j = 0; j < 3; j++)
            fd[j] = mx_want(&xp.tgt) ? mx_fader(&xp.tgt, j) : 1.0;
        mix_run_mx(&xm, xo + 2 * n, b ? b + 2 * n : NULL, c ? c + 2 * n : NULL, XP, tg, NULL, mix_coef(XP, FS), fd,
                   mx_active(&xp.mx, &xp.tgt) ? xtap : NULL);
        for (j = 0; j < 3; j++)
            xp.mx.in[j] = xm.live[j] ? xtap + 2 * XP * j : NULL;
        xp.mx.len = XP;
        xp.mx.pad = xm.pad;
        eq_process(&xp, xo + 2 * n, XP);
    }
}

static void mx_run(const eq_t *e, const int32_t *b, const int32_t *c)
{
    mx_new(e);
    mx_go(b, c, 0, XN);
}

static void mx_sine(int32_t *x, double f, double amp, long a, long b)
{
    long i;
    memset(x, 0, 2 * XN * sizeof *x);
    for (i = a; i < b; i++)
        x[2 * i] = x[2 * i + 1] = (int32_t)(amp * 8388607.0 * sin(2 * M_PI * f * i / FS)) * 256;
}

static void mx_noise(int32_t *x, double amp, long a, long b)
{
    static uint32_t r = 4242;
    long i;
    memset(x, 0, 2 * XN * sizeof *x);
    for (i = 2 * a; i < 2 * b; i++) {
        r = r * 1664525u + 1013904223u;
        x[i] = (int32_t)((r / 2147483648.0 - 1.0) * amp * 8388607.0) * 256;
    }
}

static int mx_rnd(int n)                             /* entier au hasard, 0 à n - 1 */
{
    static uint32_t r = 99;
    r = r * 1664525u + 1013904223u;
    return (int)((r >> 16) % (uint32_t)n);
}

static double mx_rms(const int32_t *x, long a, long b)
{
    double s = 0.0;
    long i;
    for (i = 2 * a; i < 2 * b; i++)
        s += (x[i] / 2147483648.0) * (x[i] / 2147483648.0);
    return sqrt(s / (2.0 * (b - a)));
}

/* Niveau de xo sur a..b, rapporté à celui de ref sur c..d, dB (-200 : silence exact). */
static double mx_rel(const int32_t *ref, long a, long b, long c, long d)
{
    const double v = mx_rms(xo, a, b);
    return v == 0.0 ? -200.0 : 20 * log10(v / mx_rms(ref, c, d));
}

/* Plus grande courbure entre trois trames : un clic y ressort bien plus qu'un son grave. */
static double mx_click(long a, long b)
{
    double j = 0.0;
    long i;
    for (i = a + 1; i < b - 1; i++)
        j = fmax(j, fabs((double)xo[2 * i - 2] - 2.0 * xo[2 * i] + xo[2 * i + 2]) / 2147483648.0);
    return j;
}

static int mx_same(const int32_t *x, const int32_t *y, long a, long b)
{
    return !memcmp(x + 2 * a, y + 2 * a, 2 * (size_t)(b - a) * sizeof *x);
}

static void test_mixer(void)
{
    static const char *const cn[4] = { "A", "B", "C", "sirène" }, *const fn[4] = { "filtre", "délai", "écho", "réverbération" };
    eq_t e, l;
    double v, w;
    long i;
    int c, f, k, ok;
    char what[160];
    printf("Mixage : départs et retours d'effets\n");

    /* au bit près */
    mx_noise(xa, 0.5, 0, XN);
    mx_noise(xb, 0.2, 0, XN);
    mx_noise(xc, 0.2, 0, XN);
    e = mx_eq();
    mx_run(&e, NULL, NULL);
    check(mx_same(xo, xa, 0, XN), "mixage en service, faders à 0 dB, départs fermés : au bit près", 0);
    check(!xp.fx.eact && !xp.fx.ract && !xp.dly.act, "  aucun effet calculé sans rien y envoyer", 0);
    check(xm.pk[0] > 0.45 && xm.pk[1] == 0 && xp.mx.pk[MXS_CH + MX_SIR] == 0, "  crête de la source A publiée, et d'elle seule", xm.pk[0]);
    memcpy(xr, xa, sizeof xr);
    mix_init(&xm, FS);
    for (i = 0; i < XN; i += XP) {
        static const double tg[3] = { 1, 1, 1 };
        mix_run(&xm, xr + 2 * i, xb + 2 * i, xc + 2 * i, XP, tg, NULL, mix_coef(XP, FS));
    }
    mx_run(&e, xb, xc);
    check(mx_same(xo, xr, 0, XN), "  trois sources : la somme de la zone, au bit près", 0);
    for (ok = 1, k = 0; k < 4; k++) {                /* bypass, plugin arrêté : la chaîne d'avant, effets en route */
        l = mx_eq();
        for (c = 0; c < MX_CH; c++) {
            l.mix_level[c] = -7.0 - c;
            for (f = 0; f < MX_FX; f++)
                l.mix_send[c][f] = 80;
        }
        l.mix_flt = k % 3;
        l.mix_mute[MX_B] = l.mix_pre[MX_C] = l.mix_feed[MX_ECHO][MX_REV] = 1;
        l.echo_level = 40;
        l.dly_mix = 60;
        l.lim_on = k & 1;
        e = mx_eq();
        e.mix_on = 0;
        e.echo_level = 40;
        e.dly_mix = 60;
        e.lim_on = k & 1;
        mx_new(&e);
        xp.sir.gate = 1;
        mx_go(xb, xc, 0, XN);
        memcpy(xr, xo, sizeof xr);
        l.mix_on = k < 2;
        l.mix_bypass = k < 2;
        mx_new(&l);
        xp.sir.gate = 1;
        mx_go(xb, xc, 0, XN);
        ok &= mx_same(xo, xr, 0, XN) && !xp.mx.act;
    }
    check(ok, "mixage en bypass ou plugin arrêté : effets en série, au bit près", 0);
    l = mx_eq();
    l.mix_level[MX_A] = -20;
    l.mix_send[MX_A][MX_ECHO] = 100;
    eq_all_off(&l);
    mx_run(&l, NULL, NULL);
    check(mx_same(xo, xa, 0, XN), "zone sans traitements : son au bit près, mixage compris", 0);

    /* faders et coupures : son direct */
    mx_sine(xa, 1000, 0.1, 0, XN);
    memset(xb, 0, sizeof xb);
    for (c = 0; c < 3; c++) {
        const int32_t *b = c == 1 ? xa : NULL, *d = c == 2 ? xa : NULL;
        memcpy(xr, xa, sizeof xr);
        if (c)                                       /* la source B ou C seule : A muette */
            memcpy(xc, xa, sizeof xc), memset(xa, 0, sizeof xa), b = c == 1 ? xc : NULL, d = c == 2 ? xc : NULL;
        e = mx_eq();
        e.mix_level[c] = -6;
        mx_run(&e, b, d);
        v = mx_rel(xr, XN / 2, XN, XN / 2, XN);
        e.mix_level[c] = 6;
        mx_run(&e, b, d);
        w = mx_rel(xr, XN / 2, XN, XN / 2, XN);
        e.mix_level[c] = MX_OFF_DB;
        mx_run(&e, b, d);
        ok = mx_rel(xr, XN / 2, XN, XN / 2, XN) == -200.0;
        e.mix_level[c] = 0;
        e.mix_mute[c] = 1;
        mx_run(&e, b, d);
        ok &= mx_rel(xr, XN / 2, XN, XN / 2, XN) == -200.0;
        snprintf(what, sizeof what, "fader de %s : -6 dB, +6 dB, fermé et coupé (silence exact)", cn[c]);
        check(ok && fabs(v + 6) < 0.01 && fabs(w - 6) < 0.01, what, v);
        memcpy(xa, xr, sizeof xa);
    }
    mx_sine(xa, 1000, 0.98, 0, XN);
    e = mx_eq();
    e.mix_level[MX_A] = 6;
    mx_run(&e, NULL, NULL);
    for (v = 0.0, i = XN; i < 2 * XN; i++)
        v = fmax(v, fabs(xo[i] / 2147483648.0));
    check(v <= LIM_SAFE + 1e-6 && xm.pad == MIX_PAD, "fader à +6 dB sur un son à pleine échelle : tenu par le limiteur", v);
    {                                                /* le sinus reste un sinus : résidu après retrait du fondamental */
        double p = 0.0, q = 0.0;
        for (i = XN / 2; i < XN; i++) {
            p += xo[2 * i] / 2147483648.0 * sin(2 * M_PI * 1000 * i / FS) / (XN / 4);
            q += xo[2 * i] / 2147483648.0 * cos(2 * M_PI * 1000 * i / FS) / (XN / 4);
        }
        for (w = 0.0, i = XN / 2; i < XN; i++) {
            const double d = xo[2 * i] / 2147483648.0 - p * sin(2 * M_PI * 1000 * i / FS) - q * cos(2 * M_PI * 1000 * i / FS);
            w += d * d;
        }
        v = sqrt(w / (XN / 2)) / (hypot(p, q) * M_SQRT1_2);
    }
    check(v < 0.002, "  sans distorsion (moins de 0,2 %)", v);

    /* chaque voie vers chaque effet : lui seul est nourri ; retour à -10 dB, puis coupé ; voie coupée ; avant fader */
    for (c = 0; c < MX_CH; c++)
        for (f = 0; f < MX_FX; f++) {
            const int32_t *b = c == MX_B ? xb : NULL, *d = c == MX_C ? xb : NULL;
            double lv[7];
            memset(xa, 0, sizeof xa);
            mx_sine(xb, 500, 0.02, 0, 24064);
            if (c == MX_A)
                memcpy(xa, xb, sizeof xa);
            for (ok = 1, k = 0; k < 7; k++) {
                e = mx_eq();
                e.sir_level = -34;                   /* sirène aussi faible que les sources : délai sans saturation */
                e.flt_freq = 500;
                e.mix_send[c][f] = k == 6 ? 50 : 100;
                e.mix_pre[c] = k != 4 && k != 6;
                if (k != 6)
                    e.mix_level[c] = MX_OFF_DB;      /* fader fermé : l'effet seul */
                if (k == 1) e.mix_ret[f] = -10;
                if (k == 2) e.mix_rmute[f] = 1;
                if (k == 3) e.mix_mute[c] = 1;
                if (k == 5) e.mix_ret[f] = 6;
                mx_new(&e);
                xp.sir.gate = c == MX_SIR;
                mx_go(b, d, 0, 24064);
                if (k == 0) {
                    ok &= xp.dly.act == (f == MX_DLY) && xp.fx.eact == (f == MX_ECHO) && xp.fx.ract == (f == MX_REV);
                    for (i = 0; i < MX_FX; i++)
                        ok &= (xp.mx.pk[MXS_FX + i] > 0.0) == (i == f);
                }
                lv[k] = mx_rms(xo, 12032, 24064);
                if (k == 6)                          /* fader à 0 dB, départ à 50 % après fader : moitié de l'effet seul */
                    lv[k] = xp.mx.pk[MXS_FX + f];
                if (k == 0)
                    v = xp.mx.pk[MXS_FX + f];
            }
            ok &= lv[0] > 1e-3 && fabs(20 * log10(lv[1] / lv[0]) + 10) < 0.02 && fabs(20 * log10(lv[5] / lv[0]) - 6) < 0.05;
            ok &= lv[2] == 0.0 && lv[3] == 0.0 && lv[4] == 0.0 && fabs(20 * log10(lv[6] / v) + 6.02) < 0.05;
            snprintf(what, sizeof what, "%s vers %s : lui seul ; retour, coupures, fader", cn[c], fn[f]);
            check(ok, what, 20 * log10(lv[1] / fmax(lv[0], 1e-12)));
        }

    /* écho : impulsion de 10 ms, répétition à 100 ms (son traité : LATE trames de plus, le limiteur) ; égaliseurs sur le son direct seulement */
    mx_sine(xa, 1000, 0.25, 24000, 24480);
    e = mx_eq();
    e.mix_send[MX_A][MX_ECHO] = 50;
    mx_run(&e, NULL, NULL);
    v = mx_rel(xa, 28800 + LATE, 29280 + LATE, 24000, 24480);
    check(fabs(v + 6.02) < 0.05 && mx_same(xo, xa, 0, 24000), "départ écho 50 % : répétition 100 ms après, à -6 dB", v);
    e.geq_on = 1;
    e.geq[5] = -12;
    mx_run(&e, NULL, NULL);
    v = mx_rel(xa, 28800 + LATE, 29280 + LATE, 24000, 24480);
    w = mx_rel(xa, 24000 + LATE, 24480 + LATE, 24000, 24480);
    check(w < -8 && fabs(v + 6.02) < 0.05, "  départ pris avant les égaliseurs : la répétition garde son niveau", v);
    e = mx_eq();
    e.mix_send[MX_A][MX_ECHO] = 100;
    mx_run(&e, NULL, NULL);
    v = mx_rms(xo, 30500, 34000);
    e.mix_feed[MX_ECHO][MX_REV] = 1;
    mx_run(&e, NULL, NULL);
    w = mx_rms(xo, 30500, 34000);
    check(v < 1e-6 && w > 1e-3 && mx_rms(xo, 25500, 28700) < 1e-6, "retour de l'écho dans la réverbération : traîne après la répétition", w);

    /* filtres : place */
    mx_sine(xa, 4000, 0.1, 0, XN);
    e = mx_eq();
    e.mix_flt = MXF_ZONE;
    e.mix_send[MX_A][MX_FLT] = 100;                  /* sans effet quand le filtre est en série */
    mx_run(&e, NULL, NULL);
    v = mx_rel(xa, XN / 2, XN, XN / 2, XN);
    e.flt_bypass = 1;
    mx_run(&e, NULL, NULL);
    check(fabs(v + 24.5) < 1.5 && mx_same(xo, xa, 0, XN), "filtre en série sur le son de la zone (4 kHz) ; en bypass : au bit près", v);
    e = mx_eq();
    e.mix_flt = MXF_SIR;
    mx_run(&e, NULL, NULL);
    ok = mx_same(xo, xa, 0, XN);
    memset(xa, 0, sizeof xa);
    e.flt_type = FLT_HP;
    e.flt_freq = 500;
    mx_new(&e);
    xp.sir.gate = 1;
    mx_go(NULL, NULL, 0, XN);
    v = 20 * log10(mx_rms(xo, XN / 2, XN));
    check(ok && fabs(v + 18.06) < 0.1, "filtre en série sur la sirène : sources intactes, sirène à -3 dB à la coupure", v);

    /* silence : exact, sans calcul ; après une traîne, de nouveau */
    e = mx_eq();
    for (c = 0; c < MX_CH; c++)
        for (f = 0; f < MX_FX; f++)
            e.mix_send[c][f] = 100;
    e.mix_level[MX_A] = 6;
    e.lim_on = 1;
    mx_run(&e, xa, xa);
    check(mx_rms(xo, 0, XN) == 0.0 && xp.mx.rest && !xp.fx.eact && !xp.fx.ract && !xp.dly.act,
          "silence, tout ouvert : silence exact, rien de calculé", 0);
    mx_noise(xa, 0.3, 0, 9600);
    mx_go(NULL, NULL, 0, XN);
    ok = mx_rms(xo, 9600, 19200) > 1e-3;
    memset(xa, 0, sizeof xa);
    for (k = 0; k < 4; k++)
        mx_go(NULL, NULL, 0, XN);
    check(ok && mx_rms(xo, 0, XN) == 0.0 && xp.mx.rest && !xp.fx.ract, "  traîne éteinte : de nouveau silence exact, rien de calculé", 0);

    /* source arrêtée net en plein son : ses départs descendent en 2 ms */
    for (i = 0; i < XN; i++)
        xb[2 * i] = xb[2 * i + 1] = i < 24064 ? 0x20000000 : 0;
    e = mx_eq();
    e.mix_level[MX_B] = MX_OFF_DB;
    e.mix_pre[MX_B] = 1;
    e.mix_send[MX_B][MX_ECHO] = 100;
    mx_new(&e);
    mx_go(xb, NULL, 0, 24064);
    mx_go(NULL, NULL, 24064, XN);
    for (v = 0.0, i = 27000; i < 32000; i++)
        v = fmax(v, fabs((double)xo[2 * i + 2] - xo[2 * i]) / 2147483648.0);
    check(v < 0.004 && mx_rms(xo, 26000, 28000) > 0.2, "source arrêtée en plein son : pas de saut dans l'écho", v);

    /* effets en série rejoués par la matrice : même son que la chaîne habituelle */
    for (v = 0.0, k = 0; k < 6; k++) {
        e = mx_eq();
        e.mix_on = 0;
        e.echo_level = 10 + 15 * k;
        e.rev_level = 60 - 10 * k;
        e.dly_mix = 20 * k;
        e.dly_fb = e.echo_fb = 50;
        e.flt_type = k % 3;
        e.flt2_bypass = k & 1;
        e.dly_mode = k & 1;
        e.echo_ping = k > 2;
        mx_noise(xa, 0.2, 0, 60000);
        mx_new(&e);
        xp.sir.gate = 1;
        mx_go(NULL, NULL, 0, XN);
        memcpy(xr, xo, sizeof xr);
        mx_new(&e);
        xp.sir.gate = 1;
        for (i = 0; i < XN; i += XP) {               /* matrice gardée de force, avec les gains des effets en série */
            if (!xp.mx.act) {
                mx_gains(&xp.tgt, 0, xp.mx.g);
                xp.mx.act = xp.mx.dirty = 1;
                xp.mx.place = MXF_ZONE;
            }
            mx_go(NULL, NULL, i, i + XP);
        }
        for (i = 0; i < 2 * XN; i++)
            v = fmax(v, fabs((double)xo[i] - xr[i]) / 2147483648.0);
    }
    check(v < 3e-7, "effets en série rejoués par la matrice : même son", v);

    /* mise en service, réglages et retour en pleine lecture, effets chargés : pas de clic */
    mx_sine(xa, 100, 0.2, 0, XN);
    mx_sine(xb, 50, 0.1, 0, XN);
    e = mx_eq();
    e.mix_bypass = 1;
    e.flt_freq = 4000;
    e.echo_level = 40;
    e.rev_level = 30;
    e.dly_mix = 40;
    e.echo_tone = e.dly_tone = 2000;
    mx_new(&e);
    mx_go(xb, NULL, 0, XN);
    for (k = 0; k < 7; k++) {
        static const char *const nm[7] = { "mis en service", "filtre en série sur la zone", "filtre en départ et retour",
                                           "coupures basculées", "fader au-dessus de 0 dB", "filtre sur la sirène", "retour aux effets en série" };
        l = e;
        l.mix_bypass = k == 6;
        l.mix_flt = k == 1 ? MXF_ZONE : k == 5 ? MXF_SIR : MXF_SEND;
        for (c = 0; c < 2; c++) {
            l.mix_send[c][MX_FLT] = 60;
            l.mix_send[c][MX_DLY] = 50;
            l.mix_send[c][MX_ECHO] = 30;
            l.mix_send[c][MX_REV] = 40;
            l.mix_level[c] = k == 4 ? 5 : -3;
        }
        l.mix_feed[MX_FLT][MX_REV] = 1;
        if (k == 3)
            l.mix_rmute[MX_DLY] = l.mix_rmute[MX_FLT] = l.mix_mute[MX_B] = 1;
        eq_set(&xp, &l);
        mx_go(xb, NULL, 0, XN);
        v = mx_click(0, XN / 2);
        snprintf(what, sizeof what, "%s en pleine lecture : sans clic", nm[k]);
        check(v < 6e-4, what, v);
    }
    check(!xp.mx.act, "  revenu à la chaîne habituelle", 0);

    /* réglages extrêmes, changés sans cesse : toujours fini, jamais remis à zéro */
    {
        unsigned long blown = 0;
        e = mx_eq();
        mx_new(&e);
        mx_noise(xa, 1.0, 0, XN);
        mx_noise(xb, 1.0, 0, XN);
        for (ok = 1, v = 0.0, k = 0; k < 3; k++)
            for (i = 0; i < XN; i += 8 * XP) {
                long j;
                e = mx_eq();
                e.dly_fb = 110;
                e.dly_time = mx_rnd(2) ? 10 : 2000;
                e.dly_drive = 100 * mx_rnd(2);
                e.dly_mode = mx_rnd(2);
                e.echo_fb = 95;
                e.echo_time = mx_rnd(2) ? 10 : 2000;
                e.rev_time = 10;
                e.flt_res = 100;
                e.flt_freq = mx_rnd(2) ? 20 : 20000;
                e.flt_kill = mx_rnd(4) == 0;
                e.flt_gain = 12;
                e.eq_on = 1;
                e.gain = 12;
                e.lim_on = mx_rnd(2);
                e.mix_bypass = mx_rnd(6) == 0;
                e.mix_on = mx_rnd(8) != 0;
                e.mix_flt = mx_rnd(3);
                for (c = 0; c < MX_CH; c++) {
                    e.mix_level[c] = mx_rnd(3) ? 6 : -40;
                    e.mix_pre[c] = mx_rnd(2);
                    e.mix_mute[c] = mx_rnd(5) == 0;
                    for (f = 0; f < MX_FX; f++)
                        e.mix_send[c][f] = mx_rnd(4) ? 100 : 0;
                }
                for (c = 0; c < MX_FX; c++) {
                    e.mix_ret[c] = mx_rnd(4) ? 6 : -40;
                    for (f = 0; f < MX_FX; f++)
                        e.mix_feed[c][f] = mx_rnd(2);
                }
                eq_set(&xp, &e);
                xp.sir.gate = mx_rnd(2);
                mx_go(mx_rnd(4) ? xb : NULL, mx_rnd(4) ? xb : NULL, i, i + 8 * XP < XN ? i + 8 * XP : XN);
                for (j = MXS_CH; j < MXS_N; j++)
                    ok &= isfinite(xp.mx.pk[j]) != 0;
                for (j = 0; j < 2; j++)
                    ok &= isfinite(xp.lim.y[j][0]) != 0;
                blown += xp.blown;
                xp.blown = 0;
            }
        check(ok && !blown, "réglages extrêmes changés sans cesse : valeurs finies, aucune remise à zéro", (double)blown);
        xp.dly.l[0].buf[(xp.dly.l[0].w - 480) & xp.dly.l[0].mask] = NAN;   /* effet devenu instable : filet, puis reprise */
        e = mx_eq();
        e.mix_send[MX_A][MX_DLY] = 100;
        e.dly_time = 10;
        eq_set(&xp, &e);
        mx_noise(xa, 0.1, 0, XN);
        xp.dly.l[0].buf[(xp.dly.l[0].w - 600) & xp.dly.l[0].mask] = NAN;
        mx_go(NULL, NULL, 0, XN);
        check(xp.blown <= 2 && mx_rms(xo, XN / 2, XN) > 0.03, "  valeur non finie glissée dans un effet : le son reprend", (double)xp.blown);
    }

    /* réglages : bornes, lecture du fichier, relevé */
    e = mx_eq();
    e.mix_level[0] = -99; e.mix_level[1] = 99; e.mix_send[0][0] = 500; e.mix_ret[3] = 50; e.mix_flt = 7; e.mix_mute[1] = 5;
    e.mix_feed[MX_REV][MX_ECHO] = e.mix_feed[MX_ECHO][MX_ECHO] = 1;
    e.mix_feed[MX_FLT][MX_REV] = 4;
    eq_sanitize(&e, FS);
    check(e.mix_level[0] == MX_OFF_DB && e.mix_level[1] == MX_MAX_DB && e.mix_send[0][0] == 100 && e.mix_ret[3] == MX_MAX_DB
          && e.mix_flt == MXF_SEND && e.mix_mute[1] == 1 && !e.mix_feed[MX_REV][MX_ECHO] && !e.mix_feed[MX_ECHO][MX_ECHO]
          && e.mix_feed[MX_FLT][MX_REV] == 1, "bornes ; jamais d'effet vers lui-même ni en arrière", 0);
    eq_default(&e);
    check(!e.mix_on && e.mix_bypass && e.mix_send[MX_SIR][MX_ECHO] == 50 && e.mix_send[MX_SIR][MX_REV] == 30
          && e.mix_send[MX_A][MX_ECHO] == 0, "réglages par défaut : hors service, sirène vers l'écho et la réverbération", 0);
    for (ok = 1, c = 0; c < MX_CH; c++) {
        char key[32], val[8];
        static const char *const s[3] = { "LEVEL", "MUTE", "PRE" };
        for (k = 0; k < 3; k++) {
            snprintf(key, sizeof key, "MIX_%s_%s", MX_CN[c], s[k]);
            ok &= eq_parse_kv(&e, key, k ? "1" : "-3.5");
        }
        ok &= e.mix_level[c] == -3.5 && e.mix_mute[c] && e.mix_pre[c];
        for (f = 0; f < MX_FX; f++) {
            snprintf(key, sizeof key, "MIX_%s_%s", MX_CN[c], MX_FN[f]);
            snprintf(val, sizeof val, "%d", 10 * c + f + 1);
            ok &= eq_parse_kv(&e, key, val) && e.mix_send[c][f] == 10 * c + f + 1;
        }
    }
    for (f = 0; f < MX_FX; f++) {
        char key[32];
        snprintf(key, sizeof key, "MIX_%s_RET", MX_FN[f]);
        ok &= eq_parse_kv(&e, key, "-2.5") && e.mix_ret[f] == -2.5;
        snprintf(key, sizeof key, "MIX_%s_MUTE", MX_FN[f]);
        ok &= eq_parse_kv(&e, key, "1") && e.mix_rmute[f];
        for (k = f + 1; k < MX_FX; k++) {
            snprintf(key, sizeof key, "MIX_%s_%s", MX_FN[f], MX_FN[k]);
            ok &= eq_parse_kv(&e, key, "1") && e.mix_feed[f][k];
        }
    }
    ok &= eq_parse_kv(&e, "MIX_FLT_POS", "2") && e.mix_flt == MXF_SIR && eq_parse_kv(&e, "MIX_ZONE", "2")
          && e.mix_zone == 2 && eq_parse_kv(&e, "MIX_ON", "1") && e.mix_on;
    check(ok, "clés MIX_… : voies, départs, retours, routage", 0);
    check(!eq_parse_kv(&e, "MIX_", "1") && !eq_parse_kv(&e, "MIX_A", "1") && !eq_parse_kv(&e, "MIX_A_", "1")
          && !eq_parse_kv(&e, "MIX_IN_LEVEL", "1") && !eq_parse_kv(&e, "MIX_A_DB", "1"), "  clés inconnues refusées", 0);
    {
        static char js[5200];
        for (c = 0; c < MX_CH; c++) {
            e.mix_level[c] = -39.75;
            for (f = 0; f < MX_FX; f++)
                e.mix_send[c][f] = 99.99;
        }
        for (i = 0; i < EQ_NG; i++)
            e.geq[i] = -11.25;
        k = eq_json(&e, 1, 1, 1, js, sizeof js);
        check(k > 0 && k < 4600 && strstr(js, "\"mix_c_rev\":99.99") && strstr(js, "\"mix_echo_rev\":1")
              && strstr(js, "\"mix_zone\":2") && strstr(js, "\"mix_flt_pos\":2}") == NULL
              && js[k - 1] == '}', "relevé : tous les réglages du mixage, avec de la marge", k);
    }
    eq_free(&xp);
}

/* Niveaux par bande (bandmeter.h) : bonne bande, bonne valeur, son jamais touché. */
/* Plateau grave réglé très bas : gain de sa mesure (passe-bas appliqué deux fois), deux octaves sous sa fréquence, contre le
 * calcul exact. L'arrondi des coefficients en simple précision le faussait de 0,4 dB à 88,2 kHz. */
static void test_bands_low(void)
{
    static const double RATES[] = { 48000, 88200, 96000 }, F[] = { 20, 21.3, 25 };
    double worst = 0;
    int r, k, j;
    for (r = 0; r < 3; r++)
        for (k = 0; k < 3; k++) {
            const double w0 = 2 * M_PI * F[k] / 4 / RATES[r], u = tan(w0 / 2) / tan(2 * w0);
            const double want = -20 * log10((1 - u * u) * (1 - u * u) + 2 * u * u);   /* Butterworth, au carré */
            const long warm = (long)RATES[r], len = (long)(20 * RATES[r] / F[k]);     /* 1 s, puis 5 périodes */
            bm_coef_t c;
            bm_state_t s;
            double e[4] = { 0 }, ref = 1e-12, d;
            long n;
            memset(&c, 0, sizeof c);
            memset(&s, 0, sizeof s);
            bm_design(&c, 0, BM_LP, RATES[r], F[k], M_SQRT1_2);
            for (n = 0; n < warm + len; ) {
                float x[BM_BLK] = { 0 };
                const long end = n < warm ? warm : warm + len;
                const int m = end - n < BM_BLK ? (int)(end - n) : BM_BLK;
                if (n == warm)
                    memset(e, 0, sizeof e);
                for (j = 0; j < m; j++) {
                    x[j] = (float)(0.25 * sin(w0 * (double)(n + j)));
                    ref += n >= warm ? (double)x[j] * x[j] : 0.0;
                }
                bm_run4(&c, &s, x, m, e);
                n += m;
            }
            d = 10 * log10(fmax(e[0], 1e-12) / ref) - want;
            worst = fabs(d) > fabs(worst) ? d : worst;
        }
    check(fabs(worst) < 0.2, "plateau grave à 20 Hz : niveau lu, 48 à 96 kHz (écart, dB)", worst);
}

static void test_bands(void)
{
    enum { L = 48000, HALF = L / 2 };
    static int32_t a[2 * L], b[2 * L];
    static eqp_t p, q;
    static const double sine_db = -15.05;             /* sinus à 0,25 : RMS */
    char js[256];
    bandm_t m;
    eq_t e;
    int i, r, best = 0;
    double v;
    printf("\nNiveaux par bande des égaliseurs\n");
    eq_default(&e);
    e.eq_on = e.geq_on = 1;
    e.b[2].freq = 1000.0;                             /* B1 plateau 100 Hz, B2 400 Hz, B3 1 kHz, B4 plateau 8 kHz */
    for (i = 0; i < L; i++)
        a[2 * i] = a[2 * i + 1] = (int32_t)lrint(0.25 * sin(2 * M_PI * 1000.0 * i / 48000.0) * 2147483647.0);
    bm_init(&m, 48000);
    check(m.ng == EQ_NG && bm_json(&m, js, sizeof js) > 0 && !strcmp(js, "\"bands_zone\":0,\"pbands\":null,\"bands\":null"),
          "aucune zone mesurée : null dans le relevé", 0);
    bm_zone(&m, 0);
    bm_run(&m, &e, a, HALF);
    bm_clear(&m);                                     /* filtres établis */
    bm_run(&m, &e, a + 2 * HALF, HALF);
    for (i = 0; i < EQ_NG; i++)
        if (bm_db(&m, 1, i) > bm_db(&m, 1, best))
            best = i;
    v = bm_db(&m, 1, 5);
    check(best == 5 && fabs(v - sine_db) < 0.1, "sinus 1 kHz : bande 1 kHz du 10 bandes la plus forte (dBFS)", v);
    check(fmax(bm_db(&m, 1, 4), bm_db(&m, 1, 6)) < v - 10 && fmax(bm_db(&m, 1, 3), bm_db(&m, 1, 7)) < v - 25,
          "  voisines 10 dB plus bas, à deux octaves 25 dB", fmax(bm_db(&m, 1, 4), bm_db(&m, 1, 6)) - v);
    check(fabs(bm_db(&m, 0, 2) - sine_db) < 0.1, "  paramétrique : bande 3 (1 kHz) (dBFS)", bm_db(&m, 0, 2));
    check(bm_db(&m, 0, 1) < v - 10 && bm_db(&m, 0, 0) < v - 25 && bm_db(&m, 0, 3) < v - 25,
          "  bande 2 (400 Hz) 10 dB plus bas, plateaux 25 dB", bm_db(&m, 0, 1) - v);
    r = bm_json(&m, js, sizeof js);
    check(r > 0 && r < 200 && strstr(js, "\"bands_zone\":1,\"pbands\":[") && js[r - 1] == ']', "  relevé écrit (octets)", r);
    check(bm_json(&m, js, 40) < 0, "  tampon trop petit : refusé", 0);
    e.b[3].freq = 1000.0;                             /* plateau aigu à 1 kHz : passe-haut deux fois, -6 dB à sa fréquence */
    bm_run(&m, &e, a, HALF);
    bm_clear(&m);
    bm_run(&m, &e, a + 2 * HALF, HALF);
    check(fabs(bm_db(&m, 0, 3) - sine_db + 6.02) < 0.1, "fréquence d'un plateau changée : sa mesure suit (dBFS)", bm_db(&m, 0, 3));
    memset(b, 0, sizeof b);                           /* silence : le niveau s'éteint */
    bm_run(&m, &e, b, L);
    bm_clear(&m);
    bm_run(&m, &e, b, L);
    for (v = -999, i = 0; i < EQ_NG; i++)
        v = fmax(v, fmax(bm_db(&m, 1, i), bm_db(&m, 0, i % EQ_NB)));
    check(v == BM_FLOOR, "silence : toutes les bandes au plancher (dBFS)", v);
    bm_run(&m, &e, a, HALF);
    bm_zone(&m, 1);
    check(bm_db(&m, 1, 5) == BM_FLOOR && m.s[2].p1[1] == 0.0f, "changement de zone : mesure repartie de zéro", bm_db(&m, 1, 5));
    e.geq_on = 0;
    bm_run(&m, &e, a, HALF);
    check(bm_json(&m, js, sizeof js) > 0 && strstr(js, "\"bands\":null") && !strstr(js, "\"pbands\":null") && m.e[2][1] == 0.0,
          "10 bandes désactivé : pas mesuré, paramétrique oui", 0);
    bm_init(&m, 32000);
    check(m.ng == 9, "32 kHz : la bande 16 kHz n'est pas mesurable", m.ng);

    /* même son, mêmes réglages, avec et sans mesure : sortie identique au bit près, traitements en service ou non */
    for (r = 0; r < 2; r++) {
        eq_default(&e);
        if (r) {
            e.eq_on = e.geq_on = 1;
            e.b[0].gain = 5;
            e.b[2].gain = -4;
            e.geq[4] = 6;
        }
        for (i = 0; i < 2 * L; i++)
            a[i] = b[i] = rnd24() / 4;
        eq_init(&p, 48000, &e);
        eq_init(&q, 48000, &e);
        e.eq_on = e.geq_on = 1;
        bm_init(&m, 48000);
        bm_zone(&m, 0);
        for (i = 0; i < L; i += 128) {
            eq_process(&p, a + 2 * i, 128);
            eq_process(&q, b + 2 * i, 128);
            bm_run(&m, &e, b + 2 * i, 128);
        }
        check(!memcmp(a, b, sizeof a) && !memcmp(&p.st, &q.st, sizeof p.st) && m.frames >= L && bm_db(&m, 1, 5) > -60,
              r ? "égaliseurs en service : son identique au bit près, mesuré ou non" : "sans traitement : son identique au bit près, mesuré ou non",
              bm_db(&m, 1, 5));
        eq_free(&p);
        eq_free(&q);
    }
}

int main(void)
{
    static const double e1[1] = { 120.0 }, e2[2] = { 300.0, 3000.0 }, e3[3] = { 100.0, 800.0, 5000.0 };
    static const int slopes[3] = { 12, 24, 48 };
    int i;
    test_stereo_mono();
    for (i = 0; i < 3; i++) {
        test_ways(slopes[i], e1, 1);
        test_ways(slopes[i], e2, 2);
        test_ways(slopes[i], e3, 3);
    }
    test_layouts();
    test_zones();
    test_options();
    test_clip_and_fade();
    test_eq();
    test_fx();
    test_eq_match();
    test_flt2();
    test_siren();
    test_chip();
    test_synth();
    test_delay();
    test_limiter();
    test_true_peak();
    test_lim_pi2();
    test_lim_share();
    test_blown();
    test_glide();
    test_quant();
    test_latency();
    test_mix();
    test_clicks();
    test_mixer();
    test_bands();
    test_bands_low();
    printf("\n%s : %d échec(s)\n", failures ? "ÉCHEC" : "Tout est bon", failures);
    return failures ? 1 : 0;
}
