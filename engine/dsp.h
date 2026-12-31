/*
 * dsp.h : matrice de sortie d'AudioPiRx, sans ALSA (vérifiée par test_dsp.c sur n'importe quel PC).
 *
 * Entrées : de 1 à 4 zones, chacune le son stéréo (G, D) d'une source (par exemple zone 1 : Music Assistant par
 * Snapcast, zone 2 : le téléphone en Bluetooth), avec son propre volume. Elles alimentent de 2 à 8 voies de sortie
 * (DAC stéréo, DAC 8 voies, carte USB 7.1, S/PDIF en AC-3 5.1…). Chaque voie de sortie :
 *
 *   zone z, entrée G, D, ou M = (G + D) / 2, ou rien  ->  bande : passe-haut HP et / ou passe-bas LP (Linkwitz-Riley)
 *   -> subsonique facultatif -> gain, polarité -> retard (alignement des haut-parleurs) -> voie du DAC
 *
 * Exemples (modèles de la page web) : stéréo ; mono ; mono 2 voies (M grave / M aigu) ; 2.1 (G et D au-dessus de
 * la coupure, Sub = M en dessous) ; stéréo 2, 3 ou 4 voies actives (2 × 4 voies : 8 sorties) ; 2 à 4 zones
 * stéréo indépendantes (4 × 2 voies : 8 sorties).
 *
 * Filtres Linkwitz-Riley 12, 24 ou 48 dB/octave (LR2, LR4, LR8) : les voies voisines sont à −6 dB à la coupure et
 * leur somme est plate. En 3 ou 4 voies, chaque voie reçoit en plus, comme dans un filtre « en arbre », un
 * passe-tout aux coupures au-dessus de sa bande et un passe-haut aux coupures en dessous : la somme de toutes les
 * voies d'une même entrée reste plate (à 0,01 dB près), sans creux autour des coupures. Le moteur le fait seul,
 * d'après les coupures de toutes les voies qui partagent la même entrée de la même zone (« groupe »). En LR2, chaque passe-haut est
 * inversé d'office (sinon la somme a un trou à la coupure).
 *
 * Changements sans clic : volume, gains, polarités et fréquences glissent ; un changement de branchement (entrée,
 * nombre de filtres, retard, pente) fait un fondu au noir de 10 ms, puis le son revient en 10 ms.
 *
 * Échantillons : entiers 32 bits signés entrelacés (pleine échelle 2^31) ; entrée 2 × n_zones voies (G puis D de
 * chaque zone), sortie n_out voies.
 */
#ifndef DSP_H
#define DSP_H

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_SQRT1_2
#define M_SQRT1_2 0.70710678118654752440
#endif

#define DSP_MAX_OUT       8
#define DSP_MAX_ZONES     4
#define DSP_MAX_SEC       24         /* biquads par voie de sortie */
#define DSP_MAX_DELAY_MS  20.0       /* 6,9 m de différence de trajet */
#define DSP_GAIN_TC_MS    5.0
#define DSP_FADE_MS       10.0
#define DSP_BLK           256        /* trames calculées d'une tranche, voie par voie */
#define DSP_GLIDE         32         /* trames entre deux pas d'une fréquence de coupure qui glisse */
#define DSP_GLIDE_R       1.02       /* un pas : 2 % ; deux octaves en 47 ms à 48 kHz ; à 5 %, la somme des voies ondulait de 2 dB */

enum { SRC_OFF = -1, SRC_L = 0, SRC_R = 1, SRC_M = 2 };
enum { SEC_LP, SEC_HP, SEC_AP, SEC_SUB };

typedef struct {
    int    zone;                     /* 0 à DSP_MAX_ZONES - 1 */
    int    src;                      /* SRC_* */
    double hp, lp;                   /* bords de la bande, Hz ; 0 = sans */
    double gain_db;                  /* −24 à +12 */
    double delay_ms;                 /* 0 à DSP_MAX_DELAY_MS */
    int    invert;
    double subsonic;                 /* passe-haut 12 dB/oct hors groupe, Hz ; 0 = sans */
} dsp_out_t;

typedef struct {
    int       n_out;                 /* voies du DAC : 1 à DSP_MAX_OUT */
    int       n_zones;               /* zones (sources jouées en même temps) : 1 à DSP_MAX_ZONES */
    double    volume_db[DSP_MAX_ZONES];  /* volume de chaque zone, −80 à 0 ; −80 = coupé */
    int       slope;                 /* 12, 24 ou 48 dB/octave */
    dsp_out_t o[DSP_MAX_OUT];
} dsp_cfg_t;

