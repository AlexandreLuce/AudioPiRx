/*
 * fx.h : filtre résonant, écho et réverbération d'AudioPiRx, repris d'AudioPiTx (mêmes réglages, mêmes clés de
 * fichier, mêmes plugins « Filtre résonant » et « Écho et réverbération »). Inclus par eq.h, après eq_t.
 *
 * Chaîne d'une zone : égaliseur paramétrique -> 10 bandes -> filtre résonant -> écho -> réverbération.
 *
 * Filtre résonant : filtre à variables d'état à intégrateurs trapézoïdaux (A. Simper, « Linear trapezoidal
 * integrated SVF ») : même réponse que les passe-bas, passe-haut et passe-bande du « Audio EQ Cookbook », mais son
 * état reste juste quand les coefficients changent à chaque instant : balayer la fréquence ou la résonance ne fait ni
 * clic ni instabilité, même à Q 12. 24 dB par octave : deux étages, Q de Butterworth pour le premier, résonance sur
 * le second.
 *
 * Écho et réverbération : le son direct passe toujours à 0 dB ; chaque effet y ajoute son « retour ».
 * - Niveaux : des envois. Bypass ou niveau ramené à zéro, plus rien n'entre dans l'effet mais ce qui y est déjà
 *   s'éteint naturellement. Une fois la traîne sous le demi-bit de poids faible (2^-25) pendant un tour complet de
 *   l'effet, plus rien n'est calculé : la sortie redevient identique au bit près (au plus 30 s après l'arrêt de
 *   l'envoi ; au-delà, la traîne est coupée par un fondu de 20 ms). Plugin désactivé : retours coupés en 20 ms.
 * - Lignes à retard en float, réservées au démarrage (≈ 1,2 Mo par zone à 48 kHz ; pages touchées seulement une
 *   fois l'effet en service). Remise à zéro sans tout effacer : une ligne lit 0 au-delà de ce qu'elle a reçu.
 * - Écho « à bande » : changer le temps fait glisser la tête de lecture (vitesse entre 0,5 et 1,5 fois la normale) ;
 *   tonalité : passe-bas à un pôle sur chaque répétition ; ping-pong : son mono à gauche, répétitions croisées.
 * - Réverbération : pré-délai, 4 diffuseurs passe-tout par voie, puis réseau de 8 lignes bouclées par une matrice de
 *   Hadamard (sans perte), 37 à 85 ms à taille 100 %. La durée réglée est la vraie RT60 aux basses fréquences ; un
 *   passe-bas par ligne la raccourcit à 4 kHz selon l'amortissement. Sortie normalisée : changer la durée ne change
 *   pas le niveau de la traîne.
 */
#ifndef FX_H
#define FX_H

#include <stdint.h>

enum { FLT_LP, FLT_HP, FLT_BP };
#define FLT_QMAX     12.0               /* Q à 100 % de résonance : bosse de +21,6 dB en passe-bas et passe-haut */
#define FLT_SUB      32                 /* trames entre deux calculs des coefficients du filtre */
#define ECHO_MIN_MS  10.0
#define ECHO_MAX_MS  2000.0
#define REV_PRE_MAX  250.0              /* pré-délai de la réverbération, ms */
#define FX_SUB       32                 /* trames entre deux mises à jour des réglages lissés */
#define FX_QUIET     (1.0 / 33554432.0) /* 2^-25 : traîne sous le demi-bit de poids faible, considérée éteinte */
#define FX_TRAIL_S   30.0               /* traîne la plus longue après l'arrêt de l'envoi, s */
#define REV_N        8                  /* lignes de la réverbération */
#define REV_FREF     4000.0             /* fréquence où l'amortissement est défini, Hz */
#define REV_DAMP_MAX 0.92               /* amortissement 100 % : RT60 à 4 kHz = 8 % de la durée */
#define REV_OUT      0.425              /* énergie de la traîne = celle du son qui y entre (mesuré) */

