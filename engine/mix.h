/*
 * mix.h : mélange des sources d'une zone d'AudioPiRx (page Mixage).
 *
 * Chaque zone joue jusqu'à trois sources : A (auto ou imposée), B et C (ZONEz_MIX_SOURCE, ZONEz_MIX2_SOURCE, chacune
 * mise hors service par ZONEz_MIX_B_ON, ZONEz_MIX_C_ON), chacune à son niveau (ZONEz_MIX_A_DB, _B_DB, _C_DB) et avec
 * son correcteur de tonalité graves / médiums / aigus (ZONEz_A_BASS_DB, ZONEz_A_MID_DB, ZONEz_A_TREBLE_DB, de même
 * pour B et C ; ±12 dB) : plateau à 100 Hz, cloche à 1 kHz, plateau à 10 kHz.
 * Gains et correcteurs glissent vers leur valeur (constante de temps d'environ 10 ms, gain arrivé en 25 ms) : ni clic ni
 * « escalier » quand on bouge un bouton. Sans B ni C, A à 0 dB et correcteur à plat, la période n'est pas touchée : le son reste
 * identique au bit près. Plusieurs sources à plein niveau peuvent dépasser la pleine échelle : au-delà de -1 dBFS, le
 * mélange est arrondi en douceur (courbe en tangente hyperbolique) au lieu d'être écrêté net ; en dessous, rien ne change.
 *
 * Plugin « Mixage » en service (mixer.h) : un fader de plus par source, appliqué dans le mélange (mix_run_mx), et chaque
 * source rendue seule, après son niveau et son correcteur, avant ce fader, pour ses départs vers les effets.
 *
 * Fonctions pures, testées par test_dsp.c.
 */
#ifndef MIX_H
#define MIX_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "eqfit.h"

#define MIX_NS      3                                 /* sources d'une zone : A, B, C */
#define TONE_NB     3                                 /* graves, médiums, aigus */
#define TONE_MAX_DB 12.0
#define MIX_OFF_DB  (-80.0)                           /* niveau coupé */
#define MIX_PAD     8.0                               /* fader au-dessus de 0 dB : trois sources à +6 dB tiennent sans arrondi */
#define MIX_BLK     256                               /* trames traitées d'un bloc */

static const double TONE_F[TONE_NB] = { 100.0, 1000.0, 10000.0 };

typedef struct { dsp_coef_t c; dsp_bq_t s[2]; double db; } toneb_t;
typedef struct {
    double  g[MIX_NS];                                /* gains linéaires en cours */
    toneb_t t[MIX_NS][TONE_NB];                       /* correcteurs en cours */
    double  fs;
    unsigned long sat[2];                             /* échantillons du mélange au-delà de la pleine échelle (G, D) */
    /* plugin « Mixage » */
    double  f[MIX_NS];                                /* faders en cours (linéaires ; 1 : hors service) */
    int     live[MIX_NS];                             /* source rendue seule pendant cette période : elle a du son */
    double  last[MIX_NS][2];                          /* sa dernière trame, pour ne pas la couper net */
    double  pk[MIX_NS];                               /* crête de chaque source après son fader, depuis le dernier relevé */
    double  pad;                                      /* le mélange de la période est divisé par pad (1, ou MIX_PAD) */
} mixz_t;

static inline double mix_lin(double db) { return db <= MIX_OFF_DB ? 0.0 : pow(10.0, db / 20.0); }

static inline void mix_init(mixz_t *m, double fs)
{
    memset(m, 0, sizeof *m);
    m->g[0] = m->f[0] = m->f[1] = m->f[2] = m->pad = 1.0;
    m->fs = fs;
}

/* Poids d'une période vers la valeur visée : 1 - exp(-période / 10 ms). */
static inline double mix_coef(long period, double rate) { return 1.0 - exp(-(double)period / (0.010 * rate)); }

