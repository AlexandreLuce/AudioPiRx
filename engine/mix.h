/*
 * mix.h : mélange des sources d'une zone d'AudioPiRx (page Mixage).
 *
 * Chaque zone joue jusqu'à trois sources : A (auto ou imposée), B et C (ZONEz_MIX_SOURCE, ZONEz_MIX2_SOURCE, chacune
 * mise hors service par ZONEz_MIX_B_ON, ZONEz_MIX_C_ON), chacune à son niveau (ZONEz_MIX_A_DB, _B_DB, _C_DB) et avec
 * son correcteur de tonalité graves / médiums / aigus (ZONEz_A_BASS_DB, ZONEz_A_MID_DB, ZONEz_A_TREBLE_DB, de même
 * pour B et C ; ±12 dB) : plateau à 100 Hz, cloche à 1 kHz, plateau à 10 kHz.
 * Gains et correcteurs glissent vers leur valeur (constante de temps d'environ 10 ms) : ni clic ni « escalier » quand
 * on bouge un bouton. Sans B ni C, A à 0 dB et correcteur à plat, la période n'est pas touchée : le son reste
 * identique au bit près. Plusieurs sources à plein niveau peuvent dépasser la pleine échelle : au-delà de -1 dBFS, le
 * mélange est arrondi en douceur (courbe en tangente hyperbolique) au lieu d'être écrêté net ; en dessous, rien ne change.
 *
 * Fonctions pures, testées par test_dsp.c.
 */
#ifndef MIX_H
#define MIX_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "dsp.h"

#define MIX_NS      3                                 /* sources d'une zone : A, B, C */
#define TONE_NB     3                                 /* graves, médiums, aigus */
#define TONE_MAX_DB 12.0
#define MIX_OFF_DB  (-80.0)                           /* niveau coupé */
#define MIX_BLK     256                               /* trames traitées d'un bloc */

static const double TONE_F[TONE_NB] = { 100.0, 1000.0, 10000.0 };

typedef struct { dsp_coef_t c; dsp_bq_t s[2]; double db; } toneb_t;
typedef struct {
    double  g[MIX_NS];                                /* gains linéaires en cours */
    toneb_t t[MIX_NS][TONE_NB];                       /* correcteurs en cours */
    double  fs;
} mixz_t;

static inline double mix_lin(double db) { return db <= MIX_OFF_DB ? 0.0 : pow(10.0, db / 20.0); }

static inline void mix_init(mixz_t *m, double fs)
{
    memset(m, 0, sizeof *m);
    m->g[0] = 1.0;
    m->fs = fs;
}

/* Poids d'une période vers la valeur visée : 1 - exp(-période / 10 ms). */
static inline double mix_coef(long period, double rate) { return 1.0 - exp(-(double)period / (0.010 * rate)); }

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

/* Bande du correcteur (« Audio EQ Cookbook ») : plateau grave (pente S 1), cloche (Q 0,7), plateau aigu. */
static inline dsp_coef_t tone_design(int band, double fs, double db)
{
    double A = pow(10.0, db / 40.0), w = 2.0 * M_PI * TONE_F[band] / fs, c = cos(w), s = sin(w);
    double b0, b1, b2, a0, a1, a2, al, sa;
    if (band == 1) {
        al = s / (2.0 * 0.7);
        b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A;
        a0 = 1 + al / A; a1 = -2 * c; a2 = 1 - al / A;
    } else {
        al = s / (2.0 * 0.70710678118654752);
        sa = 2.0 * sqrt(A) * al;
        if (band == 0) {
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
    }
    return (dsp_coef_t){ b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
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
    for (i = 0; i < n; i++) {
        const double u = x[i], y = b0 * u + z1;
        z1 = b1 * u - a1 * y + z2;
        z2 = b2 * u - a2 * y;
        x[i] = y;
    }
    s->z1 = z1;
    s->z2 = z2;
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
    }
}

/* a : période de la source A (n trames stéréo), remplacée par le mélange ; b, c : périodes des sources B et C, ou
 * NULL ; tg : gains visés (linéaires) ; tdb : correcteurs visés (dB, NULL : à plat) ; k : mix_coef(). Renvoie 1 si a
 * est restée identique au bit près. */
static inline int mix_run(mixz_t *m, int32_t *a, const int32_t *b, const int32_t *c, long n, const double tg[MIX_NS],
                          const double tdb[MIX_NS][TONE_NB], double k)
{
    const int32_t *src[MIX_NS] = { a, b, c };
    double g0[MIX_NS], g1[MIX_NS], acc[2][MIX_BLK], x[2][MIX_BLK];
    int on[MIX_NS][TONE_NB], s, j, flat = 1;
    long off, i;

    for (s = 0; s < MIX_NS; s++) {
        double t = src[s] ? tg[s] : 0.0, v = m->g[s] + (t - m->g[s]) * k;
        g0[s] = m->g[s];
        g1[s] = fabs(v - t) < 1e-5 ? t : v;           /* arrivé : valeur exacte (0 dB reste au bit près) */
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
    if (!b && !c && g0[0] == 1.0 && g1[0] == 1.0 && flat)
        return 1;
    for (off = 0; off < n; off += MIX_BLK) {
        int len = n - off < MIX_BLK ? (int)(n - off) : MIX_BLK;
        memset(acc, 0, sizeof acc);
        for (s = 0; s < MIX_NS; s++) {
            const int32_t *p = src[s];
            double d;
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
                }
            d = (g1[s] - g0[s]) / (double)n;
            if (d == 0.0 && g0[s] == 1.0) {
                for (i = 0; i < len; i++) {
                    acc[0][i] += x[0][i];
                    acc[1][i] += x[1][i];
                }
            } else {
                for (i = 0; i < len; i++) {
                    double gi = g0[s] + d * (double)(off + i + 1);
                    acc[0][i] += x[0][i] * gi;
                    acc[1][i] += x[1][i] * gi;
                }
            }
        }
        for (i = 0; i < len; i++) {
            a[2 * (off + i)] = mix_sat(acc[0][i]);
            a[2 * (off + i) + 1] = mix_sat(acc[1][i]);
        }
    }
    return 0;
}

#endif
