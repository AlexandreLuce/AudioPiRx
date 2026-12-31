/*
 * limiter.h : limiteur des zones d'AudioPiRx, repris d'AudioPiTx (même clé de fichier, LIM_ON). Inclus par eq.h.
 *
 * Dernier traitement d'une zone, avant son volume : aucune crête ne dépasse le plafond, LIM_CEIL quand le bouton
 * de la console est allumé. Éteint, il protège quand même le son dès qu'un traitement le modifie, avec un plafond plus
 * haut (LIM_SAFE) : un gain, un égaliseur, un écho ou une réverbération ajoutés à une musique déjà à pleine échelle la
 * dépassent de plusieurs dB, et l'arrondi des crêtes (mix_sat) donnait jusqu'à 8 % de distorsion.
 * Crête vraie (True Peak) : le son reconstruit par un convertisseur passe entre les échantillons, jusqu'à 3 dB plus haut
 * sur un simple sinus. Elle est cherchée aussi à 7, 3 ou 1 points entre deux échantillons (LIM_TAPS), soit toujours autour
 * de 384 kHz : 8x en 44,1 et 48 kHz, 4x en 88,2 et 96, 2x en 176,4 et 192. Au pire (20 kHz), 0,14 dB échappe à la mesure.
 * Le son est retardé de 2 N - 2 trames (N = 32, 64 ou 128 selon la fréquence), plus la moitié du filtre de mesure :
 * 1,4 à 1,8 ms. Le gain a le temps de descendre en douceur avant la crête. Gain voulu par la crête des deux voies (le même
 * pour les deux : l'image stéréo ne bouge pas) ; son minimum sur 2 N trames (la crête vraie tient les deux échantillons qui
 * l'entourent) ; tenu LIM_HOLD, puis relâché (exponentielle LIM_REL) ; enfin deux moyennes glissantes de N trames (rampe en
 * S). Chaque gain moyenné tient compte de la crête à sortir : le plafond des échantillons est garanti, pas approché.
 * Gains en entiers sur 30 bits : les sommes glissantes restent exactes, sans dérive.
 * Rien à retenir : le son sort retardé, sinon identique. Éteint, sans traitement : ni calcul ni retard ; allumé ou éteint en cours de
 * lecture : fondu de 20 ms. Silence : plus rien n'est calculé une fois le son retardé sorti.
 * Pi 2 : pas de crête vraie (lim_simple), pour ménager son processeur ; seuls les échantillons sont mesurés, les plafonds
 * sont alors en dBFS et le retard celui des gains seuls (1,3 à 1,4 ms).
 * Plusieurs zones traitées à 88,2 kHz ou plus : échantillons seuls aussi (light, réglé par eq_lim_share), tant que cela dure.
 * Le retard et la rampe du gain ne changent pas : passer de l'un à l'autre ne s'entend pas.
 */
#ifndef LIMITER_H
#define LIMITER_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Quatre nombres à la fois (sur ARM, gcc ne le fait pas de lui-même pour un maximum) */
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
typedef float32x4_t lim_v4;
#define LIM_LD(p)     vld1q_f32(p)
#define LIM_ST(p, v)  vst1q_f32(p, v)
#define LIM_MAX(a, b) vmaxq_f32(a, b)
#define LIM_ABS(a)    vabsq_f32(a)
#define LIM_BEND(a, b, c) vabdq_f32(vaddq_f32(a, c), vaddq_f32(b, b))
#else
typedef struct { float f[4]; } lim_v4;
static inline lim_v4 LIM_LD(const float *p) { lim_v4 v; memcpy(&v, p, sizeof v); return v; }
static inline void LIM_ST(float *p, lim_v4 v) { memcpy(p, &v, sizeof v); }
static inline lim_v4 LIM_MAX(lim_v4 a, lim_v4 b) { int i; for (i = 0; i < 4; i++) a.f[i] = a.f[i] > b.f[i] ? a.f[i] : b.f[i]; return a; }
static inline lim_v4 LIM_ABS(lim_v4 a) { int i; for (i = 0; i < 4; i++) a.f[i] = fabsf(a.f[i]); return a; }
static inline lim_v4 LIM_BEND(lim_v4 a, lim_v4 b, lim_v4 c)
{
    int i;
    for (i = 0; i < 4; i++)
        a.f[i] = fabsf(a.f[i] + c.f[i] - 2 * b.f[i]);
    return a;
}
#endif