/* Un pas du gain g vers t : exponentiel (k), puis en ligne droite pour finir (pente de MIX_END s pour la pleine
 * échelle) : arrivé en 25 ms environ, à la valeur exacte. L'exponentielle seule mettait 115 ms à s'éteindre, et un
 * changement de source l'attendait. */
#define MIX_END 0.040
static inline double mix_step(double g, double t, double k)
{
    const double d = t - g, lin = -log1p(-k) * (0.010 / MIX_END);     /* période / MIX_END */
    return fabs(d) <= lin ? t : g + (fabs(d) * k > lin ? d * k : d > 0 ? lin : -lin);
}

#define MIX_KNEE 1913946815.0                         /* -1 dBFS : 2^31 × 10^(-1/20) */

/* Échantillon mélangé -> int32 : intact jusqu'à -1 dBFS, puis arrondi en douceur vers la pleine échelle. */
static inline int32_t mix_sat(double v)
{
    const double fs = 2147483647.0, room = fs - MIX_KNEE;
    double m = fabs(v);
    if (m > MIX_KNEE) {
        m = MIX_KNEE + room * tanh((m - MIX_KNEE) / room);
        v = v < 0 ? -m : m;
    }
    return (int32_t)lrint(v);
}

/* Bande du correcteur : plateau grave (pente S 1), cloche (Q 0,7), plateau aigu, fidèles jusqu'à 20 kHz (eqfit.h). */
static inline dsp_coef_t tone_design(int band, double fs, double db)
{
    return eq_design_m(band, fs, TONE_F[band], db, band == EQ_PEAK ? 0.7 : 0.70710678118654752);
}

/* Bande à calculer ? À 0 dB, une fois son état éteint (sous un millième de pas du int32), elle laisse le son tel quel. */
static inline int tone_on(toneb_t *b)
{
    if (b->db != 0.0)
        return 1;
    if (fabs(b->s[0].z1) + fabs(b->s[0].z2) + fabs(b->s[1].z1) + fabs(b->s[1].z2) < 1e-3) {
        memset(b->s, 0, sizeof b->s);
        return 0;
    }
    return 1;
}

static inline void tone_run(const dsp_coef_t *c, dsp_bq_t *s, double *x, int n)
{
    const double b0 = c->b0, b1 = c->b1, b2 = c->b2, a1 = c->a1, a2 = c->a2;
    double z1 = s->z1, z2 = s->z2;
    int i;
    dsp_seen(&s->x1, &s->x2, x, n);
    for (i = 0; i < n; i++) {
        const double u = x[i], y = b0 * u + z1;
        z1 = b1 * u - a1 * y + z2;
        z2 = b2 * u - a2 * y;
        x[i] = y;
    }
    s->z1 = z1;
    s->z2 = z2;
    dsp_seen(&s->y1, &s->y2, x, n);
}

/* Correcteurs : un pas vers la valeur visée (bornée à ±12 dB), coefficients recalculés s'ils ont bougé. */
static inline void tone_glide(mixz_t *m, int s, const double *tdb, double k)
{
    int j;
    for (j = 0; j < TONE_NB; j++) {
        toneb_t *b = &m->t[s][j];
        double t = tdb ? dsp_clamp(tdb[j], -TONE_MAX_DB, TONE_MAX_DB) : 0.0, v;
        if (b->db == t)
            continue;
        v = b->db + (t - b->db) * k;
        b->db = fabs(v - t) < 0.01 ? t : v;
        b->c = tone_design(j, m->fs, b->db);
        dsp_adapt(&b->c, &b->s[0]);
        dsp_adapt(&b->c, &b->s[1]);
    }
}