typedef struct { double b0, b1, b2, a1, a2; } dsp_coef_t;
typedef struct {
    double z1, z2;                   /* forme directe transposée II */
    double x1, x2, y1, y2;           /* deux dernières entrées et sorties : la mémoire en est refaite (dsp_adapt) */
} dsp_bq_t;

typedef struct {                     /* chaîne de filtres d'une voie de sortie */
    int        nsec;
    char       type[DSP_MAX_SEC];
    double     freq[DSP_MAX_SEC];
    double     sign;                 /* −1 si nombre impair de passe-haut LR2 */
} dsp_plan_t;

typedef struct {
    double     fs;
    dsp_cfg_t  cfg, next;
    int        pending;
    dsp_plan_t plan[DSP_MAX_OUT];
    double     f[DSP_MAX_OUT][DSP_MAX_SEC];  /* fréquences en cours : elles glissent vers celles du plan */
    int        gliding;
    dsp_coef_t c[DSP_MAX_OUT][DSP_MAX_SEC];
    dsp_bq_t   st[DSP_MAX_OUT][DSP_MAX_SEC];
    double     g_cur[DSP_MAX_OUT], g_tgt[DSP_MAX_OUT];
    double     g_k, fade, fade_tgt, fade_step;
    float     *dl[DSP_MAX_OUT];
    uint32_t   dmask, dpos, dlen[DSP_MAX_OUT];
    unsigned long clips;
    unsigned long zclip[DSP_MAX_ZONES][2];   /* les mêmes, par zone : voies alimentées par G, par D (M : les deux) */
    int        hold;                 /* nouveau branchement : la trame suivante reste au noir */
} dsp_t;

/* Une valeur non finie (réglage illisible) donne la borne basse, jamais un NaN dans un filtre. */
static inline double dsp_clamp(double v, double lo, double hi) { return v > lo ? (v < hi ? v : hi) : lo; }

/* Réglage par défaut : stéréo sur les deux premières voies, les autres coupées. */
static inline void dsp_cfg_default(dsp_cfg_t *c, int n_out)
{
    int i;
    memset(c, 0, sizeof *c);
    c->n_out = n_out < 1 ? 2 : n_out > DSP_MAX_OUT ? DSP_MAX_OUT : n_out;
    c->n_zones = 1;
    c->slope = 24;
    for (i = 0; i < DSP_MAX_OUT; i++)
        c->o[i].src = i == 0 ? SRC_L : i == 1 ? SRC_R : SRC_OFF;
}

static inline void dsp_cfg_sanitize(dsp_cfg_t *c, double fs)
{
    double fmax = fs * 0.45 < 20000.0 ? fs * 0.45 : 20000.0;
    int i;
    if (c->n_out < 1 || c->n_out > DSP_MAX_OUT)
        c->n_out = 2;
    if (c->n_zones < 1 || c->n_zones > DSP_MAX_ZONES)
        c->n_zones = 1;
    for (i = 0; i < DSP_MAX_ZONES; i++)
        c->volume_db[i] = dsp_clamp(c->volume_db[i], -80.0, 0.0);
    if (c->slope != 12 && c->slope != 48)
        c->slope = 24;
    for (i = 0; i < DSP_MAX_OUT; i++) {
        dsp_out_t *o = &c->o[i];
        if (o->src < SRC_OFF || o->src > SRC_M || o->zone < 0 || o->zone >= c->n_zones)
            o->src = SRC_OFF;
        if (o->zone < 0 || o->zone >= DSP_MAX_ZONES)
            o->zone = 0;
        o->hp = o->hp < 10.0 ? 0.0 : dsp_clamp(o->hp, 10.0, fmax);
        o->lp = o->lp < 10.0 ? 0.0 : dsp_clamp(o->lp, 10.0, fmax);
        if (o->hp && o->lp && o->lp <= o->hp)          /* bande vide : passe-bas retiré */
            o->lp = 0.0;
        o->gain_db = dsp_clamp(o->gain_db, -24.0, 12.0);
        o->delay_ms = dsp_clamp(o->delay_ms, 0.0, DSP_MAX_DELAY_MS);
        o->invert = !!o->invert;
        o->subsonic = o->subsonic < 10.0 ? 0.0 : dsp_clamp(o->subsonic, 10.0, 200.0);
    }
}