static const double REV_LEN_MS[REV_N] = { 37.3, 41.9, 47.3, 53.1, 59.5, 67.1, 75.7, 85.1 };
static const double REV_AP_MS[2][4] = { { 4.77, 3.60, 12.73, 9.31 }, { 5.03, 3.83, 13.37, 9.79 } };
static const double REV_AP_G[4] = { 0.75, 0.75, 0.625, 0.625 };

/* ------------------------------------------------------------------ Lissage */

static inline int fx_approach(double *c, double t, double k, double eps)
{
    if (*c == t)
        return 0;
    *c = fabs(t - *c) <= eps ? t : *c + (t - *c) * k;
    return 1;
}

static inline int fx_approach_log(double *c, double t, double k)
{
    double lc, lt;
    if (*c == t)
        return 0;
    lc = log(*c);
    lt = log(t);
    *c = fabs(lt - lc) < 1e-4 ? t : exp(lc + (lt - lc) * k);
    return 1;
}

/* Retard qui rejoint sa cible comme une bande qui accélère ou ralentit : approche exponentielle (k), vitesse de
 * lecture limitée entre 0,5 et 1,5 fois la normale (len trames). */
static inline double fx_glide(double cur, double tgt, int len, double k)
{
    double step, lim = 0.5 * len;
    if (cur == tgt)
        return cur;
    step = (tgt - cur) * k;
    step = step > lim ? lim : step < -lim ? -lim : step;
    cur += step;
    return fabs(tgt - cur) < 0.002 ? tgt : cur;
}

/* ------------------------------------------------------------------ Filtre résonant */

typedef struct { double a1, a2, a3, k; } svf_t;
typedef struct { double s1, s2; } svs_t;

static inline svf_t svf_coef(double fs, double f, double q)
{
    double g = tan(M_PI * f / fs), k = 1.0 / q, a1 = 1.0 / (1.0 + g * (g + k));
    return (svf_t){ a1, g * a1, g * g * a1, k };
}

/* Q de chaque étage pour une résonance r (0 à 100 %) : à 0 %, Butterworth sans bosse (0,71 pour un étage ; 0,54 et
 * 1,31 pour deux) ; à 100 %, FLT_QMAX. Passe-bande : du plus large (Q 0,71) au plus étroit. */
static inline void flt_q(int type, int slope, double r, double q[2])
{
    double t = r / 100.0;
    if (type != FLT_BP && slope) {
        q[0] = 0.5411961;
        q[1] = 1.3065630 * pow(FLT_QMAX / 1.3065630, t);
    } else
        q[0] = q[1] = M_SQRT1_2 * pow(FLT_QMAX / M_SQRT1_2, t);
}

/* Un étage sur n trames des deux voies, en place. Passe-bande normalisé (0 dB au centre). */
static inline void svf_block2(const svf_t *c, int type, svs_t *sl, svs_t *sr, double *xl, double *xr, int n)
{
    const double a1 = c->a1, a2 = c->a2, a3 = c->a3, k = c->k;
    double l1 = sl->s1, l2 = sl->s2, r1 = sr->s1, r2 = sr->s2;
    int i;
    for (i = 0; i < n; i++) {
        double u = xl[i], v = xr[i];
        double lv3 = u - l2, rv3 = v - r2;
        double lv1 = a1 * l1 + a2 * lv3, rv1 = a1 * r1 + a2 * rv3;
        double lv2 = l2 + a2 * l1 + a3 * lv3, rv2 = r2 + a2 * r1 + a3 * rv3;
        l1 = 2 * lv1 - l1; r1 = 2 * rv1 - r1;
        l2 = 2 * lv2 - l2; r2 = 2 * rv2 - r2;
        if (type == FLT_LP)      { xl[i] = lv2; xr[i] = rv2; }
        else if (type == FLT_HP) { xl[i] = u - k * lv1 - lv2; xr[i] = v - k * rv1 - rv2; }
        else                     { xl[i] = k * lv1; xr[i] = k * rv1; }
    }
    sl->s1 = l1; sl->s2 = l2;
    sr->s1 = r1; sr->s2 = r2;
}

