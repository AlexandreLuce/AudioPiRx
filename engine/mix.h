/*
 * mix.h : mélange de deux sources dans une zone d'AudioPiRx (page Mixage).
 *
 * Chaque zone joue sa source A (auto ou imposée) et peut y mélanger une source B (ZONEz_MIX_SOURCE), chacune à son
 * niveau (ZONEz_MIX_A_DB, ZONEz_MIX_B_DB ; le crossfader de la page règle les deux). Les gains glissent vers leur
 * valeur (constante de temps d'environ 10 ms, interpolée trame par trame) : ni clic ni « escalier » quand on bouge un
 * curseur. Sans source B et A à 0 dB, la période n'est pas touchée : le son reste identique au bit près.
 * Deux sources à plein niveau peuvent dépasser la pleine échelle : au-delà de -1 dBFS, le mélange est arrondi en
 * douceur (courbe en tangente hyperbolique) au lieu d'être écrêté net ; en dessous, rien ne change.
 *
 * Fonctions pures, testées par test_dsp.c.
 */
#ifndef MIX_H
#define MIX_H

#include <math.h>
#include <stdint.h>

typedef struct { double a, b; } mixg_t;             /* gains linéaires en cours */

#define MIX_OFF_DB (-80.0)                            /* niveau coupé */

static inline double mix_lin(double db) { return db <= MIX_OFF_DB ? 0.0 : pow(10.0, db / 20.0); }

static inline void mix_init(mixg_t *g) { g->a = 1.0; g->b = 0.0; }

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

/* a : période de la source A (n trames stéréo), remplacée par le mélange ; b : période de la source B, ou NULL ;
 * ta, tb : gains visés (linéaires) ; k : mix_coef(). Renvoie 1 si a est restée identique au bit près. */
static inline int mix_zone(int32_t *a, const int32_t *b, long n, mixg_t *g, double ta, double tb, double k)
{
    double a0 = g->a, b0 = g->b, a1, b1;
    long i;
    if (!b)
        tb = 0.0;
    a1 = a0 + (ta - a0) * k;
    b1 = b0 + (tb - b0) * k;
    if (fabs(a1 - ta) < 1e-5)                         /* arrivé : valeur exacte (0 dB reste au bit près) */
        a1 = ta;
    if (fabs(b1 - tb) < 1e-5)
        b1 = tb;
    g->a = a1;
    g->b = b ? b1 : 0.0;                              /* B disparue : plus rien à fondre */
    if (!b && a0 == 1.0 && a1 == 1.0)
        return 1;
    for (i = 0; i < n; i++) {
        double x = (double)(i + 1) / (double)n, ga = a0 + (a1 - a0) * x, gb = b0 + (b1 - b0) * x;
        double l = a[2 * i] * ga, r = a[2 * i + 1] * ga;
        if (b) {
            l += b[2 * i] * gb;
            r += b[2 * i + 1] * gb;
        }
        a[2 * i] = mix_sat(l);
        a[2 * i + 1] = mix_sat(r);
    }
    return 0;
}

#endif