/* Source s qui se tait net en plein son (lecteur arrêté) : ses départs descendent en 2 ms, sans clic dans les effets. */
static inline void mix_tap_end(mixz_t *m, int s, long n, double *o)
{
    const long e = (long)(0.002 * m->fs) < n ? (long)(0.002 * m->fs) : n;
    long i;
    int ch;
    if (m->live[s] || (m->last[s][0] == 0.0 && m->last[s][1] == 0.0))
        return;
    memset(o, 0, 2 * (size_t)n * sizeof(double));
    for (ch = 0; ch < 2; ch++)
        for (i = 0; i < e; i++)
            o[ch * n + i] = m->last[s][ch] * (1.0 - (double)(i + 1) / (double)(e + 1));
    m->last[s][0] = m->last[s][1] = 0.0;
    m->live[s] = 1;
}

/* a : période de la source A (n trames stéréo), remplacée par le mélange ; b, c : périodes des sources B et C, ou
 * NULL ; tg : gains visés (linéaires) ; tdb : correcteurs visés (dB, NULL : à plat) ; k : mix_coef(). Renvoie 1 si a
 * est restée identique au bit près.
 * Plugin « Mixage » : fd, faders visés (linéaires, NULL : 1) ; tap, 6 n valeurs où rendre les sources seules (A, B, C : n
 * trames de gauche puis n de droite, pleine échelle à 1), NULL : aucune. m->live[s] dit si la source s y est (sinon : du
 * silence, rien d'écrit) ; m->pad, par combien le mélange a été divisé (à rendre par eq_process, avant le limiteur). */