/* ------------------------------------------------------------------ Lignes à retard */

typedef struct {
    float   *buf;
    uint32_t mask;              /* taille - 1 (puissance de 2) */
    uint32_t w;                 /* position de la prochaine écriture */
    uint32_t filled;            /* échantillons écrits depuis la remise à zéro (au-delà : la ligne lit 0) */
} dline_t;

static inline double dl_tap(const dline_t *l, uint32_t i) { return i <= l->filled ? l->buf[(l->w - i) & l->mask] : 0.0; }

/* Lecture à un retard fractionnaire d >= 1 (interpolation linéaire ; exacte si d est entier). */
static inline double dl_read(const dline_t *l, double d)
{
    uint32_t i = (uint32_t)d;
    double f = d - i, a = dl_tap(l, i);
    return f == 0.0 ? a : a + (dl_tap(l, i + 1) - a) * f;
}

static inline void dl_write(dline_t *l, double v)
{
    l->buf[l->w & l->mask] = (float)v;
    l->w++;
    if (l->filled <= l->mask)
        l->filled++;
}

static inline uint32_t fx_pow2(double n)
{
    uint32_t s = 16;
    while (s < n && s < (1u << 28))
        s <<= 1;
    return s;
}

/* ------------------------------------------------------------------ Écho et réverbération */

typedef struct {
    int      ok;                /* mémoire réservée (sinon : écho et réverbération indisponibles) */
    float   *mem;
    /* écho */
    int      eact;              /* en calcul ; sinon lignes considérées vides */
    dline_t  el[2];
    double   emax, ed;          /* retard le plus long possible, retard appliqué (trames) */
    double   es[2];             /* tonalité : état du passe-bas de chaque voie */
    double   esend, eout, eping, efb, etone;   /* valeurs appliquées (lissées) */
    long     equiet, etrail;
    int      esil;              /* arrêté faute de son, envoi ouvert : repart avec l'envoi en place (sans rampe) */
    /* réverbération */
    int      ract;
    dline_t  rp[2], ra[2][4], rl[REV_N];
    uint32_t rad[2][4];
    double   rlen[REV_N], rpre, rs[REV_N], rka[REV_N], rkb[REV_N], rn;
    double   rsend, rout, rtime, rdamp;
    long     rquiet, rtrail;
    int      rdirty, rsil;
} fx_t;

static inline double rev_scale(double size) { return 0.2 + 0.8 * size / 100.0; }

static inline void fx_alloc(fx_t *x, double fs)
{
    uint32_t se = fx_pow2(ECHO_MAX_MS * fs / 1000.0 + 4), sp = fx_pow2(REV_PRE_MAX * fs / 1000.0 + FX_SUB + 4);
    uint32_t sl = fx_pow2(REV_LEN_MS[REV_N - 1] * fs / 1000.0 + FX_SUB + 4), sa[2][4];
    size_t total = 2 * (size_t)se + 2 * (size_t)sp + REV_N * (size_t)sl, off = 0;
    int c, k, i;
    memset(x, 0, sizeof *x);
    for (c = 0; c < 2; c++)
        for (k = 0; k < 4; k++) {
            x->rad[c][k] = (uint32_t)fmax(1.0, round(REV_AP_MS[c][k] * fs / 1000.0));
            sa[c][k] = fx_pow2(x->rad[c][k] + 2);
            total += sa[c][k];
        }
    x->mem = calloc(total, sizeof(float));           /* pages vierges : rien de résident avant usage */
    if (!x->mem)
        return;
#define FX_LINE(l, s) do { (l).buf = x->mem + off; (l).mask = (s) - 1; off += (s); } while (0)
    for (c = 0; c < 2; c++) {
        FX_LINE(x->el[c], se);
        FX_LINE(x->rp[c], sp);
        for (k = 0; k < 4; k++)
            FX_LINE(x->ra[c][k], sa[c][k]);
    }
    for (i = 0; i < REV_N; i++)
        FX_LINE(x->rl[i], sl);
#undef FX_LINE
    x->emax = se - 2;
    x->ok = 1;
}

