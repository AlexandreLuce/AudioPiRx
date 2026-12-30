/*
 * fx.h : filtre résonant, écho et réverbération d'AudioPiRx, repris d'AudioPiTx (mêmes réglages, mêmes clés de
 * fichier, mêmes plugins « Filtre résonant » et « Écho et réverbération »). Inclus par eq.h, après eq_t.
 *
 * Chaîne d'une zone : égaliseur paramétrique -> 10 bandes -> filtre 1 -> filtre 2 -> sirène (siren.h) -> délai
 * analogique (delay.h) -> écho -> réverbération -> limiteur (limiter.h). Plugin « Mixage » en service : les effets sont en
 * départ et retour (mixer.h), à la place de cette suite.
 *
 * Filtre résonant : filtre à variables d'état à intégrateurs trapézoïdaux (A. Simper, « Linear trapezoidal
 * integrated SVF ») : même réponse que les passe-bas, passe-haut et passe-bande du « Audio EQ Cookbook », mais son
 * état reste juste quand les coefficients changent à chaque instant : balayer la fréquence ou la résonance ne fait ni
 * clic ni instabilité, même à Q 12. 24 dB par octave : deux étages, Q de Butterworth pour le premier, résonance sur
 * le second.
 * Deux filtres en série, chacun avec type, pente, fréquence, résonance, gain, bypass et kill. Le kill retire la bande
 * que le filtre laisse passer, façon isolateur de DJ : passe-bas -> passe-haut de même pente et de même fréquence,
 * passe-haut -> passe-bas, passe-bande -> réjecteur de même largeur. Le filtre du kill est de Butterworth (sans la bosse
 * de la résonance) : une coupure franche, sans sifflement. Il n'est calculé que le kill enclenché (et le temps du
 * fondu) : il tourne d'abord FLT_KWARM s à blanc, puis un fondu de FLT_KFADE s passe du filtre au kill, sans clic. Kill
 * tenu : le filtre lui-même n'est plus calculé (il ne s'entend pas) ; au relâchement, il tourne de même à blanc avant le
 * fondu inverse. Un kill tenu ne coûte donc pas plus que le filtre.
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

enum { FLT_LP, FLT_HP, FLT_BP, FLT_NOTCH };             /* FLT_NOTCH : kill du passe-bande seulement */
#define FLT_QMAX     12.0               /* Q à 100 % de résonance : bosse de +21,6 dB en passe-bas et passe-haut */
#define FLT_SUB      32                 /* trames entre deux calculs des coefficients du filtre */
#define FLT_KWARM    0.006              /* s de calcul à blanc avant un fondu du kill */
#define FLT_KFADE    0.012              /* s : fondu entre le filtre et son kill */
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
        else if (type == FLT_BP) { xl[i] = k * lv1; xr[i] = k * rv1; }
        else                     { xl[i] = u - k * lv1; xr[i] = v - k * rv1; }
    }
    sl->s1 = l1; sl->s2 = l2;
    sr->s1 = r1; sr->s2 = r2;
}

typedef struct { int bypass, type, slope, kill; double freq, res, gain; } fset_t;
typedef struct {
    fset_t cur;                 /* réglage appliqué (fréquence, résonance, gain lissés) */
    svs_t  st[2][2];            /* état [voie][étage] */
    svs_t  kst[2][2];           /* état du filtre du kill */
    svf_t  c[2], kc[2];         /* coefficients des deux étages, et du kill */
    double mix;                 /* 0 = bypass (ou changement de type en cours), 1 = filtre */
    double kmix;                /* 0 = filtre, 1 = kill */
    double glin;                /* gain linéaire appliqué en fin de tranche précédente */
    long   kwarm;               /* trames calculées à blanc par le filtre du kill */
    long   mwarm;               /* trames calculées par le filtre lui-même depuis sa remise en route (kill relâché) */
    int    dirty;               /* coefficients à recalculer */
} fltu_t;

/* Réglages du filtre i (0 ou 1). */
static inline fset_t fset(const eq_t *e, int i)
{
    if (i == 0)
        return (fset_t){ e->flt_bypass, e->flt_type, e->flt_slope, e->flt_kill, e->flt_freq, e->flt_res, e->flt_gain };
    return (fset_t){ e->flt2_bypass, e->flt2_type, e->flt2_slope, e->flt2_kill, e->flt2_freq, e->flt2_res, e->flt2_gain };
}

