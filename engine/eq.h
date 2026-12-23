/*
 * eq.h : égaliseurs d'AudioPiRx, repris d'AudioPiTx (mêmes réglages, mêmes clés de fichier, mêmes plugins).
 *
 *   égaliseur paramétrique 4 bandes + gain de sortie   (plugin « Égaliseur paramétrique », dsp « peq »)
 *   égaliseur graphique 10 bandes, 31 Hz à 16 kHz      (plugin « Égaliseur 10 bandes », dsp « geq10 »)
 *
 * Ils traitent le son stéréo de la source choisie, avant le flux audio commun (plugins) et avant le volume et le
 * mode de sortie (dsp.h). Chacun n'est en service que si son plugin est activé (EQ_ON, GEQ_ON, écrits par la page
 * web) et hors bypass ; mise en service, bypass et réglages changent sans clic (fondu, gains et fréquences qui
 * glissent). Hors service, le son les traverse sans calcul : la sortie reste identique au bit près.
 *
 * Fichier de réglage (KEY=VALUE, /etc/default/audiopirx-eq ; en cours : /run/audiopirx-web/eq) :
 *   EQ_ON EQ_BYPASS EQ_GAIN  EQ_Bn_SHELF EQ_Bn_GAIN EQ_Bn_FREQ EQ_Bn_Q EQ_Bn_KILL EQ_Bn_BYPASS (n = 1 à 4)
 *   GEQ_ON GEQ_BYPASS GEQ_1 … GEQ_10
 *   FLT_ON FLT_BYPASS FLT_TYPE FLT_SLOPE FLT_FREQ FLT_RES FLT_GAIN                       (plugin « Filtre résonant »)
 *   FX_ON FX_BYPASS ECHO_LEVEL ECHO_TIME ECHO_FB ECHO_TONE ECHO_PING
 *   REV_LEVEL REV_SIZE REV_TIME REV_DAMP REV_PRE                              (plugin « Écho et réverbération »)
 *
 * Calcul par blocs (au plus EQ_BLK trames) et par étages : chaque filtre passe sur toute une tranche, son état
 * reste dans les registres. Une bande à 0 dB (filtre neutre) dont l'état s'est éteint n'est plus calculée ; quand
 * plus rien ne modifie le son, il traverse sans calcul et reste identique au bit près.
 */
#ifndef EQ_H
#define EQ_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp.h"
#include "mix.h"

#define EQ_NB      4
#define EQ_NG      10
#define EQ_GEQ_Q   1.41            /* une octave de large */
#define EQ_KILL_DB (-40.0)
#define EQ_SUB     32              /* trames entre deux calculs des coefficients pendant un glissement */
#define EQ_BLK     256             /* trames traitées d'un bloc */

typedef struct {
    int    shelf, kill, byp;
    double gain, freq, q;
} eq_band_t;

typedef struct {
    int       eq_on, bypass;
    double    gain;
    eq_band_t b[EQ_NB];
    int       geq_on, geq_bypass;
    double    geq[EQ_NG];
    int       flt_on, flt_bypass, flt_type, flt_slope;     /* filtre résonant : FLT_LP, FLT_HP, FLT_BP ; 12 / 24 dB */
    double    flt_freq, flt_res, flt_gain;                 /* Hz, 0 à 100 %, dB */
    int       fx_on, fx_bypass, echo_ping;                 /* écho et réverbération */
    double    echo_level, echo_time, echo_fb, echo_tone;   /* %, ms, %, Hz */
    double    rev_level, rev_size, rev_time, rev_damp, rev_pre;   /* %, %, s, %, ms */
} eq_t;

#include "fx.h"