static inline void fx_free(fx_t *x)
{
    free(x->mem);
    x->mem = NULL;
    x->ok = 0;
}

/* Envoi demandé vers un effet (0 à 1) : coupé en bypass et quand le plugin est désactivé. */
static inline double fx_send(const eq_t *t, double level) { return t->fx_on && !t->fx_bypass ? level / 100.0 : 0.0; }

static inline int fx_active(const fx_t *x, const eq_t *t)
{
    return x->ok && (x->eact || x->ract || fx_send(t, t->echo_level) > 0.0 || fx_send(t, t->rev_level) > 0.0);
}

static inline int fx_running(const fx_t *x) { return x->ok && (x->eact || x->ract); }

/* Écho sur n trames (y0 gauche, y1 droite, en place) : son direct, plus le retour. 1 si le son a été traité.
 * silent : rien n'arrive (trames nulles) ; une fois les répétitions éteintes, l'écho s'arrête aussi, envoi ouvert,
 * et repart au premier son (lignes vides, envoi rouvert en 10 ms). */
static inline int echo_block(fx_t *x, const eq_t *t, double fs, double *y0, double *y1, int n, int silent)
{
    const double ks = 1.0 - exp(-FX_SUB / (0.010 * fs)), kd = 1.0 - exp(-FX_SUB / (0.050 * fs));
    const double fade = FX_SUB / (0.020 * fs), send_t = fx_send(t, t->echo_level);
    const double dt = dsp_clamp(round(t->echo_time * fs / 1000.0), 1.0, x->emax);
    double peak = 0.0;
    int out_t, s0, i;

    if (!x->eact) {
        if (send_t <= 0.0 || silent) {
            x->esil = send_t > 0.0;
            return 0;
        }
        x->eact = 1;                                 /* départ : lignes vides, réglages pris tels quels */
        x->el[0].filled = x->el[1].filled = 0;
        x->es[0] = x->es[1] = 0.0;
        x->ed = dt;
        x->esend = x->esil ? send_t : 0.0;           /* après un silence : le son commence, pas de rampe */
        x->esil = 0;
        x->eout = 1.0;
        x->eping = t->echo_ping;
        x->equiet = x->etrail = 0;
        x->efb = t->echo_fb;
        x->etone = t->echo_tone;
    }
    x->etrail = x->esend == 0.0 && send_t == 0.0 ? x->etrail + n : 0;
    out_t = t->fx_on && x->etrail < FX_TRAIL_S * fs;
    for (s0 = 0; s0 < n; s0 += FX_SUB) {
        const int len = n - s0 < FX_SUB ? n - s0 : FX_SUB;
        const double e0 = x->esend, o0 = x->eout, p0 = x->eping, d0 = x->ed, inv = 1.0 / len;
        double e1, o1, p1, d1, fb, g;
        fx_approach(&x->esend, send_t, ks, 0.0005);
        e1 = x->esend;
        o1 = x->eout = out_t ? fmin(1.0, o0 + fade) : fmax(0.0, o0 - fade);
        p1 = x->eping = t->echo_ping ? fmin(1.0, p0 + fade) : fmax(0.0, p0 - fade);
        d1 = x->ed = fx_glide(d0, dt, len, kd);
        fx_approach(&x->efb, t->echo_fb, ks, 0.01);
        fx_approach_log(&x->etone, t->echo_tone, ks);
        fb = x->efb / 100.0;
        g = tan(M_PI * x->etone / fs);
        g /= 1.0 + g;
        for (i = 0; i < len; i++) {
            const double u = (i + 1) * inv, es = e0 + (e1 - e0) * u, p = p0 + (p1 - p0) * u, o = o0 + (o1 - o0) * u;
            const double xl = y0[s0 + i], xr = y1[s0 + i], dd = d0 == d1 ? d0 : d0 + (d1 - d0) * u;
            double tl = dl_read(&x->el[0], dd), tr = dl_read(&x->el[1], dd), v, wl, wr;
            v = (tl - x->es[0]) * g; tl = v + x->es[0]; x->es[0] = tl + v;   /* tonalité : passe-bas trapézoïdal */
            v = (tr - x->es[1]) * g; tr = v + x->es[1]; x->es[1] = tr + v;
            wl = es * xl + fb * tl;
            wr = es * xr + fb * tr;
            if (p != 0.0) {                          /* ping-pong : son mono à gauche, répétitions croisées */
                wl += (es * 0.5 * (xl + xr) + fb * tr - wl) * p;
                wr += (fb * tl - wr) * p;
            }
            dl_write(&x->el[0], wl);
            dl_write(&x->el[1], wr);
            y0[s0 + i] = xl + o * tl;
            y1[s0 + i] = xr + o * tr;
            v = fmax(fabs(tl), fabs(tr));
            if (v > peak)
                peak = v;
        }
    }
    if (((x->esend == 0.0 && send_t == 0.0) || silent) && peak < FX_QUIET)
        x->equiet += n;
    else
        x->equiet = 0;
    if (x->eout == 0.0 || x->equiet > x->ed + n) {
        x->eact = 0;
        x->esil = silent && send_t > 0.0;
    }
    return 1;
}

