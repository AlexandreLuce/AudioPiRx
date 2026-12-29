/*
 * limiter.h : limiteur des zones d'AudioPiRx, repris d'AudioPiTx (même clé de fichier, LIM_ON). Inclus par eq.h.
 *
 * Dernier traitement d'une zone, avant son volume : aucun échantillon ne dépasse le plafond, LIM_CEIL quand le bouton
 * de la console est allumé. Éteint, il protège quand même le son dès qu'un traitement le modifie, avec un plafond plus
 * haut (LIM_SAFE) : un gain, un égaliseur, un écho ou une réverbération ajoutés à une musique déjà à pleine échelle la
 * dépassent de plusieurs dB, et l'arrondi des crêtes (mix_sat) donnait jusqu'à 8 % de distorsion. Le son est retardé de 2 N - 2 trames (1,3 ms ; N = 32, 64 ou 128 selon la fréquence) : le gain a le
 * temps de descendre en douceur avant la crête. Gain voulu par la crête des deux voies (le même pour les deux :
 * l'image stéréo ne bouge pas) ; son minimum sur 2 N - 1 trames ; tenu LIM_HOLD, puis relâché (exponentielle
 * LIM_REL) ; enfin deux moyennes glissantes de N trames (rampe en S). Chaque gain moyenné tient compte de la crête à
 * sortir : le plafond est garanti, pas approché. Gains en entiers sur 30 bits : les sommes glissantes restent
 * exactes, sans dérive.
 * Rien à retenir : le son sort retardé, sinon identique. Éteint, sans traitement : ni calcul ni retard ; allumé ou éteint en cours de
 * lecture : fondu de 20 ms. Silence : plus rien n'est calculé une fois le son retardé sorti.
 */
#ifndef LIMITER_H
#define LIMITER_H

#define LIM_CEIL   0.891250938          /* -1 dBFS : marge pour les crêtes entre deux échantillons */
#define LIM_SAFE   0.988553095          /* -0,1 dBFS : protection d'un son traité, bouton éteint */
#define LIM_HOLD   0.025                /* s : plus long qu'une demi-période de 20 Hz, le gain ne suit pas l'onde des graves */
#define LIM_REL    0.150                /* s */
#define LIM_ONE    (1 << 30)
#define LIM_NMAX   128
#define LIM_RING   512                  /* puissance de 2, >= 2 LIM_NMAX */

typedef struct {
    int      sh, n;                     /* N = 1 << sh */
    double   y[2][LIM_RING];            /* son retardé */
    uint32_t w;                         /* trames reçues */
    struct { uint32_t at; int32_t v; } q[LIM_RING];    /* gains voulus de la fenêtre, croissants : le premier est le minimum */
    uint32_t qh, qt;
    int32_t  b1[LIM_NMAX], b2[LIM_NMAX];               /* les deux moyennes glissantes */
    int64_t  s1, s2;
    double   r;                         /* gain tenu puis relâché */
    long     hold, busy;                /* trames avant le relâchement ; avant que tout soit revenu à 1 */
    long     warm;                      /* trames reçues depuis la mise en service, avant le fondu */
    long     zeros;                     /* trames de silence reçues à la suite */
    double   mix;                       /* 0 = éteint, 1 = en service */
} lim_t;

static inline void lim_init(lim_t *l, double fs, int on)
{
    int i;
    memset(l, 0, sizeof *l);
    l->sh = fs > 150000 ? 7 : fs > 70000 ? 6 : 5;
    l->n = 1 << l->sh;
    for (i = 0; i < l->n; i++)
        l->b1[i] = l->b2[i] = LIM_ONE;
    l->s1 = l->s2 = (int64_t)LIM_ONE << l->sh;
    l->r = 1.0;
    l->mix = on ? 1.0 : 0.0;
    l->zeros = 2 * l->n;
}

static inline int lim_active(const lim_t *l, int on) { return on || l->mix != 0.0; }