static const double EQ_GEQ_F[EQ_NG] = { 31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
static const struct { double fmin, fmax, f, q; int can_shelf, shelf; } EQ_LIM[EQ_NB] = {
    { 20, 2000, 100.0, 0.71, 1, 1 }, { 40, 8000, 400.0, 1.0, 0, 0 },
    { 200, 16000, 2500.0, 1.0, 0, 0 }, { 1000, 20000, 8000.0, 0.71, 1, 1 }
};

enum { EQ_LOWSHELF, EQ_PEAK, EQ_HIGHSHELF };

static inline void eq_default(eq_t *e)
{
    int i;
    memset(e, 0, sizeof *e);
    for (i = 0; i < EQ_NB; i++) {
        e->b[i].shelf = EQ_LIM[i].shelf;
        e->b[i].freq = EQ_LIM[i].f;
        e->b[i].q = EQ_LIM[i].q;
    }
    e->flt_bypass = 1;
    e->flt_freq = 1000.0;
    e->flt_res = 25.0;
    e->fx_bypass = 1;
    e->echo_level = 20.0;
    e->echo_time = 350.0;
    e->echo_fb = 30.0;
    e->echo_tone = 6000.0;
    e->rev_level = 25.0;
    e->rev_size = 60.0;
    e->rev_time = 2.0;
    e->rev_damp = 40.0;
    e->rev_pre = 20.0;
}

static inline void eq_sanitize(eq_t *e, double fs)
{
    int i;
    e->eq_on = !!e->eq_on;
    e->bypass = !!e->bypass;
    e->gain = dsp_clamp(e->gain, -24.0, 12.0);
    for (i = 0; i < EQ_NB; i++) {
        eq_band_t *b = &e->b[i];
        b->shelf = EQ_LIM[i].can_shelf ? !!b->shelf : 0;
        b->kill = !!b->kill;
        b->byp = !!b->byp;
        b->gain = dsp_clamp(b->gain, -12.0, 12.0);
        b->freq = dsp_clamp(b->freq, EQ_LIM[i].fmin, fmin(EQ_LIM[i].fmax, fs * 0.45));
        b->q = dsp_clamp(b->q, 0.3, b->shelf ? 2.0 : 5.0);
    }
    e->geq_on = !!e->geq_on;
    e->geq_bypass = !!e->geq_bypass;
    for (i = 0; i < EQ_NG; i++)
        e->geq[i] = dsp_clamp(e->geq[i], -12.0, 12.0);
    e->flt_on = !!e->flt_on;
    e->flt_bypass = !!e->flt_bypass;
    e->flt_type = e->flt_type == FLT_HP || e->flt_type == FLT_BP ? e->flt_type : FLT_LP;
    e->flt_slope = !!e->flt_slope;
    e->flt_freq = dsp_clamp(e->flt_freq, 20.0, fmin(20000.0, fs * 0.45));
    e->flt_res = dsp_clamp(e->flt_res, 0.0, 100.0);
    e->flt_gain = dsp_clamp(e->flt_gain, -24.0, 12.0);
    e->fx_on = !!e->fx_on;
    e->fx_bypass = !!e->fx_bypass;
    e->echo_ping = !!e->echo_ping;
    e->echo_level = dsp_clamp(e->echo_level, 0.0, 100.0);
    e->echo_time = dsp_clamp(e->echo_time, ECHO_MIN_MS, ECHO_MAX_MS);
    e->echo_fb = dsp_clamp(e->echo_fb, 0.0, 95.0);
    e->echo_tone = dsp_clamp(e->echo_tone, 500.0, fmin(20000.0, fs * 0.45));
    e->rev_level = dsp_clamp(e->rev_level, 0.0, 100.0);
    e->rev_size = dsp_clamp(e->rev_size, 0.0, 100.0);
    e->rev_time = dsp_clamp(e->rev_time, 0.2, 10.0);
    e->rev_damp = dsp_clamp(e->rev_damp, 0.0, 100.0);
    e->rev_pre = dsp_clamp(e->rev_pre, 0.0, REV_PRE_MAX);
}

/* Une ligne KEY=VALUE du fichier de réglage ; 1 si la clé est connue. */
static inline int eq_parse_kv(eq_t *e, const char *k, const char *v)
{
    double x = atof(v);
    int n;
    if (!strcmp(k, "EQ_ON")) e->eq_on = (int)x;
    else if (!strcmp(k, "EQ_BYPASS")) e->bypass = (int)x;
    else if (!strcmp(k, "EQ_GAIN")) e->gain = x;
    else if (!strcmp(k, "GEQ_ON")) e->geq_on = (int)x;
    else if (!strcmp(k, "GEQ_BYPASS")) e->geq_bypass = (int)x;
    else if (!strcmp(k, "FLT_ON")) e->flt_on = (int)x;
    else if (!strcmp(k, "FLT_BYPASS")) e->flt_bypass = (int)x;
    else if (!strcmp(k, "FLT_TYPE")) e->flt_type = (int)lrint(x);
    else if (!strcmp(k, "FLT_SLOPE")) e->flt_slope = (int)x;
    else if (!strcmp(k, "FLT_FREQ")) e->flt_freq = x;
    else if (!strcmp(k, "FLT_RES")) e->flt_res = x;
    else if (!strcmp(k, "FLT_GAIN")) e->flt_gain = x;
    else if (!strcmp(k, "FX_ON")) e->fx_on = (int)x;
    else if (!strcmp(k, "FX_BYPASS")) e->fx_bypass = (int)x;
    else if (!strcmp(k, "ECHO_LEVEL")) e->echo_level = x;
    else if (!strcmp(k, "ECHO_TIME")) e->echo_time = x;
    else if (!strcmp(k, "ECHO_FB")) e->echo_fb = x;
    else if (!strcmp(k, "ECHO_TONE")) e->echo_tone = x;
    else if (!strcmp(k, "ECHO_PING")) e->echo_ping = (int)x;
    else if (!strcmp(k, "REV_LEVEL")) e->rev_level = x;
    else if (!strcmp(k, "REV_SIZE")) e->rev_size = x;
    else if (!strcmp(k, "REV_TIME")) e->rev_time = x;
    else if (!strcmp(k, "REV_DAMP")) e->rev_damp = x;
    else if (!strcmp(k, "REV_PRE")) e->rev_pre = x;
    else if (sscanf(k, "GEQ_%d", &n) == 1 && n >= 1 && n <= EQ_NG) e->geq[n - 1] = x;
    else if (sscanf(k, "EQ_B%d_", &n) == 1 && n >= 1 && n <= EQ_NB) {
        eq_band_t *b = &e->b[n - 1];
        const char *f = k + 6;
        if (!strcmp(f, "SHELF")) b->shelf = (int)x;
        else if (!strcmp(f, "GAIN")) b->gain = x;
        else if (!strcmp(f, "FREQ")) b->freq = x;
        else if (!strcmp(f, "Q")) b->q = x;
        else if (!strcmp(f, "KILL")) b->kill = (int)x;
        else if (!strcmp(f, "BYPASS")) b->byp = (int)x;
        else return 0;
    } else
        return 0;
    return 1;
}

/* Filtres du « Audio EQ Cookbook » (R. Bristow-Johnson) ; plateaux réglés par Q (0,71 = pente S 1). */
static inline dsp_coef_t eq_design(int type, double fs, double f, double db, double q)
{
    double A = pow(10.0, db / 40.0), w = 2.0 * M_PI * f / fs, c = cos(w), s = sin(w);
    double b0, b1, b2, a0, a1, a2, al = s / (2.0 * q), sa = 2.0 * sqrt(A) * al;
    if (type == EQ_PEAK) {
        b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A;
        a0 = 1 + al / A; a1 = -2 * c; a2 = 1 - al / A;
    } else if (type == EQ_LOWSHELF) {
        b0 = A * ((A + 1) - (A - 1) * c + sa);
        b1 = 2 * A * ((A - 1) - (A + 1) * c);
        b2 = A * ((A + 1) - (A - 1) * c - sa);
        a0 = (A + 1) + (A - 1) * c + sa;
        a1 = -2 * ((A - 1) + (A + 1) * c);
        a2 = (A + 1) + (A - 1) * c - sa;
    } else {
        b0 = A * ((A + 1) + (A - 1) * c + sa);
        b1 = -2 * A * ((A - 1) + (A + 1) * c);
        b2 = A * ((A + 1) + (A - 1) * c - sa);
        a0 = (A + 1) - (A - 1) * c + sa;
        a1 = 2 * ((A - 1) - (A + 1) * c);
        a2 = (A + 1) - (A - 1) * c - sa;
    }
    return (dsp_coef_t){ b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
}

typedef struct {
    double     fs;
    eq_t       tgt;                       /* réglage demandé */
    double     gain[EQ_NB], freq[EQ_NB], q[EQ_NB], geq[EQ_NG];   /* valeurs en cours (glissement) */
    dsp_coef_t c[EQ_NB], gc[EQ_NG];
    dsp_bq_t   st[2][EQ_NB], gst[2][EQ_NG];
    double     mix, gmix;                 /* 0 : hors service ou bypass ; 1 : en service */
    double     out_db, out_lin;
    /* filtre résonant */
    svs_t      fst[2][2];                 /* état [voie][étage] */
    svf_t      fc[2];
    double     fmix, ffreq, fres, fgain, fgain_lin;   /* fondu (0 : bypass), réglages appliqués (lissés) */
    int        ftype, fslope, fdirty;
    fx_t       fx;                        /* écho et réverbération */
} eqp_t;

static inline double eq_band_target(const eq_band_t *b) { return b->byp ? 0.0 : b->kill ? EQ_KILL_DB : b->gain; }

static inline void eq_redesign(eqp_t *p, int i)
{
    const eq_band_t *b = &p->tgt.b[i];
    p->c[i] = eq_design(!b->shelf ? EQ_PEAK : i == 0 ? EQ_LOWSHELF : EQ_HIGHSHELF, p->fs, p->freq[i], p->gain[i], p->q[i]);
}

/* Réserve aussi les lignes de l'écho et de la réverbération (eq_free les rend). */
static inline void eq_init(eqp_t *p, double fs, const eq_t *e0)
{
    int i;
    memset(p, 0, sizeof *p);
    p->fs = fs;
    p->tgt = *e0;
    eq_sanitize(&p->tgt, fs);
    for (i = 0; i < EQ_NB; i++) {
        p->gain[i] = eq_band_target(&p->tgt.b[i]);
        p->freq[i] = p->tgt.b[i].freq;
        p->q[i] = p->tgt.b[i].q;
        eq_redesign(p, i);
    }
    for (i = 0; i < EQ_NG; i++) {
        p->geq[i] = p->tgt.geq[i];
        p->gc[i] = eq_design(EQ_PEAK, fs, fmin(EQ_GEQ_F[i], fs * 0.45), p->geq[i], EQ_GEQ_Q);
    }
    p->mix = p->tgt.eq_on && !p->tgt.bypass;
    p->gmix = p->tgt.geq_on && !p->tgt.geq_bypass;
    p->out_db = p->tgt.gain;
    p->out_lin = pow(10.0, p->out_db / 20.0);
    p->fdirty = 1;                                   /* filtre : réglages pris au premier fondu d'entrée */
    fx_alloc(&p->fx, fs);
}

static inline void eq_free(eqp_t *p) { fx_free(&p->fx); }

static inline void eq_set(eqp_t *p, const eq_t *e)
{
    int i;
    int on = p->tgt.eq_on && !p->tgt.bypass, gon = p->tgt.geq_on && !p->tgt.geq_bypass;
    p->tgt = *e;
    eq_sanitize(&p->tgt, p->fs);
    for (i = 0; i < EQ_NB; i++)                    /* changement de forme : nouveau filtre tout de suite */
        eq_redesign(p, i);
    if (!on && p->mix == 0.0)
        memset(p->st, 0, sizeof p->st);
    if (!gon && p->gmix == 0.0)
        memset(p->gst, 0, sizeof p->gst);
}

/* Rapproche v de t : en dB, pas de 0,25 dB ; en fréquence ou en Q, 5 % (logarithmique). 1 si v a bougé. */
static inline int eq_glide_lin(double *v, double t, double step)
{
    if (*v == t) return 0;
    *v = fabs(t - *v) <= step ? t : *v + (t > *v ? step : -step);
    return 1;
}

static inline int eq_glide_log(double *v, double t)
{
    double r;
    if (*v == t) return 0;
    r = t / *v;
    *v = (r > 0.95 && r < 1.0526) ? t : *v * (r > 1.0 ? 1.05 : 1 / 1.05);
    return 1;
}

static inline int eq_flt_want(const eq_t *t) { return t->flt_on && !t->flt_bypass; }

static inline int eq_active(const eqp_t *p)
{
    return p->mix > 0.0 || p->gmix > 0.0 || p->fmix > 0.0 || (p->tgt.eq_on && !p->tgt.bypass) ||
           (p->tgt.geq_on && !p->tgt.geq_bypass) || eq_flt_want(&p->tgt) || fx_active(&p->fx, &p->tgt);
}

/* Biquad sur une tranche, en place : état dans les registres. */
static inline void eq_bq_run(const dsp_coef_t *c, dsp_bq_t *s, double *x, int n)
{
    const double b0 = c->b0, b1 = c->b1, b2 = c->b2, a1 = c->a1, a2 = c->a2;
    double z1 = s->z1, z2 = s->z2;
    int i;
    for (i = 0; i < n; i++) {
        const double u = x[i], y = b0 * u + z1;
        z1 = b1 * u - a1 * y + z2;
        z2 = b2 * u - a2 * y;
        x[i] = y;
    }
    s->z1 = z1;
    s->z2 = z2;
}

/* Bande neutre (0 dB, visée 0 dB) dont l'état s'est éteint : elle n'est plus calculée (un filtre à 0 dB laisse le
 * son tel quel). Un reste d'état sous 1e-12 (-240 dB) est effacé. */
static inline int eq_flat(dsp_bq_t *l, dsp_bq_t *r, double gain, double tgt)
{
    if (gain != 0.0 || tgt != 0.0)
        return 0;
    if (fabs(l->z1) + fabs(l->z2) + fabs(r->z1) + fabs(r->z2) > 1e-12)
        return 0;
    l->z1 = l->z2 = r->z1 = r->z2 = 0.0;
    return 1;
}

/* Un égaliseur (bandes c, état st, fondu *mix vers mt) sur une tranche de y ; 1 s'il a modifié le son. */
static inline int eq_stage(double y[2][EQ_BLK], int s0, int len, const dsp_coef_t *c, dsp_bq_t *stl, dsp_bq_t *str,
                           const int *act, int na, double out_lin, double *mix, double mt, double mstep)
{
    double w[EQ_SUB], mv[EQ_SUB];
    int i, k, ch, full;
    for (i = 0; i < len; i++) {
        eq_glide_lin(mix, mt, mstep);
        mv[i] = *mix;
    }
    if (!na && out_lin == 1.0)
        return 0;
    full = mv[0] == 1.0 && mv[len - 1] == 1.0;
    for (ch = 0; ch < 2; ch++) {
        double *v = y[ch] + s0;
        memcpy(w, v, (size_t)len * sizeof(double));
        for (k = 0; k < na; k++)
            eq_bq_run(&c[act[k]], (ch ? str : stl) + act[k], w, len);
        if (full)
            for (i = 0; i < len; i++)
                v[i] = w[i] * out_lin;
        else
            for (i = 0; i < len; i++)
                v[i] += (w[i] * out_lin - v[i]) * mv[i];
    }
    return 1;
}

/* Filtre résonant sur n trames de y : fondu de 20 ms avec le son qui lui arrive (bypass) ; type ou pente changés,
 * il repasse par le bypass, change, puis revient. 1 s'il a modifié le son. */
static inline int eq_filter(eqp_t *p, double y[2][EQ_BLK], int n)
{
    const eq_t *t = &p->tgt;
    const double ks = 1.0 - exp(-FLT_SUB / (0.010 * p->fs)), st = n / (0.020 * p->fs);
    double x[2][EQ_BLK], f0 = p->fmix, f1;
    int want = eq_flt_want(t), retype = p->ftype != t->flt_type || p->fslope != t->flt_slope, s0, i, ch;

    if (f0 == 0.0) {                                 /* hors service : réglages suivis sans lissage, état à zéro */
        p->ftype = t->flt_type;
        p->fslope = t->flt_slope;
        p->ffreq = t->flt_freq;
        p->fres = t->flt_res;
        p->fgain = t->flt_gain;
        p->fgain_lin = pow(10.0, p->fgain / 20.0);
        memset(p->fst, 0, sizeof p->fst);
        p->fdirty = 1;
        retype = 0;
    }
    f1 = want && !retype ? fmin(1.0, f0 + st) : fmax(0.0, f0 - st);
    p->fmix = f1;
    if (f0 == 0.0 && f1 == 0.0)
        return 0;
    for (ch = 0; ch < 2; ch++)
        memcpy(x[ch], y[ch], (size_t)n * sizeof(double));
    for (s0 = 0; s0 < n; s0 += FLT_SUB) {
        int len = n - s0 < FLT_SUB ? n - s0 : FLT_SUB;
        double gl0 = p->fgain_lin, gl1;
        if (fx_approach_log(&p->ffreq, t->flt_freq, ks) | fx_approach(&p->fres, t->flt_res, ks, 0.01))
            p->fdirty = 1;
        if (fx_approach(&p->fgain, t->flt_gain, ks, 0.005))
            p->fgain_lin = pow(10.0, p->fgain / 20.0);
        gl1 = p->fgain_lin;
        if (p->fdirty) {
            double q[2];
            flt_q(p->ftype, p->fslope, p->fres, q);
            p->fc[0] = svf_coef(p->fs, p->ffreq, q[0]);
            p->fc[1] = svf_coef(p->fs, p->ffreq, q[1]);
            p->fdirty = 0;
        }
        svf_block2(&p->fc[0], p->ftype, &p->fst[0][0], &p->fst[1][0], x[0] + s0, x[1] + s0, len);
        if (p->fslope)
            svf_block2(&p->fc[1], p->ftype, &p->fst[0][1], &p->fst[1][1], x[0] + s0, x[1] + s0, len);
        if (gl0 == gl1 && f0 == 1.0 && f1 == 1.0)    /* cas courant : réglage stable, filtre en service */
            for (ch = 0; ch < 2; ch++)
                for (i = s0; i < s0 + len; i++)
                    y[ch][i] = x[ch][i] * gl1;
        else
            for (ch = 0; ch < 2; ch++)
                for (i = s0; i < s0 + len; i++) {
                    double g = gl0 + (gl1 - gl0) * (i - s0 + 1.0) / len, mx = f0 + (f1 - f0) * (i + 1.0) / n;
                    y[ch][i] += (x[ch][i] * g - y[ch][i]) * mx;
                }
    }
    return 1;
}

/* États de tous les filtres sous 1e-15 (-300 dB) : mis à zéro, 1. */
static inline int eq_states_quiet(eqp_t *p)
{
    const double *v[3] = { &p->st[0][0].z1, &p->gst[0][0].z1, &p->fst[0][0].s1 };
    const int nv[3] = { (int)(sizeof p->st / sizeof(double)), (int)(sizeof p->gst / sizeof(double)), (int)(sizeof p->fst / sizeof(double)) };
    int k, i;
    for (k = 0; k < 3; k++)
        for (i = 0; i < nv[k]; i++)
            if (fabs(v[k][i]) > 1e-15)
                return 0;
    memset(p->st, 0, sizeof p->st);
    memset(p->gst, 0, sizeof p->gst);
    memset(p->fst, 0, sizeof p->fst);
    return 1;
}

/* Au plus EQ_BLK trames : égaliseurs par tranches de EQ_SUB trames, filtre, écho, réverbération. Silence qui arrive
 * (trames nulles), filtres éteints et effets sans traîne : rien n'est calculé, le silence reste exact. */
static inline int eq_block(eqp_t *p, int32_t *buf, int n)
{
    const double s = 1.0 / 2147483648.0, mstep = 1.0 / (0.02 * p->fs);
    const double mt = p->tgt.eq_on && !p->tgt.bypass, gmt = p->tgt.geq_on && !p->tgt.geq_bypass;
    double y[2][EQ_BLK];
    int i, j, s0, mod = 0, silent = 1;

    for (i = 0; i < 2 * n; i++)
        if (buf[i]) {
            silent = 0;
            break;
        }
    if (silent && !fx_running(&p->fx) && eq_states_quiet(p)) {
        p->fx.esil = fx_send(&p->tgt, p->tgt.echo_level) > 0.0;   /* au premier son : envoi en place */
        p->fx.rsil = fx_send(&p->tgt, p->tgt.rev_level) > 0.0;
        return 0;
    }
    for (i = 0; i < n; i++) {
        y[0][i] = buf[2 * i] * s;
        y[1][i] = buf[2 * i + 1] * s;
    }
    for (s0 = 0; s0 < n; s0 += EQ_SUB) {
        const int len = n - s0 < EQ_SUB ? n - s0 : EQ_SUB;
        int act[EQ_NG], na = 0;
        if (p->mix > 0.0 || mt > 0.0) {              /* paramétrique : réglages qui glissent, bandes calculées */
            for (j = 0; j < EQ_NB; j++) {
                const double bt = eq_band_target(&p->tgt.b[j]);
                int mv = eq_glide_lin(&p->gain[j], bt, 0.25);
                mv |= eq_glide_log(&p->freq[j], p->tgt.b[j].freq);
                mv |= eq_glide_log(&p->q[j], p->tgt.b[j].q);
                if (mv)
                    eq_redesign(p, j);
                if (!eq_flat(&p->st[0][j], &p->st[1][j], p->gain[j], bt))
                    act[na++] = j;
            }
            if (eq_glide_lin(&p->out_db, p->tgt.gain, 0.25))
                p->out_lin = pow(10.0, p->out_db / 20.0);
            mod |= eq_stage(y, s0, len, p->c, p->st[0], p->st[1], act, na, p->out_lin, &p->mix, mt, mstep);
            if (p->mix == 0.0 && mt == 0.0)
                memset(p->st, 0, sizeof p->st);
        }
        if (p->gmix > 0.0 || gmt > 0.0) {            /* 10 bandes */
            na = 0;
            for (j = 0; j < EQ_NG; j++) {
                if (eq_glide_lin(&p->geq[j], p->tgt.geq[j], 0.25))
                    p->gc[j] = eq_design(EQ_PEAK, p->fs, fmin(EQ_GEQ_F[j], p->fs * 0.45), p->geq[j], EQ_GEQ_Q);
                if (!eq_flat(&p->gst[0][j], &p->gst[1][j], p->geq[j], p->tgt.geq[j]))
                    act[na++] = j;
            }
            mod |= eq_stage(y, s0, len, p->gc, p->gst[0], p->gst[1], act, na, 1.0, &p->gmix, gmt, mstep);
            if (p->gmix == 0.0 && gmt == 0.0)
                memset(p->gst, 0, sizeof p->gst);
        }
    }
    mod |= eq_filter(p, y, n);
    if (fx_active(&p->fx, &p->tgt)) {
        mod |= echo_block(&p->fx, &p->tgt, p->fs, y[0], y[1], n, silent);
        mod |= rev_block(&p->fx, &p->tgt, p->fs, y[0], y[1], n, silent);
    }
    if (!mod)
        return 0;
    for (i = 0; i < n; i++) {                        /* saturation douce au-dessus de -1 dBFS (mix.h) */
        buf[2 * i] = mix_sat(y[0][i] * 2147483648.0);
        buf[2 * i + 1] = mix_sat(y[1][i] * 2147483648.0);
    }
    return 1;
}

/* n trames stéréo en place. Renvoie 1 si le son a été modifié (pour le voyant BitPerfect). */
static inline int eq_process(eqp_t *p, int32_t *buf, int n)
{
    int done, mod = 0;
    if (!eq_active(p))
        return 0;
    for (done = 0; done < n; done += EQ_BLK)
        mod |= eq_block(p, buf + 2 * done, n - done < EQ_BLK ? n - done : EQ_BLK);
    return mod;
}

/* Réglages en JSON pour le relevé des niveaux (champ « eq », lu par les plugins : ap.eq()). */
static inline int eq_json(const eq_t *e, char *out, size_t len)
{
    size_t el;
    int i, r;
    r = snprintf(out, len, "{\"eq_on\":%d,\"bypass\":%d,\"gain\":%.2f", e->eq_on, e->bypass, e->gain);
    if (r < 0 || (size_t)r >= len) return -1;
    el = (size_t)r;
    for (i = 0; i < EQ_NB; i++) {
        const eq_band_t *b = &e->b[i];
        r = snprintf(out + el, len - el, ",\"b%d_gain\":%.2f,\"b%d_freq\":%.1f,\"b%d_q\":%.3f,\"b%d_kill\":%d,\"b%d_byp\":%d",
                     i + 1, b->gain, i + 1, b->freq, i + 1, b->q, i + 1, b->kill, i + 1, b->byp);
        if (r < 0 || (el += (size_t)r) >= len) return -1;
        if (EQ_LIM[i].can_shelf) {
            r = snprintf(out + el, len - el, ",\"b%d_shelf\":%d", i + 1, b->shelf);
            if (r < 0 || (el += (size_t)r) >= len) return -1;
        }
    }
    r = snprintf(out + el, len - el, ",\"geq_on\":%d,\"geq_bypass\":%d", e->geq_on, e->geq_bypass);
    if (r < 0 || (el += (size_t)r) >= len) return -1;
    for (i = 0; i < EQ_NG; i++) {
        r = snprintf(out + el, len - el, ",\"geq_%d\":%.2f", i + 1, e->geq[i]);
        if (r < 0 || (el += (size_t)r) >= len) return -1;
    }
    r = snprintf(out + el, len - el, ",\"flt_on\":%d,\"flt_bypass\":%d,\"flt_type\":%d,\"flt_slope\":%d,\"flt_freq\":%.1f,"
                 "\"flt_res\":%.1f,\"flt_gain\":%.2f,\"fx_on\":%d,\"fx_bypass\":%d,\"echo_level\":%.1f,\"echo_time\":%.1f,"
                 "\"echo_fb\":%.1f,\"echo_tone\":%.0f,\"echo_ping\":%d,\"rev_level\":%.1f,\"rev_size\":%.1f,"
                 "\"rev_time\":%.2f,\"rev_damp\":%.1f,\"rev_pre\":%.1f",
                 e->flt_on, e->flt_bypass, e->flt_type, e->flt_slope, e->flt_freq, e->flt_res, e->flt_gain, e->fx_on,
                 e->fx_bypass, e->echo_level, e->echo_time, e->echo_fb, e->echo_tone, e->echo_ping, e->rev_level,
                 e->rev_size, e->rev_time, e->rev_damp, e->rev_pre);
    if (r < 0 || (el += (size_t)r) >= len) return -1;
    if (el + 2 > len) return -1;
    out[el++] = '}';
    out[el] = 0;
    return (int)el;
}

#endif