/* ---------------------------------------------------------------- Conception */

static inline dsp_coef_t dsp_design(int type, double fs, double f, double q)
{
    dsp_coef_t k;
    double w = 2.0 * M_PI * f / fs, cw = cos(w), al = sin(w) / (2.0 * q), a0 = 1.0 + al;
    if (type == SEC_HP || type == SEC_SUB) {
        k.b0 = (1.0 + cw) / 2.0 / a0;
        k.b1 = -(1.0 + cw) / a0;
        k.b2 = k.b0;
    } else if (type == SEC_LP) {
        k.b0 = (1.0 - cw) / 2.0 / a0;
        k.b1 = (1.0 - cw) / a0;
        k.b2 = k.b0;
    } else {                                           /* passe-tout du 2e ordre */
        k.b0 = (1.0 - al) / a0;
        k.b1 = -2.0 * cw / a0;
        k.b2 = 1.0;                                    /* (1 + al) / a0 */
    }
    k.a1 = -2.0 * cw / a0;
    k.a2 = (1.0 - al) / a0;
    return k;
}

/* Passe-tout du 1er ordre (LR2) : (a + z^-1) / (1 + a z^-1). */
static inline dsp_coef_t dsp_ap1(double fs, double f)
{
    double t = tan(M_PI * f / fs), a = (t - 1.0) / (t + 1.0);
    return (dsp_coef_t){ a, 1.0, 0.0, a, 0.0 };
}

static inline double dsp_biquad(const dsp_coef_t *c, dsp_bq_t *s, double x)
{
    double y = c->b0 * x + s->z1;
    s->z1 = c->b1 * x - c->a1 * y + s->z2;
    s->z2 = c->b2 * x - c->a2 * y;
    return y;
}

/* Deux dernières valeurs a (la dernière) et b d'une tranche de n. */
static inline void dsp_seen(double *a, double *b, const double *x, int n)
{
    if (n < 1)
        return;
    *b = n > 1 ? x[n - 2] : *a;
    *a = x[n - 1];
}

/* Coefficients changés pendant la lecture : z1 et z2 viennent des anciens, et la sortie sauterait (un claquement, d'autant plus
 * fort que plusieurs filtres bougent ensemble). Ils sont refaits avec les nouveaux, à partir du son lui-même, comme si le
 * filtre était en forme directe I. Repris d'AudioPiTx (bq_adapt). */
static inline void dsp_adapt(const dsp_coef_t *c, dsp_bq_t *s)
{
    s->z1 = c->b1 * s->x1 - c->a1 * s->y1 + c->b2 * s->x2 - c->a2 * s->y2;
    s->z2 = c->b2 * s->x1 - c->a2 * s->y1;
}

/* Filtre neutre, pas calculé : sa sortie est son entrée. Quand il repart, sa mémoire suit donc le son qui le traverse. */
static inline void dsp_through(dsp_bq_t *s, const double *x, int n)
{
    dsp_seen(&s->x1, &s->x2, x, n);
    s->y1 = s->x1;
    s->y2 = s->x2;
}

static inline int dsp_same_f(double a, double b) { return fabs(a - b) <= 1e-6 * (a > b ? a : b); }

/* Chaîne de filtres de la voie k : coupures du groupe (voies de même entrée), règle du filtre en arbre :
 * coupure au plus égale au bord bas -> passe-haut ; égale au bord haut -> passe-bas ; au-dessus -> passe-tout. */