/* Au repos : réglages pris tels quels, états à zéro (le filtre entrera en fondu ; voir fltu_seat). */
static inline void fltu_rest(fltu_t *u, const fset_t *t)
{
    memset(u, 0, sizeof *u);
    u->cur = *t;
    u->mwarm = 1000000000L;
    u->glin = pow(10.0, t->gain / 20.0);
    u->dirty = 1;
}

/* Au repos, mais déjà en place si le filtre est en service (on : plugin activé) : le son qui arrive y passe sans fondu. */
static inline void fltu_seat(fltu_t *u, const fset_t *t, int on)
{
    fltu_rest(u, t);
    u->mix = on && !t->bypass ? 1.0 : 0.0;
    u->kmix = u->mix != 0.0 && t->kill ? 1.0 : 0.0;
    u->kwarm = u->kmix != 0.0 ? 1000000000L : 0;
    u->mwarm = u->kmix != 0.0 ? 0 : 1000000000L;
}

static inline void fltu_design(fltu_t *u, double fs)
{
    double q[2];
    flt_q(u->cur.type, u->cur.slope, u->cur.res, q);
    u->c[0] = svf_coef(fs, u->cur.freq, q[0]);
    u->c[1] = svf_coef(fs, u->cur.freq, q[1]);
    if (u->cur.type == FLT_BP) {                     /* réjecteur : même largeur que le passe-bande */
        u->kc[0] = u->kc[1] = u->c[0];
    } else {
        flt_q(u->cur.type, u->cur.slope, 0.0, q);
        u->kc[0] = svf_coef(fs, u->cur.freq, q[0]);
        u->kc[1] = svf_coef(fs, u->cur.freq, q[1]);
    }
    u->dirty = 0;
}