/* Gain et amortissement de chaque ligne d'après sa longueur, la durée et l'amortissement lissés. */
static inline void rev_coefs(fx_t *x, double fs)
{
    const double T = x->rtime, Th = T * (1.0 - REV_DAMP_MAX * x->rdamp / 100.0);
    const double c = cos(2.0 * M_PI * fmin(REV_FREF, 0.4 * fs) / fs);
    double g2 = 0.0;
    int i;
    for (i = 0; i < REV_N; i++) {
        const double L = x->rlen[i] / fs, g = pow(10.0, -3.0 * L / T);   /* -60 dB en T secondes */
        const double m = pow(10.0, -3.0 * L * (1.0 / Th - 1.0 / T));     /* atténuation de plus à 4 kHz, par tour */
        double b = 0.0;
        if (m < 0.999999) {                          /* passe-bas (1 - b) / (1 - b z^-1) : |H(4 kHz)| = m */
            const double m2 = m * m, p = 1.0 - m2 * c, q = 1.0 - m2;
            b = fmin(0.9999, (p - sqrt(fmax(0.0, p * p - q * q))) / q);
        }
        x->rka[i] = g * (1.0 - b);
        x->rkb[i] = b;
        g2 += g * g;
    }
    g2 /= REV_N;
    x->rn = REV_OUT * sqrt((1.0 - g2) / g2);
    x->rdirty = 0;
}

static inline void rev_clear(dline_t *l) { memset(l->buf, 0, (l->mask + 1) * sizeof(float)); }

/* t[j] = échantillon écrit (d0 + (d1 - d0) (j + 1) / len) écritures avant w + j ; retard entier constant : sans
 * interpolation. */
static inline void rl_read(const dline_t *l, double d0, double d1, int len, double *t)
{
    const float *b = l->buf;
    const uint32_t m = l->mask, w = l->w;
    int j;
    if (d0 == d1 && d0 == floor(d0)) {
        const uint32_t k = (uint32_t)d0;
        for (j = 0; j < len; j++)
            t[j] = b[(w + j - k) & m];
    } else
        for (j = 0; j < len; j++) {
            const double dd = d0 + (d1 - d0) * (j + 1) / len;
            const uint32_t k = (uint32_t)dd;
            const double f = dd - k, a = b[(w + j - k) & m];
            t[j] = a + (b[(w + j - k - 1) & m] - a) * f;
        }
}