#define LIM_CEIL   0.891250938          /* -1 dBTP : marge pour les codecs avec perte */
#define LIM_SAFE   0.988553095          /* -0,1 dBTP : protection d'un son traité, bouton éteint */
#define LIM_HOLD   0.025                /* s : plus long qu'une demi-période de 20 Hz, le gain ne suit pas l'onde des graves */
#define LIM_REL    0.150                /* s */
#define LIM_ONE    (1 << 30)
#define LIM_NMAX   128
#define LIM_RING   512                  /* puissance de 2, > 2 LIM_NMAX + LIM_TAPS / 2 */
#define LIM_BLK    256                  /* trames d'un appel, au plus (EQ_BLK) */
#define LIM_TAPS   32                   /* filtre de mesure, le plus long */

static int lim_simple;                  /* Pi 2 : échantillons seuls ; fixé au démarrage, avant tout lim_init */

typedef struct {
    /* fixé par la fréquence (lim_setup), gardé d'une mise en service à l'autre */
    double   fs;
    int      sh, n;                     /* N = 1 << sh */
    int      taps, np;                  /* filtre de mesure : longueur ; couples de points (p et L - p), le milieu en dernier */
    float    he[4][LIM_TAPS / 2], ho[4][LIM_TAPS / 2];  /* parties paire et impaire de chaque point */
    double   quiet;                     /* sous cette part du plafond, aucune crête entre les échantillons ne l'atteint */
    double   w1, w2;                    /* crête entre deux échantillons : au plus le plus haut des deux, plus w2 fois la plus
                                           forte courbure du son sous le filtre, plus w1 fois son niveau */
    uint32_t win, delay;                /* fenêtre du minimum, retard du son (trames) */
    int      light;                     /* échantillons seuls pour l'instant, au même retard */
    /* état */
    float    x[2][LIM_TAPS + LIM_BLK + 4];              /* son reçu, précédé des taps - 1 dernières trames */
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

/* « Raspberry Pi 2 Model B Rev 1.1 » ; ni le Pi Zero 2, ni le Pi 3, bien plus rapides */
static inline int lim_pi2(const char *path)
{
    static const char NAME[] = "Raspberry Pi 2 ";
    char m[sizeof NAME] = { 0 };
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f)
        return 0;
    n = fread(m, 1, sizeof m - 1, f);
    fclose(f);
    return n == sizeof m - 1 && !memcmp(m, NAME, n);
}

/* Fonction de Bessel I0 (fenêtre de Kaiser) */
static inline double lim_bessel(double x)
{
    double s = 1.0, t = 1.0;
    int k;
    for (k = 1; k < 40; k++) {
        t *= x / (2.0 * k) * (x / (2.0 * k));
        s += t;
    }
    return s;
}

static inline void lim_setup(lim_t *l, double fs)
{
    const int over = fs > 150000 ? 2 : fs > 70000 ? 4 : 8;
    const double beta = over == 8 ? 4.5 : 5.0;       /* fenêtre : écart sous 0,07 dB jusqu'à 20 kHz (0,45 fs à 44,1 kHz) */
    double top = 1.0;
    int i, k, p, half;

    l->fs = fs;
    l->w1 = l->w2 = 0.0;
    l->sh = fs > 150000 ? 7 : fs > 70000 ? 6 : 5;
    l->n = 1 << l->sh;
    l->taps = lim_simple ? 0 : over == 8 ? 32 : 16;
    l->np = lim_simple ? 0 : over / 2;
    half = l->taps / 2;
    for (p = 1; p <= l->np; p++) {                   /* sinus cardinal fenêtré, au point p / over après l'échantillon */
        double h[LIM_TAPS], sum = 0.0, l1 = 0.0;
        for (i = 0; i < l->taps; i++) {
            const double t = i - (half - 1) - (double)p / over, u = t / half;
            h[i] = sin(M_PI * t) / (M_PI * t) * lim_bessel(beta * sqrt(fmax(0.0, 1.0 - u * u)));
            sum += h[i];
        }
        for (i = 0; i < l->taps; i++)
            l1 += fabs(h[i] / sum);
        top = fmax(top, l1);
        for (k = 0; k < 2; k++) {                    /* le filtre moins la droite entre les deux échantillons, sommé deux fois */
            const double u = k ? 1.0 - (double)p / over : (double)p / over;
            double s1 = 0.0, s2 = 0.0, w = 0.0;
            for (i = 0; i < l->taps - 1; i++) {
                s1 += h[k ? l->taps - 1 - i : i] / sum - (i == half - 1 ? 1.0 - u : i == half ? u : 0.0);
                s2 += s1;
                w += i < l->taps - 2 ? fabs(s2) : 0.0;
            }
            l->w1 = fmax(l->w1, 2.0 * fabs(s2));
            l->w2 = fmax(l->w2, w);
        }
        for (i = 0; i < half; i++) {
            l->he[p - 1][i] = (float)((h[i] + h[l->taps - 1 - i]) / (2.0 * sum));
            l->ho[p - 1][i] = (float)((h[i] - h[l->taps - 1 - i]) / (2.0 * sum));
        }
    }
    l->quiet = 0.999 / top;
    l->delay = 2 * (uint32_t)l->n - 2 + (uint32_t)half;
    l->win = 2 * (uint32_t)l->n;
}

