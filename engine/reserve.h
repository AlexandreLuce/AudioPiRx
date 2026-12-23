/*
 * reserve.h : réserve de chaque source d'AudioPiRx, la plus petite possible (latence minimale).
 *
 * Une source arrive par à-coups (paquets réseau, minuteur du Loopback) et à sa propre horloge ; le moteur la lit au
 * rythme du DAC. Entre les deux, une réserve absorbe les à-coups : c'est le retard que la source ajoute.
 *
 * - reserve_t : réserve adaptative. Elle part du minimum réglé (RX_TARGET_MS, VBAN_LATENCY) ; à chaque manque de
 *   son (réseau Wi-Fi chargé, Pi occupé), elle grandit d'un pas, jusqu'à un plafond ; sans manque pendant
 *   RESERVE_RELAX_MS, elle redescend d'un demi-pas. Elle se cale ainsi seule au plus juste de chaque réseau.
 * - skew_t : tenue de la réserve d'une source lue sans Loopback (VBAN direct) : l'émetteur et le DAC n'ont pas la
 *   même horloge, la réserve moyenne dérive ; quand elle s'écarte de plus d'une bande, une trame est retirée ou
 *   doublée (au plus une toutes les SKEW_EVERY_MS, au milieu d'une période).
 *
 * Fonctions pures (temps en ms, tailles en trames), testées par test_dsp.c.
 */
#ifndef RESERVE_H
#define RESERVE_H

#include <stdint.h>

#define RESERVE_RELAX_MS 20000
#define SKEW_EVERY_MS    10

typedef struct {
    long    min, max, cur, step;      /* trames */
    int64_t t_ok;                     /* dernier manque ou dernière baisse */
    unsigned long misses;
} reserve_t;

static inline void reserve_init(reserve_t *r, long min, long max, long step, int64_t t)
{
    r->min = min > 0 ? min : 1;
    r->max = max > r->min ? max : r->min;
    r->step = step > 0 ? step : 1;
    r->cur = r->min;
    r->t_ok = t;
    r->misses = 0;
}

/* Manque de son : la réserve grandit d'un pas. */
static inline void reserve_miss(reserve_t *r, int64_t t)
{
    r->cur += r->step;
    if (r->cur > r->max)
        r->cur = r->max;
    r->t_ok = t;
    r->misses++;
}

/* À appeler régulièrement : sans manque depuis RESERVE_RELAX_MS, un demi-pas de moins. */
static inline void reserve_relax(reserve_t *r, int64_t t)
{
    long d = r->step / 2 ? r->step / 2 : 1;
    if (r->cur > r->min && t - r->t_ok >= RESERVE_RELAX_MS) {
        r->cur = r->cur - d < r->min ? r->min : r->cur - d;
        r->t_ok = t;
    }
}

typedef struct {
    double  avg;                      /* réserve moyenne, trames */
    int64_t t_corr;
    unsigned long corr;
} skew_t;

static inline void skew_reset(skew_t *k, long target) { k->avg = (double)target; k->t_corr = 0; }

/* fill : réserve après la lecture d'une période ; alpha : poids de la moyenne (période / 0,25 s) ; band : écart
 * toléré. Renvoie +1 (trop de réserve : lire une trame de plus et la retirer), -1 (une de moins, doublée) ou 0. */
static inline int skew_step(skew_t *k, long fill, long target, long band, double alpha, int64_t t)
{
    int c = 0;
    k->avg += ((double)fill - k->avg) * alpha;
    if (t - k->t_corr < SKEW_EVERY_MS)
        return 0;
    if (k->avg > (double)(target + band))
        c = 1;
    else if (k->avg < (double)(target - band))
        c = -1;
    if (c) {
        k->t_corr = t;
        k->corr++;
        k->avg -= c;                  /* la correction est déjà comptée dans la moyenne */
    }
    return c;
}

/* Une période (n trames stéréo) depuis src, qui en contient n + c : c = +1, la trame du milieu est retirée ;
 * c = -1, la trame du milieu est doublée ; c = 0, copie. */
static inline void skew_copy(int32_t *dst, const int32_t *src, long n, int c)
{
    /* La trame de plus ou de moins est répartie sur toute la période (interpolation linéaire, grille 24 bits) au lieu
       d'un saut d'une trame : pas de « tic » sur un son tenu. Première et dernière trames gardées telles quelles. */
    long i, last = n + c - 1;
    double step = n > 1 ? (double)last / (double)(n - 1) : 1.0;
    for (i = 0; i < n; i++) {
        double p = (double)i * step, f;
        long j = (long)p;
        if (j >= last) {
            j = last;
            f = 0.0;
        } else {
            f = p - (double)j;
        }
        if (f < 1e-9) {
            dst[2 * i] = src[2 * j];
            dst[2 * i + 1] = src[2 * j + 1];
        } else {
            int ch;
            for (ch = 0; ch < 2; ch++) {
                double v = (double)src[2 * j + ch] + ((double)src[2 * (j + 1) + ch] - (double)src[2 * j + ch]) * f;
                dst[2 * i + ch] = (int32_t)(lrint(v / 256.0) * 256);
            }
        }
    }
}

#endif