static inline void dsp_make_plan(const dsp_cfg_t *c, int k, dsp_plan_t *p)
{
    double F[2 * DSP_MAX_OUT];
    const dsp_out_t *o = &c->o[k];
    int nf = 0, i, j, m, nbq = c->slope == 12 ? 1 : c->slope == 24 ? 2 : 4;
    memset(p, 0, sizeof *p);
    p->sign = 1.0;
    if (o->src == SRC_OFF)
        return;
    for (j = 0; j < c->n_out; j++) {                  /* coupures du groupe, triées, sans doublon */
        const dsp_out_t *b = &c->o[j];
        double e[2] = { b->hp, b->lp };
        if (b->src != o->src || b->zone != o->zone)
            continue;
        for (m = 0; m < 2; m++) {
            int dup = 0;
            if (e[m] <= 0.0)
                continue;
            for (i = 0; i < nf; i++)
                dup |= dsp_same_f(F[i], e[m]);
            if (!dup) {
                for (i = nf; i > 0 && F[i - 1] > e[m]; i--)
                    F[i] = F[i - 1];
                F[i] = e[m];
                nf++;
            }
        }
    }
    for (i = 0; i < nf; i++) {
        int type;
        if (o->hp > 0.0 && (F[i] < o->hp || dsp_same_f(F[i], o->hp)))
            type = SEC_HP;
        else if (o->lp > 0.0 && dsp_same_f(F[i], o->lp))
            type = SEC_LP;
        else if (o->lp > 0.0 && F[i] > o->lp)
            type = SEC_AP;
        else
            continue;                                  /* dans la bande (réglage qui se chevauche) : rien */
        if (type == SEC_HP && c->slope == 12)
            p->sign = -p->sign;
        if (type == SEC_AP && nbq == 1) {              /* LR2 : un passe-tout du 1er ordre */
            if (p->nsec < DSP_MAX_SEC) {        /* fréquence négative : passe-tout du 1er ordre */
                p->type[p->nsec] = SEC_AP;
                p->freq[p->nsec++] = -F[i];
            }
            continue;
        }
        for (m = 0; m < (type == SEC_AP ? nbq / 2 : nbq) && p->nsec < DSP_MAX_SEC; m++) {
            p->type[p->nsec] = (char)type;
            p->freq[p->nsec++] = F[i];
        }
    }
    if (o->subsonic > 0.0 && p->nsec < DSP_MAX_SEC) {
        p->type[p->nsec] = SEC_SUB;
        p->freq[p->nsec++] = o->subsonic;
    }
}

/* Coefficients d'un plan, aux fréquences en cours : Q de chaque biquad selon la pente (LR2 : 0,5 ; LR4 : 0,7071 ; LR8 : 0,5412 puis 1,3066,
 * deux fois ; passe-tout LR4 : 0,7071, LR8 : 0,5412 et 1,3066). */
static inline void dsp_coefs(dsp_t *d, int k)
{
    static const double q8[2] = { 0.54119610, 1.30656296 };
    const dsp_plan_t *p = &d->plan[k];
    int i, rank = 0;
    for (i = 0; i < p->nsec; i++) {
        double f = d->f[k][i], q;
        if (i > 0 && (p->type[i] != p->type[i - 1] || p->freq[i] != p->freq[i - 1]))
            rank = 0;
        if (f < 0.0) {
            d->c[k][i] = dsp_ap1(d->fs, -f);
            continue;
        }
        if (p->type[i] == SEC_SUB)
            q = M_SQRT1_2;
        else if (d->cfg.slope == 12)
            q = 0.5;
        else if (d->cfg.slope == 24)
            q = M_SQRT1_2;
        else
            q = q8[rank & 1];
        d->c[k][i] = dsp_design(p->type[i], d->fs, f, q);
        rank++;
    }
}

static inline int dsp_plan_same(const dsp_plan_t *a, const dsp_plan_t *b)
{
    int i;
    if (a->nsec != b->nsec || a->sign != b->sign)
        return 0;
    for (i = 0; i < a->nsec; i++)
        if (a->type[i] != b->type[i] || (a->freq[i] < 0) != (b->freq[i] < 0))
            return 0;
    return 1;
}

static inline void dsp_targets(dsp_t *d)
{
    const dsp_cfg_t *c = &d->cfg;
    int k;
    for (k = 0; k < DSP_MAX_OUT; k++) {
        const dsp_out_t *o = &c->o[k];
        double vol = c->volume_db[o->zone] <= -80.0 ? 0.0 : pow(10.0, c->volume_db[o->zone] / 20.0);
        d->g_tgt[k] = k >= c->n_out || o->src == SRC_OFF ? 0.0
                    : vol * pow(10.0, o->gain_db / 20.0) * (o->invert ? -1.0 : 1.0) * d->plan[k].sign;
    }
}

/* Branchement changé (fondu nécessaire) : entrée, pente, voies, retards, ou forme des chaînes de filtres. */
static inline int dsp_structural(const dsp_t *d, const dsp_cfg_t *b, const dsp_plan_t *np)
{
    const dsp_cfg_t *a = &d->cfg;
    int k;
    if (a->n_out != b->n_out || a->slope != b->slope || a->n_zones != b->n_zones)
        return 1;
    for (k = 0; k < DSP_MAX_OUT; k++)
        if (a->o[k].src != b->o[k].src || a->o[k].zone != b->o[k].zone || a->o[k].delay_ms != b->o[k].delay_ms || !dsp_plan_same(&d->plan[k], &np[k]))
            return 1;
    return 0;
}