static inline void lim_init(lim_t *l, double fs, int on)
{
    int i;
    if (l->fs != fs)
        lim_setup(l, fs);
    memset((char *)l + offsetof(lim_t, x), 0, sizeof *l - offsetof(lim_t, x));
    for (i = 0; i < l->n; i++)
        l->b1[i] = l->b2[i] = LIM_ONE;
    l->s1 = l->s2 = (int64_t)LIM_ONE << l->sh;
    l->r = 1.0;
    l->mix = on ? 1.0 : 0.0;
    l->zeros = l->delay + 1;
}

static inline int lim_active(const lim_t *l, int on) { return on || l->mix != 0.0; }

/* Plus aucun son retardé à sortir, gain revenu à 1 : le limiteur peut se taire. */
static inline int lim_quiet(const lim_t *l) { return !l->busy && l->zeros > (long)l->delay; }

/* Plus haute valeur entre deux échantillons, pour 4 trames de suite : pk[i] = max(pk[i], ...). x : première trame du filtre.
 * Les points p et L - p ont le même filtre, retourné : A + B et A - B, donc au plus |A| + |B|. */
static inline void lim_peak4(const lim_t *l, const float *x, float *pk)
{
    const int half = l->taps / 2, last = l->taps - 1;
    int j, p;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    float32x4_t top = vld1q_f32(pk), a[4], b[4];
    for (p = 0; p < l->np; p++)
        a[p] = b[p] = vdupq_n_f32(0);
    for (j = 0; j < half; j++) {
        const float32x4_t u = vld1q_f32(x + j), v = vld1q_f32(x + last - j), s = vaddq_f32(u, v), d = vsubq_f32(u, v);
        for (p = 0; p < l->np; p++) {
            a[p] = vmlaq_n_f32(a[p], s, l->he[p][j]);
            b[p] = vmlaq_n_f32(b[p], d, l->ho[p][j]);
        }
    }
    for (p = 0; p < l->np; p++)
        top = vmaxq_f32(top, vaddq_f32(vabsq_f32(a[p]), vabsq_f32(b[p])));
    vst1q_f32(pk, top);
#else
    int i;
    for (p = 0; p < l->np; p++) {
        float a[4] = { 0, 0, 0, 0 }, b[4] = { 0, 0, 0, 0 };
        for (j = 0; j < half; j++) {
            const float e = l->he[p][j], o = l->ho[p][j];
            for (i = 0; i < 4; i++) {
                a[i] += e * (x[j + i] + x[last - j + i]);
                b[i] += o * (x[j + i] - x[last - j + i]);
            }
        }
        for (i = 0; i < 4; i++)
            if (fabsf(a[i]) + fabsf(b[i]) > pk[i])
                pk[i] = fabsf(a[i]) + fabsf(b[i]);
    }
#endif
}

