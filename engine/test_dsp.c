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
 * - mélange des sources A, B, C d'une zone et correcteur graves / médiums / aigus de chacune ;
 * - latence (reserve.h) : VBAN direct simulé (paquets de 256 trames, gigue, horloges à ±300 ppm) : réserve tenue à
 *   10 ms sans manque ; à-coups du réseau : la réserve grandit, puis redescend au minimum.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp.h"
#include "eq.h"
#include "mix.h"
#include "reserve.h"

#define FS 48000.0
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
    for (i = 24000 + 4800 - 2; i < 24000 + 4800 + 200; i++)
        sum += buf[2 * i] / 268435456.0;
    check(fabs(sum - 0.5) < 0.01, "écho : retour à 100 ms, moitié du son", sum);
    check(buf[2 * 24000] == 1 << 28, "écho : son direct inchangé", buf[2 * 24000]);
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
    for (i = 24001; i < L; i++) {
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

/* ------------------------------------------------------------------ Latence (reserve.h) */

typedef struct { long under; unsigned long corr; double avg_ms, max_dev_ms; long res_max, res_end; } simres_t;

/* VBAN direct simulé, même logique que src_take : paquets de 256 trames émis à FS (1 + ppm), arrivant avec une gigue
 * de 0 à jit_ms ; à-coups de spike_ms toutes les 10 s pendant les spike_s premières secondes ; DAC à FS, périodes
 * de 128 trames. Statistiques après 5 s. */
static simres_t sim_vban(double ppm, double jit_ms, double spike_ms, double spike_s, double secs)
{
    const long P = 128, PK = 256, band = (long)(FS / 1000);
    const double alpha = P / (0.25 * FS);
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
            int c = skew_step(&k, av - P, target, band, alpha, tms);
            long want = P + c;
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

static void test_latency(void)
{
    static int32_t src[2 * 257], dst[2 * 256];
    double drift[3] = { 300.0, -300.0, 0.0 };
    simres_t o;
    int i, ok, c, jumps;
    double dmax_in, dmax_out;
    char what[96];

    for (c = -1; c <= 1; c += 2) {                        /* compteur : une seule marche de 0 ou 2, bouts gardés */
        for (i = 0; i < 257; i++)
            src[2 * i] = i * 256, src[2 * i + 1] = -i * 256;
        skew_copy(dst, src, 256, c);
        for (i = 1, jumps = 0, ok = dst[0] == 0 && dst[510] == (255 + c) * 256; i < 256; i++) {
            int d = (dst[2 * i] - dst[2 * i - 2]) / 256;
            jumps += d != 1;
            ok &= (d == 1 || d == 1 + c) && dst[2 * i + 1] == -dst[2 * i] && dst[2 * i] % 256 == 0;
        }
        snprintf(what, sizeof what, "rattrapage d'horloge (%+d) : réparti, une seule marche, grille 24 bits", c);
        check(ok && jumps == 1, what, jumps);
    }
    for (c = -1; c <= 1; c += 2) {                        /* sinus 10 kHz : pas de pas plus grand que ceux du son */
        for (i = 0; i < 257; i++)
            src[2 * i] = src[2 * i + 1] = (int32_t)lrint(sin(2 * M_PI * 10000.0 * i / FS) * 0.5 * 2147483647.0 / 256) * 256;
        skew_copy(dst, src, 256, c);
        for (i = 1, dmax_in = dmax_out = 0.0; i < 256; i++) {
            dmax_in = fmax(dmax_in, fabs((double)src[2 * i] - src[2 * i - 2]));
            dmax_out = fmax(dmax_out, fabs((double)dst[2 * i] - dst[2 * i - 2]));
        }
        snprintf(what, sizeof what, "rattrapage d'horloge (%+d) sur un sinus 10 kHz : pas de marche (rapport)", c);
        check(dmax_out <= dmax_in * 1.01, what, dmax_out / dmax_in);
    }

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
    check(fabs(tone_gain(t6, 20000.0) - 9.0) < 0.6, "aigus +9 dB : près de +9 dB à 20 kHz", tone_gain(t6, 20000.0));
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
    test_latency();
    test_mix();
    printf("\n%s : %d échec(s)\n", failures ? "ÉCHEC" : "Tout est bon", failures);
    return failures ? 1 : 0;
}