/* Un pas des fréquences vers celles du plan. Les deux voies d'une même coupure font le même chemin : leur somme reste plate. */
static inline void dsp_glide(dsp_t *d)
{
    int i, k;
    d->gliding = 0;
    for (k = 0; k < DSP_MAX_OUT; k++) {
        const dsp_plan_t *p = &d->plan[k];
        int mv = 0;
        for (i = 0; i < p->nsec; i++) {
            const double r = p->freq[i] / d->f[k][i];      /* positif : même signe (dsp_plan_same) */
            if (r == 1.0)
                continue;
            mv = 1;
            if (r > 1.0 / DSP_GLIDE_R && r < DSP_GLIDE_R)
                d->f[k][i] = p->freq[i];
            else {
                d->f[k][i] *= r > 1.0 ? DSP_GLIDE_R : 1.0 / DSP_GLIDE_R;
                d->gliding = 1;
            }
        }
        if (!mv)
            continue;
        dsp_coefs(d, k);
        for (i = 0; i < p->nsec; i++)
            dsp_adapt(&d->c[k][i], &d->st[k][i]);
    }
}

/* reset : au noir, tout repart de zéro. Sinon, en pleine lecture : les fréquences glissent, sans saut du son. */
static inline void dsp_apply(dsp_t *d, const dsp_cfg_t *c, const dsp_plan_t *np, int reset)
{
    int k;
    d->cfg = *c;
    d->gliding = !reset;
    for (k = 0; k < DSP_MAX_OUT; k++) {
        d->plan[k] = np[k];
        if (reset) {
            memcpy(d->f[k], np[k].freq, sizeof d->f[k]);
            dsp_coefs(d, k);
        }
        d->dlen[k] = (uint32_t)lrint(c->o[k].delay_ms * d->fs / 1000.0);
        if (reset) {
            memset(d->st[k], 0, sizeof d->st[k]);
            memset(d->dl[k], 0, (d->dmask + 1) * sizeof(float));
        }
    }
    dsp_targets(d);
}

static inline void dsp_free(dsp_t *d)
{
    int k;
    for (k = 0; k < DSP_MAX_OUT; k++) {
        free(d->dl[k]);
        d->dl[k] = NULL;
    }
}

static inline int dsp_init(dsp_t *d, double fs, const dsp_cfg_t *c0)
{
    dsp_plan_t np[DSP_MAX_OUT];
    dsp_cfg_t c = *c0;
    uint32_t n = 1;
    int k;
    memset(d, 0, sizeof *d);
    d->fs = fs;
    while (n < (uint32_t)(DSP_MAX_DELAY_MS * fs / 1000.0) + 2)
        n <<= 1;
    d->dmask = n - 1;
    for (k = 0; k < DSP_MAX_OUT; k++)
        if (!(d->dl[k] = calloc(n, sizeof(float)))) {
            dsp_free(d);
            return -1;
        }
    d->g_k = 1.0 - exp(-1000.0 / (DSP_GAIN_TC_MS * fs));
    d->fade_step = 1000.0 / (DSP_FADE_MS * fs);
    d->fade = d->fade_tgt = 1.0;
    dsp_cfg_sanitize(&c, fs);
    for (k = 0; k < DSP_MAX_OUT; k++)
        dsp_make_plan(&c, k, &np[k]);
    dsp_apply(d, &c, np, 1);
    memcpy(d->g_cur, d->g_tgt, sizeof d->g_cur);
    return 0;
}

/* Nouveau réglage : appliqué en glissant (gains, fréquences) ou après un fondu au noir (branchement). */
static inline void dsp_set(dsp_t *d, const dsp_cfg_t *c0)
{
    dsp_plan_t np[DSP_MAX_OUT];
    dsp_cfg_t c = *c0;
    int k;
    dsp_cfg_sanitize(&c, d->fs);
    for (k = 0; k < DSP_MAX_OUT; k++)
        dsp_make_plan(&c, k, &np[k]);
    if (d->pending || dsp_structural(d, &c, np)) {
        d->next = c;
        d->pending = 1;
        d->fade_tgt = 0.0;
    } else {
        dsp_apply(d, &c, np, 0);
    }
}