/* Maximum de w valeurs qui se suivent (v[i] à v[i + w - 1]), pour i de 0 à n - 1 ; v perdu, 4 cases de trop à la fin. */
static inline void lim_slide(float *v, int n, int w)
{
    int i, k = 1;
    for (; 2 * k <= w; k *= 2)
        for (i = 0; i < n + w - 2 * k; i += 4)
            LIM_ST(v + i, LIM_MAX(LIM_LD(v + i), LIM_LD(v + i + k)));
    for (i = 0; k < w && i < n; i += 4)
        LIM_ST(v + i, LIM_MAX(LIM_LD(v + i), LIM_LD(v + i + w - k)));
}

/* Maximum de chaque groupe de 4 : g[k] = max(v[4 k] à v[4 k + 3]) ; ng groupes, un de trop si ng est impair. */
static inline void lim_quads(const float *v, float *g, int ng)
{
    int k;
    for (k = 0; k < ng; k += 2, v += 8) {
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        const float32x4_t a = vld1q_f32(v), b = vld1q_f32(v + 4);
        vst1_f32(g + k, vpmax_f32(vpmax_f32(vget_low_f32(a), vget_high_f32(a)), vpmax_f32(vget_low_f32(b), vget_high_f32(b))));
#else
        int i;
        for (i = 0; i < 2; i++) {
            const float *q = v + 4 * i, a = q[0] > q[1] ? q[0] : q[1], b = q[2] > q[3] ? q[2] : q[3];
            g[k + i] = a > b ? a : b;
        }
#endif
    }
}

/* Crête vraie des deux voies après chaque trame, jusqu'à la suivante : pk[i], pour la trame reçue taps / 2 plus tôt.
 * Le filtre de mesure coûte cher : il n'est calculé, par groupes de 4 trames, que là où il peut changer le gain. Ailleurs, pk
 * garde la crête des échantillons, et le gain est le même au bit près :
 * - la crête possible (w1, w2) reste sous le plafond : rien à retenir ;
 * - ou des échantillons au moins aussi hauts la précèdent et la suivent, dans la même fenêtre du minimum : elle ne le fixe jamais. */
