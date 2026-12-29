/*
 * glide.h : rattrapage d'horloge fin d'AudioPiRx, une trame à la fois.
 *
 * Deux horloges ne battent jamais au même rythme (émetteur VBAN et DAC, DAC principal et carte USB) : de loin en loin,
 * il faut lire une trame de plus ou de moins. Au lieu d'un saut, la lecture glisse d'une trame en GL_LEN trames
 * (21 ms à 48 kHz), départ et arrivée en douceur : au plus 0,15 % de vitesse, 2,7 centièmes de demi-ton, pendant
 * 21 ms. Entre deux trames, le son est calculé par un sinus cardinal fenêtré (Kaiser, 32 points) : aigus intacts,
 * résidu sous -90 dB jusqu'à 18 kHz (une interpolation linéaire perdait jusqu'à 2 dB à 10 kHz, 2,5 fois par seconde
 * avec une carte USB ordinaire). En dehors d'un glissement, les trames sont copiées : au bit près.
 *
 * Fonctions pures, testées par test_dsp.c.
 */
#ifndef GLIDE_H
#define GLIDE_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#define GL_TAPS 32
#define GL_PH   256                                   /* positions calculées entre deux trames */
#define GL_LEN  1024                                  /* trames d'un glissement */
#define GL_FAST 384                                   /*   loin de la réserve visée */
#define GL_PRE  (GL_TAPS / 2)                         /* trames lues avant la position... */
#define GL_POST (GL_TAPS / 2 + 1)                     /*   et après */

typedef struct {
    int  dir;                                         /* +1 : une trame retirée ; -1 : une de plus ; 0 : copie */
    long k, len;                                      /* avancement, en trames */
} glide_t;

static float GL_T[GL_PH + 1][GL_TAPS];

static inline double gl_bessel(double x)
{
    double s = 1.0, t = 1.0;
    int k;
    for (k = 1; k < 40; k++) {
        t *= (x / (2.0 * k)) * (x / (2.0 * k));
        s += t;
    }
    return s;
}

/* Coefficients, une fois au démarrage. */
static inline void glide_init(void)
{
    double c[GL_TAPS], sum;
    int p, m;
    for (p = 0; p <= GL_PH; p++) {
        for (m = 0, sum = 0.0; m < GL_TAPS; m++) {
            const double t = m - (GL_TAPS / 2 - 1) - (double)p / GL_PH, r = t / (GL_TAPS / 2);
            const double w = fabs(r) < 1.0 ? gl_bessel(9.0 * sqrt(1.0 - r * r)) / gl_bessel(9.0) : 0.0;
            c[m] = fabs(t) < 1e-12 ? 1.0 : fabs(t - rint(t)) < 1e-12 ? 0.0 : sin(M_PI * t) / (M_PI * t) * w;
            sum += c[m];
        }
        for (m = 0; m < GL_TAPS; m++)
            GL_T[p][m] = (float)(c[m] / sum);
    }
}

static inline void glide_start(glide_t *g, int dir, long len)
{
    g->dir = dir;
    g->k = 0;
    g->len = len;
}

/* Trame située off trames (-1 à 1) après s, sur la grille 24 bits du flux commun. */
static inline void glide_at(int32_t *dst, const int32_t *s, double off, unsigned ch)
{
    const double fl = floor(off), ph = (off - fl) * GL_PH;
    const int i = ph >= GL_PH ? GL_PH - 1 : (int)ph;
    const float f = (float)(ph - i), *a = GL_T[i], *b = GL_T[i + 1];
    float c[GL_TAPS];
    double y[8] = { 0 };                              /* DSP_MAX_OUT voies au plus */
    unsigned j;
    int m;
    s += ((long)fl - (GL_TAPS / 2 - 1)) * (long)ch;
    for (m = 0; m < GL_TAPS; m++)
        c[m] = a[m] + (b[m] - a[m]) * f;
    for (m = 0; m < GL_TAPS; m++, s += ch)
        for (j = 0; j < ch; j++)
            y[j] += (double)c[m] * s[j];
    for (j = 0; j < ch; j++) {
        const double v = rint(y[j] / 256.0);
        dst[j] = (int32_t)(v > 8388607.0 ? 8388607.0 : v < -8388608.0 ? -8388608.0 : v) * 256;
    }
}

/* Lit src (GL_PRE trames avant, GL_POST après sont lisibles) : au plus nout trames écrites et nin lues. Renvoie les
 * trames écrites ; *used : trames lues (nout + 1, - 1 ou égal). */
static inline long glide_run(glide_t *g, int32_t *dst, long nout, const int32_t *src, long nin, unsigned ch, long *used)
{
    long o = 0, i = 0;
    for (;;) {
        if (g->dir && g->k >= g->len && i + g->dir <= nin && i + g->dir >= -1) {   /* arrivé : une trame plus loin */
            i += g->dir;
            g->dir = 0;
        }
        if (o >= nout || i >= nin)
            break;
        if (!g->dir) {
            const long n = nout - o < nin - i ? nout - o : nin - i;
            memcpy(dst + o * ch, src + i * (long)ch, (size_t)n * ch * sizeof(int32_t));
            o += n;
            i += n;
        } else {
            const double x = g->k >= g->len ? 1.0 : 0.5 - 0.5 * cos(M_PI * (double)(g->k + 1) / (double)(g->len + 1));
            glide_at(dst + o * ch, src + i * (long)ch, g->dir * x, ch);
            g->k += g->k < g->len;
            o++;
            i++;
        }
    }
    *used = i;
    return o;
}

#endif