static inline int32_t dsp_to_s32(dsp_t *d, double y)
{
    y *= 2147483648.0;
    if (y >= 2147483647.0) { d->clips++; return INT32_MAX; }
    if (y <= -2147483648.0) { d->clips++; return INT32_MIN; }
    return (int32_t)lrint(y);
}

/* Sortie identique à l'entrée au bit près : 1 zone, 2 voies, G puis D, sans filtre ni retard, à 0 dB. */
static inline int dsp_passthrough(const dsp_t *d)
{
    const dsp_cfg_t *c = &d->cfg;
    int k;
    if (c->n_out != 2 || c->n_zones != 1 || d->pending || d->fade != 1.0 || d->fade_tgt != 1.0)
        return 0;
    for (k = 0; k < 2; k++)
        if (c->o[k].src != (k ? SRC_R : SRC_L) || c->o[k].zone || d->plan[k].nsec || d->dlen[k] || d->g_cur[k] != 1.0 || d->g_tgt[k] != 1.0)
            return 0;
    return 1;
}

/* n trames : in 2 × cfg.n_zones voies (zones attendues : nz, celles du moteur), out cfg.n_out voies.
 * Renvoie 1 si out est identique à in au bit près. */
static inline int dsp_process_z(dsp_t *d, const int32_t *in, int nz, int32_t *out, int n)
{
    const double s = 1.0 / 2147483648.0;
    int i, j, k, z, no = d->cfg.n_out;

    if (nz == 1 && dsp_passthrough(d)) {
        if (out != in)
            memmove(out, in, (size_t)n * 2 * sizeof(int32_t));
        return 1;
    }
    /* Par tranches de DSP_BLK trames : fondu calculé d'abord (au noir, nouveau branchement : la tranche s'arrête là),
     * puis chaque voie de sortie sur toute la tranche, étage par étage (état des filtres dans les registres) ; mêmes
     * opérations, dans le même ordre pour chaque échantillon, qu'un calcul trame par trame. */
    (void)z;
    for (i = 0; i < n; ) {
        double fd[DSP_BLK], y[DSP_BLK];
        const int blk = d->gliding ? DSP_GLIDE : DSP_BLK;
        int m = n - i < blk ? n - i : blk, cut = m, replan = 0, t;
        if (d->gliding)
            dsp_glide(d);
        for (t = 0; t < m; t++) {
            if (d->fade != d->fade_tgt && !d->hold) {
                d->fade += d->fade < d->fade_tgt ? d->fade_step : -d->fade_step;
                if (fabs(d->fade - d->fade_tgt) < d->fade_step)
                    d->fade = d->fade_tgt;
                if (d->fade == 0.0 && d->pending) {    /* au noir : cette trame part avec le nouveau branchement */
                    cut = t;
                    replan = 1;
                    break;
                }
            }
            d->hold = 0;
            fd[t] = d->fade;
        }
        for (k = 0; k < no && cut > 0; k++) {
            const dsp_out_t *o = &d->cfg.o[k];
            const double gt = d->g_tgt[k], gk = d->g_k;
            const unsigned long c0 = d->clips;
            double g = d->g_cur[k];
            int32_t *op = out + (size_t)i * no + k;
            if (o->src == SRC_OFF || o->zone >= nz) {
                for (t = 0; t < cut; t++) {
                    g += (gt - g) * gk;
                    if (fabs(gt - g) < 1e-9)
                        g = gt;
                    op[(size_t)t * no] = 0;
                }
                d->g_cur[k] = g;
                continue;
            }
            {
                const int32_t *ip = in + ((size_t)i * nz + o->zone) * 2;
                const int st = nz * 2;
                if (o->src == SRC_M)
                    for (t = 0; t < cut; t++)
                        y[t] = 0.5 * (ip[t * st] * s + ip[t * st + 1] * s);
                else {
                    ip += o->src;
                    for (t = 0; t < cut; t++)
                        y[t] = ip[t * st] * s;
                }
            }
            for (j = 0; j < d->plan[k].nsec; j++) {
                const dsp_coef_t c = d->c[k][j];
                dsp_bq_t *b = &d->st[k][j];
                double z1 = b->z1, z2 = b->z2;
                dsp_seen(&b->x1, &b->x2, y, cut);
                for (t = 0; t < cut; t++) {
                    const double u = y[t], v = c.b0 * u + z1;
                    z1 = c.b1 * u - c.a1 * v + z2;
                    z2 = c.b2 * u - c.a2 * v;
                    y[t] = v;
                }
                b->z1 = z1;
                b->z2 = z2;
                dsp_seen(&b->y1, &b->y2, y, cut);
            }
            if (d->dlen[k]) {
                float *dl = d->dl[k];
                const uint32_t msk = d->dmask, len = d->dlen[k];
                uint32_t p = d->dpos;
                for (t = 0; t < cut; t++, p++) {
                    dl[p & msk] = (float)y[t];
                    y[t] = dl[(p - len) & msk];
                }
            }
            if (gt == g && g == 1.0 && fd[0] == 1.0 && fd[cut - 1] == 1.0)
                for (t = 0; t < cut; t++)
                    op[(size_t)t * no] = dsp_to_s32(d, y[t]);
            else
                for (t = 0; t < cut; t++) {
                    g += (gt - g) * gk;
                    if (fabs(gt - g) < 1e-9)
                        g = gt;
                    op[(size_t)t * no] = dsp_to_s32(d, y[t] * g * fd[t]);
                }
            d->g_cur[k] = g;
            if (d->clips != c0) {
                if (o->src != SRC_R)
                    d->zclip[o->zone][0] += d->clips - c0;
                if (o->src != SRC_L)
                    d->zclip[o->zone][1] += d->clips - c0;
            }
        }
        d->dpos += (uint32_t)cut;
        i += cut;
        if (replan) {                                    /* au noir : nouveau branchement, puis retour du son */
            dsp_plan_t np[DSP_MAX_OUT];
            for (k = 0; k < DSP_MAX_OUT; k++)
                dsp_make_plan(&d->next, k, &np[k]);
            dsp_apply(d, &d->next, np, 1);
            memcpy(d->g_cur, d->g_tgt, sizeof d->g_cur);
            d->pending = 0;
            d->fade_tgt = 1.0;
            d->hold = 1;                                 /* la trame suivante reste au noir, comme avant */
            no = d->cfg.n_out;
        }
    }
    return 0;
}