static inline void lim_peaks(lim_t *l, double ceil, const double *y0, const double *y1, int n, float *pk)
{
    enum { NG = LIM_BLK / 4, NW = LIM_NMAX / 4, NX = LIM_TAPS + LIM_BLK };   /* groupes ; portée des voisins ; trames, au plus */
    const int keep = l->taps - 1, mid = l->taps / 2 - 1, ng = (n + 3) / 4, near = (int)l->win / 8 - 1, nc = l->taps / 4 + 1;
    const int nx = (keep + n + 3) / 4;
    const float quiet = (float)(l->quiet * ceil), low = (float)(0.999 * ceil), w1 = (float)(1.001 * l->w1), w2 = (float)(1.001 * l->w2);
    float top[2], ends[2][NG + 4], before[NG + NW + 8], after[NG + NW + 8], ax[NX + 8], v[NX + 8], q[NX / 4 + 8];
    int ch, i, g;

    if (!l->np) {                                    /* Pi 2 : la plus haute des deux voies */
        for (i = 0; i < n; i++)
            pk[i] = (float)fmax(fabs(y0[i]), fabs(y1[i]));
        return;
    }
    memset(pk, 0, (LIM_BLK + 4) * sizeof *pk);
    if (l->light) {                                  /* échantillons seuls ; le son reçu est gardé, pour la suite */
        for (ch = 0; ch < 2; ch++) {
            const double *y = ch ? y1 : y0;
            float *x = l->x[ch];
            for (i = 0; i < n; i++)
                x[keep + i] = (float)y[i];
            for (i = 0; i < 4 * ng; i += 4)
                LIM_ST(pk + i, LIM_MAX(LIM_LD(pk + i), LIM_ABS(LIM_LD(x + mid + i))));
            memmove(x, x + n, (size_t)keep * sizeof *x);
        }
        return;
    }
    for (ch = 0; ch < 2; ch++) {
        const double *y = ch ? y1 : y0;
        float *x = l->x[ch];
        for (i = 0; i < n; i++)
            x[keep + i] = (float)y[i];
        memset(x + keep + n, 0, (size_t)(NX + 4 - keep - n) * sizeof *x);   /* dernier groupe : trames de trop, sans usage */
        for (i = 0; i < 4 * nx; i += 4)
            LIM_ST(ax + i, LIM_ABS(LIM_LD(x + i)));
        memset(ax + 4 * nx, 0, 8 * sizeof *ax);
        lim_quads(ax, q, nx);
        for (g = 0, top[ch] = 0; g < nx; g++)
            top[ch] = q[g] > top[ch] ? q[g] : top[ch];
        if (top[ch] <= quiet)
            continue;
        for (i = 0; i < 4 * ng; i += 4) {
            const lim_v4 a = LIM_LD(ax + mid + i);
            LIM_ST(pk + i, LIM_MAX(LIM_LD(pk + i), a));
            LIM_ST(v + i, LIM_MAX(a, LIM_LD(ax + mid + i + 1)));
        }
        memset(v + 4 * ng, 0, 4 * sizeof *v);
        lim_quads(v, ends[ch], ng);
    }
    if (top[0] > quiet || top[1] > quiet) {
        memset(before, 0, sizeof before);            /* avant et après l'appel : inconnus, donc calculés */
        lim_quads(pk, before + near, ng);
        before[near + ng] = 0;
        memcpy(after, before + near, sizeof before - (size_t)near * sizeof *before);
        memset(after + (NG + NW + 8 - near), 0, (size_t)near * sizeof *after);
        lim_slide(before, ng, near);                 /* groupes g - near à g - 1 */
        lim_slide(after + 1, ng, near);              /* groupes g + 1 à g + near : after[g + 1] */
    }
    for (ch = 0; ch < 2; ch++) {
        float *x = l->x[ch];
        if (top[ch] > quiet) {
            const float add = w1 * top[ch];
            for (i = 0; i < 4 * (ng + nc - 1); i += 4)   /* courbure du son */
                LIM_ST(v + i, LIM_BEND(LIM_LD(x + i), LIM_LD(x + i + 1), LIM_LD(x + i + 2)));
            for (i = keep + n - 2; i < NX + 8; i++)
                v[i] = 0;
            lim_quads(v, q, ng + nc - 1);
            memset(q + ng + nc - 1, 0, 4 * sizeof *q);
            lim_slide(q, ng, nc);
            for (g = 0; g < ng; g++) {
                const float m = 1.001f * ends[ch][g] + w2 * q[g] + add;
                if (m > low && !(before[g] >= m && after[g + 1] >= m))
                    lim_peak4(l, x + 4 * g, pk + 4 * g);
            }
        }
        memmove(x, x + n, (size_t)keep * sizeof *x);
    }
}

/* n trames (LIM_BLK au plus), en place ; à appeler seulement en service ou en fondu ; ceil : plafond. Renvoie la plus forte réduction du
 * bloc (0 à 1). */
static inline double lim_block(lim_t *l, int on, double ceil, double fs, double *y0, double *y1, int n)
{
    const uint32_t m = LIM_RING - 1;
    const double kr = 1.0 - exp(-1.0 / (LIM_REL * fs)), m0 = l->mix, step = n / (0.020 * fs), one = LIM_ONE;
    const long hold = (long)(LIM_HOLD * fs);
    float pk[LIM_BLK + 4];
    uint32_t nm, win;
    double m1, low = 1.0;
    int i;

    if (m0 == 0.0 && l->warm == 0)
        lim_init(l, fs, 0);
    nm = (uint32_t)l->n - 1;
    win = l->win;
    m1 = !on ? fmax(0.0, m0 - step) : m0 > 0.0 || l->warm > (long)l->delay ? fmin(1.0, m0 + step) : 0.0;
    if (!on && m1 == 0.0)
        l->warm = 0;
    else if (l->warm <= (long)l->delay)
        l->warm += n;
    lim_peaks(l, ceil, y0, y1, n, pk);
    for (i = 0; i < n; i++) {
        const uint32_t w = l->w++, o = (w - l->delay) & m;
        const double a = y0[i], b = y1[i], mx = m0 == 1.0 && m1 == 1.0 ? 1.0 : m0 + (m1 - m0) * ((i + 1.0) / n);
        const double p = pk[i];
        double g = 1.0;
        if (p > ceil && !l->busy)
            l->busy = win + 1;
        l->zeros = fmax(fabs(a), fabs(b)) < 1e-12 ? l->zeros + 1 : 0;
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
