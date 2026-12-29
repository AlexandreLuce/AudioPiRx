/*
 * reserve.h : réserve de chaque source d'AudioPiRx, la plus petite possible (latence minimale).
 *
 * Une source arrive par à-coups (paquets réseau, minuteur du Loopback) et à sa propre horloge ; le moteur la lit au
 * rythme du DAC. Entre les deux, une réserve absorbe les à-coups : c'est le retard que la source ajoute.
 *
 * - reserve_t : réserve adaptative. Elle part du minimum réglé (RX_TARGET_MS, VBAN_LATENCY) ; à chaque manque de
 *   son (réseau Wi-Fi chargé, Pi occupé), elle grandit d'un pas, jusqu'à un plafond ; sans manque pendant
 *   RESERVE_RELAX_MS, elle redescend d'un demi-pas. Elle se cale ainsi seule au plus juste de chaque réseau.
 * - skew_t : tenue de la réserve d'une source lue sans Loopback (VBAN direct), ou d'une carte supplémentaire :
 *   l'émetteur, le DAC et la carte n'ont pas la même horloge, la réserve moyenne dérive ; quand elle s'écarte de plus
 *   d'une bande, la lecture glisse d'une trame (glide.h), un glissement à la fois.
 *
 * Fonctions pures (temps en ms, tailles en trames), testées par test_dsp.c.
 */
#ifndef RESERVE_H
#define RESERVE_H

#include <stdint.h>

#include "glide.h"

#define RESERVE_RELAX_MS 20000
#define SKEW_AVG         1.0          /* s : moyenne de la réserve ; la gigue du réseau ne lance pas de glissement */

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
    unsigned long corr;
    glide_t g;                        /* glissement en cours */
} skew_t;

static inline void skew_reset(skew_t *k, long target) { k->avg = (double)target; k->g.dir = 0; }

/* fill : réserve après la lecture d'une période ; alpha : poids de la moyenne (période / SKEW_AVG) ; band : écart
 * toléré. Lance un glissement s'il le faut : +1 (trop de réserve : une trame retirée) ou -1 (une de plus). */
static inline void skew_step(skew_t *k, long fill, long target, long band, double alpha)
{
    double e;
    k->avg += ((double)fill - k->avg) * alpha;
    e = k->avg - (double)target;
    if (k->g.dir || fabs(e) <= (double)band)
        return;
    k->corr++;
    glide_start(&k->g, e > 0 ? 1 : -1, fabs(e) > 3.0 * (double)band ? GL_FAST : GL_LEN);
}

/* Trames lues en plus (ou en moins) par le glissement qui vient de finir : déjà comptées dans la moyenne. */
static inline void skew_moved(skew_t *k, long d) { k->avg -= (double)d; }

#endif