/* Un filtre sur n trames (EQ_BLK au plus), en place. on : plugin activé. Renvoie 1 s'il a modifié le son. */
static inline int flt_unit(fltu_t *u, const fset_t *t, int on, double fs, double *y0, double *y1, int n)
{
    const double ks = 1.0 - exp(-FLT_SUB / (0.010 * fs)), fstep = n / (0.020 * fs), kstep = n / (FLT_KFADE * fs);
    const long warm = (long)(FLT_KWARM * fs);
    double x[2][EQ_BLK], w[2][EQ_BLK], *y[2] = { y0, y1 }, f0 = u->mix, f1, k0, k1;
    int want = on && !t->bypass, retype, kw, kon, mon, s0, ch, i;

    if (f0 == 0.0) {
        if (!want) {                                 /* hors service : pas calculé, repartira des réglages du moment */
            if (u->cur.type >= 0) {
                fltu_rest(u, t);
                u->cur.type = -1;
            }
            return 0;
        }
        if (u->cur.type != t->type || u->cur.slope != t->slope)
            fltu_rest(u, t);
    }
    /* type ou pente changés : le filtre repasse par le bypass (fondu de 20 ms vers le son qui lui arrive), change,
     * puis revient */
    retype = u->cur.type != t->type || u->cur.slope != t->slope;
    f1 = want && !retype ? fmin(1.0, f0 + fstep) : fmax(0.0, f0 - fstep);
    kw = t->kill && want && !retype;
    k0 = u->kmix;
    if (kw)
        k1 = u->kwarm >= warm ? fmin(1.0, k0 + kstep) : k0;
    else                                             /* relâché : le filtre se réchauffe d'abord s'il était arrêté */
        k1 = k0 == 1.0 && u->mwarm < warm ? k0 : fmax(0.0, k0 - kstep);
    kon = kw || k0 != 0.0 || k1 != 0.0;              /* filtre du kill calculé */
    mon = !(kw && k0 == 1.0 && k1 == 1.0);           /* filtre lui-même calculé (pas pendant un kill tenu) */
    if (!kon) {
        memset(u->kst, 0, sizeof u->kst);
        u->kwarm = 0;
    }
    if (!mon) {
        memset(u->st, 0, sizeof u->st);
        u->mwarm = 0;
    }
    for (ch = 0; ch < 2; ch++) {
        memcpy(x[ch], y[ch], (size_t)n * sizeof(double));
        if (kon)
            memcpy(w[ch], y[ch], (size_t)n * sizeof(double));
    }
    for (s0 = 0; s0 < n; s0 += FLT_SUB) {
        const int len = n - s0 < FLT_SUB ? n - s0 : FLT_SUB, two = u->cur.slope, type = u->cur.type;
        double gl0 = u->glin, gl1;
        if (fx_approach_log(&u->cur.freq, t->freq, ks) | fx_approach(&u->cur.res, t->res, ks, 0.01))
            u->dirty = 1;
        if (fx_approach(&u->cur.gain, t->gain, ks, 0.005))
            u->glin = pow(10.0, u->cur.gain / 20.0);
        gl1 = u->glin;
        if (u->dirty)
            fltu_design(u, fs);
        if (mon) {
            svf_block2(&u->c[0], type, &u->st[0][0], &u->st[1][0], x[0] + s0, x[1] + s0, len);
            if (two)
                svf_block2(&u->c[1], type, &u->st[0][1], &u->st[1][1], x[0] + s0, x[1] + s0, len);
        }
        if (kon) {
            const int kt = type == FLT_LP ? FLT_HP : type == FLT_HP ? FLT_LP : FLT_NOTCH;
            svf_block2(&u->kc[0], kt, &u->kst[0][0], &u->kst[1][0], w[0] + s0, w[1] + s0, len);
            if (two && kt != FLT_NOTCH)
                svf_block2(&u->kc[1], kt, &u->kst[0][1], &u->kst[1][1], w[0] + s0, w[1] + s0, len);
            if (k0 == 1.0 && k1 == 1.0)              /* kill seul (tenu, ou filtre qui se réchauffe) */
                for (ch = 0; ch < 2; ch++)
                    memcpy(x[ch] + s0, w[ch] + s0, (size_t)len * sizeof(double));
            else
                for (ch = 0; ch < 2; ch++)
                    for (i = s0; i < s0 + len; i++)
                        x[ch][i] += (w[ch][i] - x[ch][i]) * (k0 + (k1 - k0) * (i + 1.0) / n);
        }
        if (gl0 == gl1 && f0 == 1.0 && f1 == 1.0)    /* cas courant : réglage stable, filtre en service */
            for (ch = 0; ch < 2; ch++)
                for (i = s0; i < s0 + len; i++)
                    y[ch][i] = x[ch][i] * gl1;
        else
            for (ch = 0; ch < 2; ch++)
                for (i = s0; i < s0 + len; i++) {
                    const double g = gl0 + (gl1 - gl0) * (i - s0 + 1.0) / len, mx = f0 + (f1 - f0) * (i + 1.0) / n;
                    y[ch][i] += (x[ch][i] * g - y[ch][i]) * mx;
                }
    }
    if (kw && u->kwarm < warm)
        u->kwarm += n;
    if (mon && u->mwarm < warm)
        u->mwarm += n;
    u->mix = f1;
    u->kmix = k1;
    return 1;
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

/* Écho sur n trames : in (gauche, droite) y entre, son retour s'ajoute à y ; in et y sont le même son (effets en série)
 * ou deux sons distincts (mixage). send_t : envoi demandé (0 à 1, voir fx_send). 1 si le son a été traité.
 * silent : rien n'arrive (trames nulles) ; une fois les répétitions éteintes, l'écho s'arrête aussi, envoi ouvert,
 * et repart au premier son (lignes vides, envoi rouvert en 10 ms). */
static inline int echo_block(fx_t *x, const eq_t *t, double fs, double *const in[2], double *const y[2], int n, double send_t,
                             int silent)
{
    const double ks = 1.0 - exp(-FX_SUB / (0.010 * fs)), kd = 1.0 - exp(-FX_SUB / (0.050 * fs));
    const double fade = FX_SUB / (0.020 * fs);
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
            const double xl = in[0][s0 + i], xr = in[1][s0 + i], dd = d0 == d1 ? d0 : d0 + (d1 - d0) * u;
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
            y[0][s0 + i] += o * tl;
            y[1][s0 + i] += o * tr;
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

/* Réverbération sur n trames : in, y et send_t comme pour l'écho. 1 si le son a été traité. silent : comme pour
 * l'écho, la réverbération s'arrête une fois la traîne éteinte et repart au premier son (répétitions du délai ou de l'écho
 * comprises : l'appelant ne la dit pas « silent » tant qu'il en vient). */
static inline int rev_block(fx_t *x, const eq_t *t, double fs, double *const in[2], double *const y[2], int n, double send_t,
                            int silent)
{
    const double ks = 1.0 - exp(-FX_SUB / (0.010 * fs)), kd = 1.0 - exp(-FX_SUB / (0.050 * fs));
    const double fade = FX_SUB / (0.020 * fs), sc = rev_scale(t->rev_size) * fs / 1000.0;
    const double pre_t = fmax(1.0, round(t->rev_pre * fs / 1000.0)), H = 0.35355339059327373;
    double peak = 0.0, lt[REV_N];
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
                l->buf[(l->w + j) & l->mask] = (float)((e0 + (e1 - e0) * (j + 1) * inv) * in[c][s0 + j]);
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