/* Réverbération sur n trames (en place) : son direct, plus le retour. 1 si le son a été traité. silent : comme
 * pour l'écho, la réverbération s'arrête une fois la traîne éteinte et repart au premier son. */
static inline int rev_block(fx_t *x, const eq_t *t, double fs, double *y0, double *y1, int n, int silent)
{
    const double ks = 1.0 - exp(-FX_SUB / (0.010 * fs)), kd = 1.0 - exp(-FX_SUB / (0.050 * fs));
    const double fade = FX_SUB / (0.020 * fs), send_t = fx_send(t, t->rev_level), sc = rev_scale(t->rev_size) * fs / 1000.0;
    const double pre_t = fmax(1.0, round(t->rev_pre * fs / 1000.0)), H = 0.35355339059327373;
    double peak = 0.0, lt[REV_N], *y[2] = { y0, y1 };
    int out_t, s0, i, j, k, c;

    for (i = 0; i < REV_N; i++)
        lt[i] = round(REV_LEN_MS[i] * sc);
    if (!x->ract) {
        if (send_t <= 0.0 || silent) {
            x->rsil = send_t > 0.0;
            return 0;
        }
        x->ract = 1;                                 /* départ : lignes effacées, réglages pris tels quels */
        for (i = 0; i < REV_N; i++) {
            rev_clear(&x->rl[i]);
            x->rs[i] = 0.0;
            x->rlen[i] = lt[i];
        }
        for (c = 0; c < 2; c++) {
            rev_clear(&x->rp[c]);
            for (k = 0; k < 4; k++)
                rev_clear(&x->ra[c][k]);
        }
        x->rpre = pre_t;
        x->rsend = x->rsil ? send_t : 0.0;
        x->rsil = 0;
        x->rout = 1.0;
        x->rquiet = x->rtrail = 0;
        x->rtime = t->rev_time;
        x->rdamp = t->rev_damp;
        x->rdirty = 1;
    }
    x->rtrail = x->rsend == 0.0 && send_t == 0.0 ? x->rtrail + n : 0;
    out_t = t->fx_on && x->rtrail < FX_TRAIL_S * fs;
    for (s0 = 0; s0 < n; s0 += FX_SUB) {
        const int len = n - s0 < FX_SUB ? n - s0 : FX_SUB;
        const double e0 = x->rsend, o0 = x->rout, p0 = x->rpre, inv = 1.0 / len;
        double e1, o1, p1, u[2][FX_SUB], tp[REV_N][FX_SUB];
        fx_approach(&x->rsend, send_t, ks, 0.0005);
        e1 = x->rsend;
        o1 = x->rout = out_t ? fmin(1.0, o0 + fade) : fmax(0.0, o0 - fade);
        p1 = x->rpre = fx_glide(p0, pre_t, len, kd);
        if (fx_approach_log(&x->rtime, t->rev_time, ks) | fx_approach(&x->rdamp, t->rev_damp, ks, 0.01))
            x->rdirty = 1;
        /* 1. pré-délai : la tranche est écrite, puis lue (retard d'au moins une trame) */
        for (c = 0; c < 2; c++) {
            dline_t *l = &x->rp[c];
            for (j = 0; j < len; j++)
                l->buf[(l->w + j) & l->mask] = (float)((e0 + (e1 - e0) * (j + 1) * inv) * y[c][s0 + j]);
            rl_read(l, p0, p1, len, u[c]);
            l->w += len;
        }
        /* 2. diffuseurs passe-tout */
        for (c = 0; c < 2; c++)
            for (k = 0; k < 4; k++) {
                dline_t *l = &x->ra[c][k];
                const double g = REV_AP_G[k];
                const uint32_t D = x->rad[c][k], m = l->mask, w = l->w;
                float *b = l->buf;
                for (j = 0; j < len; j++) {
                    const double z = b[(w + j - D) & m], v = u[c][j] + g * z;
                    b[(w + j) & m] = (float)v;
                    u[c][j] = z - g * v;
                }
                l->w += len;
            }
        /* 3. sortie des lignes (lues avant d'être écrites : chacune est plus longue qu'une tranche) */
        for (i = 0; i < REV_N; i++) {
            const double l0 = x->rlen[i];
            if (l0 != lt[i]) {                       /* taille changée : la longueur glisse, gains recalculés */
                x->rlen[i] = fx_glide(l0, lt[i], len, kd);
                x->rdirty = 1;
            }
            rl_read(&x->rl[i], l0, x->rlen[i], len, tp[i]);
        }
        if (x->rdirty)
            rev_coefs(x, fs);
        for (i = 0; i < REV_N; i++) {
            const double a = x->rka[i], bb = x->rkb[i];
            double st = x->rs[i];
            for (j = 0; j < len; j++)
                tp[i][j] = st = a * tp[i][j] + bb * st;
            x->rs[i] = st;
        }
        /* 4. matrice de Hadamard 8 x 8 (rapide), écriture dans les lignes avec l'entrée, sortie */
        for (j = 0; j < len; j++) {
            const double o = (o0 + (o1 - o0) * (j + 1) * inv) * x->rn, pl = u[0][j], pr = u[1][j];
            const double a0 = tp[0][j] + tp[1][j], a1 = tp[0][j] - tp[1][j], a2 = tp[2][j] + tp[3][j], a3 = tp[2][j] - tp[3][j];
            const double a4 = tp[4][j] + tp[5][j], a5 = tp[4][j] - tp[5][j], a6 = tp[6][j] + tp[7][j], a7 = tp[6][j] - tp[7][j];
            const double b0 = a0 + a2, b2 = a0 - a2, b1 = a1 + a3, b3 = a1 - a3;
            const double b4 = a4 + a6, b6 = a4 - a6, b5 = a5 + a7, b7 = a5 - a7;
            const double h[REV_N] = { b0 + b4, b1 + b5, b2 + b6, b3 + b7, b0 - b4, b1 - b5, b2 - b6, b3 - b7 };
            for (i = 0; i < REV_N; i++) {
                dline_t *l = &x->rl[i];
                l->buf[(l->w + j) & l->mask] = (float)(h[i] * H + (i & 1 ? pr : pl));
            }
            y[0][s0 + j] += o * (tp[0][j] + tp[2][j] + tp[4][j] + tp[6][j]);
            y[1][s0 + j] += o * (tp[1][j] + tp[3][j] + tp[5][j] + tp[7][j]);
        }
        for (i = 0; i < REV_N; i++)
            x->rl[i].w += len;
        /* 5. plus rien n'entre : énergie restant dans l'effet, pour l'arrêter */
        if ((e0 == 0.0 && e1 == 0.0) || silent)
            for (j = 0; j < len; j++) {
                double e = u[0][j] * u[0][j] + u[1][j] * u[1][j];
                for (i = 0; i < REV_N; i++)
                    e += tp[i][j] * tp[i][j];
                if (e > peak)
                    peak = e;
            }
        else
            peak = 1.0;
    }
    if (((x->rsend == 0.0 && send_t == 0.0) || silent) && peak < FX_QUIET * FX_QUIET)
        x->rquiet += n;
    else
        x->rquiet = 0;
    if (x->rout == 0.0 || x->rquiet > x->rpre + 2.0 * x->rlen[REV_N - 1] + 50.0 * fs / 1000.0 + n) {
        x->ract = 0;
        x->rsil = silent && send_t > 0.0;
    }
    return 1;
}

#endif