/* Plus aucun son retardé à sortir, gain revenu à 1 : le limiteur peut se taire. */
static inline int lim_quiet(const lim_t *l) { return !l->busy && l->zeros >= 2 * l->n - 1; }

/* n trames, en place ; à appeler seulement en service ou en fondu ; ceil : plafond. Renvoie la plus forte réduction du
 * bloc (0 à 1). */
static inline double lim_block(lim_t *l, int on, double ceil, double fs, double *y0, double *y1, int n)
{
    const uint32_t win = 2 * (uint32_t)l->n - 1, m = LIM_RING - 1, nm = (uint32_t)l->n - 1;
    const double kr = 1.0 - exp(-1.0 / (LIM_REL * fs)), m0 = l->mix, step = n / (0.020 * fs), one = LIM_ONE;
    const long hold = (long)(LIM_HOLD * fs);
    double m1, low = 1.0;
    int i;

    if (m0 == 0.0 && l->warm == 0)
        lim_init(l, fs, 0);
    m1 = !on ? fmax(0.0, m0 - step) : m0 > 0.0 || l->warm >= (long)win ? fmin(1.0, m0 + step) : 0.0;
    if (!on && m1 == 0.0)
        l->warm = 0;
    else if (l->warm < (long)win)
        l->warm += n;
    for (i = 0; i < n; i++) {
        const uint32_t w = l->w++, o = (w - (win - 1)) & m;
        const double a = y0[i], b = y1[i], mx = m0 == 1.0 && m1 == 1.0 ? 1.0 : m0 + (m1 - m0) * ((i + 1.0) / n);
        const double p = fmax(fabs(a), fabs(b));
        double g = 1.0;
        if (p > ceil && !l->busy)
            l->busy = win + 1;
        l->zeros = p < 1e-12 ? l->zeros + 1 : 0;
        l->y[0][w & m] = a;
        l->y[1][w & m] = b;
        if (l->busy) {
            const int32_t want = p > ceil ? (int32_t)(ceil / p * one) : LIM_ONE;
            int32_t v;
            double lo;
            while (l->qt != l->qh && l->q[(l->qt - 1) & m].v >= want)
                l->qt--;
            l->q[l->qt & m].at = w;
            l->q[l->qt++ & m].v = want;
            while (w - l->q[l->qh & m].at >= win)
                l->qh++;
            lo = l->q[l->qh & m].v / one;            /* minimum de la fenêtre */
            if (lo < l->r) {
                l->r = lo;
                l->hold = hold;
            } else if (l->r < 1.0) {
                if (lo < 1.0 && lo < l->r * 1.002)   /* crêtes de même hauteur (son tenu) : le gain ne bouge pas */
                    l->hold = hold;
                else if (l->hold > 0)
                    l->hold--;
                else {
                    l->r = fmin(lo, l->r + (1.0 - l->r) * kr);
                    if (l->r > 0.99999 && lo == 1.0)
                        l->r = 1.0;
                }
            }
            v = (int32_t)(l->r * one);
            l->s1 += v - l->b1[w & nm];
            l->b1[w & nm] = v;
            v = (int32_t)(l->s1 >> l->sh);
            l->s2 += v - l->b2[w & nm];
            l->b2[w & nm] = v;
            v = (int32_t)(l->s2 >> l->sh);
            g = v / one;
            low = fmin(low, g);
            if (l->r < 1.0 || v < LIM_ONE)
                l->busy = win + 1;
            else if (--l->busy == 0)                 /* tout est revenu à 1 : le son passe tel quel */
                l->qh = l->qt = 0;
        }
        if (mx == 1.0) {
            y0[i] = l->y[0][o] * g;
            y1[i] = l->y[1][o] * g;
        } else {
            y0[i] = a + (l->y[0][o] * g - a) * mx;
            y1[i] = b + (l->y[1][o] * g - b) * mx;
        }
    }
    l->mix = m1;
    return 1.0 - low;
}

#endif