static inline int mix_run_mx(mixz_t *m, int32_t *a, const int32_t *b, const int32_t *c, long n, const double tg[MIX_NS],
                             const double tdb[MIX_NS][TONE_NB], double k, const double *fd, double *tap)
{
    const int32_t *src[MIX_NS] = { a, b, c };
    const double inv = 1.0 / 2147483648.0;
    double g0[MIX_NS], g1[MIX_NS], f0[MIX_NS], f1[MIX_NS], acc[2][MIX_BLK], x[2][MIX_BLK], pd;
    int on[MIX_NS][TONE_NB], s, j, flat = 1;
    long off, i;

    m->pad = 1.0;
    for (s = 0; s < MIX_NS; s++) {
        f0[s] = m->f[s];
        f1[s] = m->f[s] = mix_step(f0[s], fd ? fd[s] : 1.0, k);
        m->live[s] = 0;
        if (src[s] && (f0[s] > 1.0 || f1[s] > 1.0))
            m->pad = MIX_PAD;
        if (!tap)
            m->last[s][0] = m->last[s][1] = 0.0;
    }
    pd = 1.0 / m->pad;

    for (s = 0; s < MIX_NS; s++) {
        const double t = src[s] ? tg[s] : 0.0;
        g0[s] = m->g[s];
        g1[s] = mix_step(g0[s], t, k);                /* arrivé : valeur exacte (0 dB reste au bit près) */
        if (!src[s])                                  /* source partie : plus rien à fondre */
            g0[s] = g1[s] = 0.0;
        m->g[s] = g1[s];
        tone_glide(m, s, tdb ? tdb[s] : NULL, k);
        for (j = 0; j < TONE_NB; j++) {
            if (!src[s])                              /* correcteur repris de zéro au retour de la source */
                memset(m->t[s][j].s, 0, sizeof m->t[s][j].s);
            on[s][j] = src[s] && tone_on(&m->t[s][j]);
            flat &= !on[s][j];
        }
    }
    if (!b && !c && g0[0] == 1.0 && g1[0] == 1.0 && flat && f0[0] == 1.0 && f1[0] == 1.0) {
        const int e = n < 2 ? (int)n : 2;
        for (s = 0; s < 2; s++) {                     /* fin de la période : le correcteur qui repart suit ce son */
            for (i = 0; i < e; i++)
                x[s][i] = a[2 * (n - e + i) + s];
            for (j = 0; j < TONE_NB; j++)
                dsp_through(&m->t[0][j].s[s], x[s], e);
        }
        if (tap) {
            double pk = 0.0;
            for (i = 0; i < n; i++) {
                tap[i] = a[2 * i] * inv;
                tap[n + i] = a[2 * i + 1] * inv;
                pk = fmax(pk, fmax(fabs(tap[i]), fabs(tap[n + i])));
            }
            m->live[0] = pk > 0.0;
            if (m->live[0]) {
                m->pk[0] = fmax(m->pk[0], pk);
                m->last[0][0] = tap[n - 1];
                m->last[0][1] = tap[2 * n - 1];
            }
            for (s = 0; s < MIX_NS; s++)
                mix_tap_end(m, s, n, tap + 2 * n * s);
        }
        return 1;
    }
    for (off = 0; off < n; off += MIX_BLK) {
        int len = n - off < MIX_BLK ? (int)(n - off) : MIX_BLK;
        memset(acc, 0, sizeof acc);
        for (s = 0; s < MIX_NS; s++) {
            const int32_t *p = src[s];
            double d, h0, h1;
            if (!p || (g0[s] == 0.0 && g1[s] == 0.0))
                continue;
            for (i = 0; i < len; i++) {
                x[0][i] = p[2 * (off + i)];
                x[1][i] = p[2 * (off + i) + 1];
            }
            for (j = 0; j < TONE_NB; j++)
                if (on[s][j]) {
                    tone_run(&m->t[s][j].c, &m->t[s][j].s[0], x[0], len);
                    tone_run(&m->t[s][j].c, &m->t[s][j].s[1], x[1], len);
                } else {
                    dsp_through(&m->t[s][j].s[0], x[0], len);
                    dsp_through(&m->t[s][j].s[1], x[1], len);
                }
            if (tap) {                                /* source seule, avant son fader */
                double *o = tap + 2 * n * s + off, pk = 0.0;
                d = (g1[s] - g0[s]) / (double)n;
                for (i = 0; i < len; i++) {
                    const double gi = (g0[s] + d * (double)(off + i + 1)) * inv;
                    o[i] = x[0][i] * gi;
                    o[n + i] = x[1][i] * gi;
                    pk = fmax(pk, fmax(fabs(o[i]), fabs(o[n + i])));
                }
                m->live[s] |= pk > 0.0;
                m->pk[s] = fmax(m->pk[s], pk * fmax(f0[s], f1[s]));
            }
            h0 = g0[s] * f0[s] * pd;
            h1 = g1[s] * f1[s] * pd;
            d = (h1 - h0) / (double)n;
            if (d == 0.0 && h0 == 1.0) {
                for (i = 0; i < len; i++) {
                    acc[0][i] += x[0][i];
                    acc[1][i] += x[1][i];
                }
            } else {
                for (i = 0; i < len; i++) {
                    double gi = h0 + d * (double)(off + i + 1);
                    acc[0][i] += x[0][i] * gi;
                    acc[1][i] += x[1][i] * gi;
                }
            }
        }
        for (i = 0; i < len; i++) {
            m->sat[0] += fabs(acc[0][i]) > 2147483648.0;
            m->sat[1] += fabs(acc[1][i]) > 2147483648.0;
            a[2 * (off + i)] = mix_sat(acc[0][i]);
            a[2 * (off + i) + 1] = mix_sat(acc[1][i]);
        }
    }
    if (tap)
        for (s = 0; s < MIX_NS; s++) {
            double *o = tap + 2 * n * s;
            if (m->live[s]) {
                m->last[s][0] = o[n - 1];
                m->last[s][1] = o[2 * n - 1];
            } else
                mix_tap_end(m, s, n, o);
        }
    return 0;
}

/* Mélange seul, sans le plugin « Mixage ». */
static inline int mix_run(mixz_t *m, int32_t *a, const int32_t *b, const int32_t *c, long n, const double tg[MIX_NS],
                          const double tdb[MIX_NS][TONE_NB], double k)
{
    return mix_run_mx(m, a, b, c, n, tg, tdb, k, NULL, NULL);
}

#endif