/* Une seule zone (stéréo en entrée). */
static inline int dsp_process(dsp_t *d, const int32_t *in, int32_t *out, int n) { return dsp_process_z(d, in, 1, out, n); }

/* ------------------------------------------------------------------ Sorties 24 et 16 bits
 *
 * Une période déjà au pas de la sortie (CD ou AirPlay en 16 bits sans traitement, silence) part telle quelle : au bit
 * près. Sinon, tramage triangulaire de ±1 pas : l'arrondi devient un souffle constant au lieu d'une distorsion. */
static inline int dsp_exact(const int32_t *in, long n, int32_t mask)
{
    int32_t v = 0;
    long i;
    for (i = 0; i < n; i++)
        v |= in[i];
    return !(v & mask);
}

/* Bruit triangulaire sur `bits` bits (somme de deux tirages opposés). */
static inline int32_t dsp_tpdf(uint32_t *rng, int bits)
{
    int32_t d;
    *rng = *rng * 1664525u + 1013904223u;
    d = (int32_t)(*rng >> (32 - bits));
    *rng = *rng * 1664525u + 1013904223u;
    return d - (int32_t)(*rng >> (32 - bits));
}

static inline void dsp_to24(const int32_t *in, int32_t *out, long n, uint32_t *rng)      /* 24 bits dans 32, à droite */
{
    long i;
    if (dsp_exact(in, n, 0xFF)) {
        for (i = 0; i < n; i++)
            out[i] = in[i] >> 8;
        return;
    }
    for (i = 0; i < n; i++) {
        const int64_t v = ((int64_t)in[i] + dsp_tpdf(rng, 8) + 128) >> 8;
        out[i] = v > 8388607 ? 8388607 : v < -8388608 ? -8388608 : (int32_t)v;
    }
}

static inline void dsp_to16(const int32_t *in, int16_t *out, long n, uint32_t *rng)
{
    long i;
    if (dsp_exact(in, n, 0xFFFF)) {
        for (i = 0; i < n; i++)
            out[i] = (int16_t)(in[i] >> 16);
        return;
    }
    for (i = 0; i < n; i++) {
        const int64_t v = ((int64_t)in[i] + dsp_tpdf(rng, 16) + 32768) >> 16;
        out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
    }
}

#endif
