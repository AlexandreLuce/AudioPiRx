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
 */
#ifndef EQ_H
#define EQ_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp.h"

#define EQ_NB      4
#define EQ_NG      10
#define EQ_GEQ_Q   1.41            /* une octave de large */
#define EQ_KILL_DB (-40.0)
#define EQ_SUB     32              /* trames entre deux calculs des coefficients pendant un glissement */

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
} eq_t;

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
    int        sub;
} eqp_t;

static inline double eq_band_target(const eq_band_t *b) { return b->byp ? 0.0 : b->kill ? EQ_KILL_DB : b->gain; }

static inline void eq_redesign(eqp_t *p, int i)
{
    const eq_band_t *b = &p->tgt.b[i];
    p->c[i] = eq_design(!b->shelf ? EQ_PEAK : i == 0 ? EQ_LOWSHELF : EQ_HIGHSHELF, p->fs, p->freq[i], p->gain[i], p->q[i]);
}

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
}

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

static inline int eq_active(const eqp_t *p)
{
    return p->mix > 0.0 || p->gmix > 0.0 || (p->tgt.eq_on && !p->tgt.bypass) || (p->tgt.geq_on && !p->tgt.geq_bypass);
}

/* n trames stéréo en place. Renvoie 1 si le son a été modifié (pour le voyant BitPerfect). */
static inline int eq_process(eqp_t *p, int32_t *buf, int n)
{
    const double s = 1.0 / 2147483648.0, mstep = 1.0 / (0.02 * p->fs);   /* fondu de 20 ms */
    double mt, gmt;
    int i, j, ch;

    if (!eq_active(p))
        return 0;
    mt = p->tgt.eq_on && !p->tgt.bypass;
    gmt = p->tgt.geq_on && !p->tgt.geq_bypass;
    for (i = 0; i < n; i++) {
        if (p->sub-- <= 0) {                         /* glissement des réglages, toutes les EQ_SUB trames */
            p->sub = EQ_SUB;
            for (j = 0; j < EQ_NB; j++) {
                int mv = eq_glide_lin(&p->gain[j], eq_band_target(&p->tgt.b[j]), 0.25);
                mv |= eq_glide_log(&p->freq[j], p->tgt.b[j].freq);
                mv |= eq_glide_log(&p->q[j], p->tgt.b[j].q);
                if (mv)
                    eq_redesign(p, j);
            }
            for (j = 0; j < EQ_NG; j++)
                if (eq_glide_lin(&p->geq[j], p->tgt.geq[j], 0.25))
                    p->gc[j] = eq_design(EQ_PEAK, p->fs, fmin(EQ_GEQ_F[j], p->fs * 0.45), p->geq[j], EQ_GEQ_Q);
            if (eq_glide_lin(&p->out_db, p->tgt.gain, 0.25))
                p->out_lin = pow(10.0, p->out_db / 20.0);
        }
        eq_glide_lin(&p->mix, mt, mstep);
        eq_glide_lin(&p->gmix, gmt, mstep);
        for (ch = 0; ch < 2; ch++) {
            double x = buf[2 * i + ch] * s, y = x;
            if (p->mix > 0.0) {
                double w = y;
                for (j = 0; j < EQ_NB; j++)
                    w = dsp_biquad(&p->c[j], &p->st[ch][j], w);
                w *= p->out_lin;
                y = y + (w - y) * p->mix;
            }
            if (p->gmix > 0.0) {
                double w = y;
                for (j = 0; j < EQ_NG; j++)
                    w = dsp_biquad(&p->gc[j], &p->gst[ch][j], w);
                y = y + (w - y) * p->gmix;
            }
            y *= 2147483648.0;
            buf[2 * i + ch] = y >= 2147483647.0 ? INT32_MAX : y <= -2147483648.0 ? INT32_MIN : (int32_t)lrint(y);
        }
    }
    if (p->mix == 0.0 && mt == 0.0)
        memset(p->st, 0, sizeof p->st);
    if (p->gmix == 0.0 && gmt == 0.0)
        memset(p->gst, 0, sizeof p->gst);
    return 1;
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
    if (el + 2 > len) return -1;
    out[el++] = '}';
    out[el] = 0;
    return (int)el;
}

#endif
