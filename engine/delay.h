/*
 * delay.h : délai analogique d'AudioPiRx, repris d'AudioPiTx (mêmes réglages, mêmes clés de fichier, même plugin
 * « Délai analogique »). Inclus par eq.h, après eq_t et fx.h.
 *
 * Après les filtres et la sirène, avant l'écho et la réverbération (comme un délai de studio inséré avant la
 * réverbération). Une ligne par voie, lue à un retard fractionnaire (interpolation d'Hermite à 4 points : la
 * modulation ne ternit pas les aigus). Boucle à la manière des machines analogiques : ce qui est enregistré (son qui
 * entre + répétitions) passe par un coupe-bas, un passe-bas et une saturation douce ; la première répétition est donc
 * déjà colorée, et chacune l'est un peu plus que la précédente.
 * - Mélange : son direct cos(m), son retardé sin(m) (m de 0 à 90° : puissance constante ; 50 % : -3 dB chacun).
 * - Bande (DLY_TAPE) : passe-bas à 12 dB par octave, saturation asymétrique (harmoniques paires), pleurage (0,55 Hz),
 *   scintillement (6,3 Hz) et dérive lente au hasard, les mêmes sur les deux voies (une seule bande).
 * - Puces BBD (DLY_BBD) : passe-bas à 24 dB par octave, abaissé quand le temps s'allonge comme sur un BBD de 4096
 *   cellules (horloge plus lente : 300 ms -> 2,7 kHz), saturation symétrique, vibrato triangulaire (0,7 Hz) décalé
 *   d'un quart de tour entre les voies.
 * - Temps changé : la lecture accélère ou ralentit jusqu'au nouveau retard (0,5 à 1,5 fois la vitesse), comme une
 *   bande : le son glisse en hauteur, sans clic.
 * - Saturation : petit signal transmis tel quel (les répétitions s'éteignent selon le réglage), niveau plafonné
 *   (1/g de la pleine échelle) ; au-delà de 100 %, la boucle monte jusqu'à ce plafond et s'y tient (auto-oscillation).
 * - Bypass : plus rien n'entre, le son direct revient à 0 dB, les répétitions s'éteignent d'elles-mêmes (coupées en
 *   fondu au bout de 30 s, auto-oscillation comprise). Plugin désactivé : retour coupé en 20 ms. Une fois éteint, plus
 *   rien n'est calculé : la sortie redevient identique au bit près. De même, hors bypass, quand plus rien n'arrive.
 */
#ifndef DELAY_H
#define DELAY_H

enum { DLY_TAPE, DLY_BBD };
#define DLY_MIN_MS   10.0               /* temps du délai */
#define DLY_MAX_MS   2000.0
#define DLY_FB_MAX   110.0
#define DLY_STAGES   4096.0             /* cellules du BBD imité */
#define DLY_MOD_MS   12.0               /* écart de modulation le plus grand, ms */

typedef struct {
    int      ok;                /* mémoire réservée */
    int      act;               /* en calcul */
    int      dsil;              /* arrêté faute de son, hors bypass : repart sans fondu */
    float   *mem;
    dline_t  l[2];
    double   dmax;              /* retard le plus long lisible, trames */
    double   dd;                /* retard appliqué, trames (glisse vers celui demandé) */
    double   send, dry, wet;    /* entrée dans la boucle, son direct, son retardé : appliqués (fondus) */
    double   mix, fb, tone, low, drive, mod;   /* réglages lissés */
    double   hs[2];             /* coupe-bas : état de chaque voie */
    svs_t    ls[2][2];          /* passe-bas : état [voie][étage] */
    double   ph, phf;           /* phases (tours) : pleurage ou vibrato, scintillement */
    double   rt, rv;            /* dérive de la bande : cible au hasard, valeur lissée */
    double   rclock;            /* trames avant le prochain tirage de la dérive */
    double   m[2];              /* écart de modulation appliqué en fin de tranche, trames, par voie */
    uint32_t seed;
    long     quiet, trail;      /* trames sous le seuil, trames depuis l'arrêt de l'entrée */
} dly_t;

static inline void dly_alloc(dly_t *x, double fs)
{
    uint32_t s = fx_pow2((DLY_MAX_MS + DLY_MOD_MS) * fs / 1000.0 + FX_SUB + 8);
    memset(x, 0, sizeof *x);
    x->mem = calloc(2 * (size_t)s, sizeof(float));
    if (!x->mem)
        return;
    x->l[0].buf = x->mem;
    x->l[1].buf = x->mem + s;
    x->l[0].mask = x->l[1].mask = s - 1;
    x->dmax = s - 4;
    x->seed = 0x9E3779B9u;
    x->ok = 1;
}

static inline void dly_free(dly_t *x)
{
    free(x->mem);
    x->mem = NULL;
    x->ok = 0;
}

/* Délai demandé : plugin activé et hors bypass. */
static inline int dly_want(const eq_t *t) { return t->dly_on && !t->dly_bypass; }

static inline int dly_active(const dly_t *x, const eq_t *t) { return x->ok && (x->act || dly_want(t)); }

static inline float dl_tapf(const dline_t *l, uint32_t i) { return i <= l->filled ? l->buf[(l->w - i) & l->mask] : 0.0f; }

/* Lecture à un retard fractionnaire d >= 2 : interpolation d'Hermite sur 4 échantillons (exacte si d est entier). */
static inline float dl_read4f(const dline_t *l, double d)
{
    const uint32_t i = (uint32_t)d, j = (l->w - i - 2) & l->mask;
    const float f = (float)(d - i);
    float xm, x0, x1, x2, c1, c2, c3;
    if (i + 2 <= l->filled && j + 3 <= l->mask) {    /* cas courant : quatre échantillons à la suite, sans tour */
        const float *p = l->buf + j;
        x2 = p[0]; x1 = p[1]; x0 = p[2]; xm = p[3];
    } else {
        xm = dl_tapf(l, i - 1); x0 = dl_tapf(l, i); x1 = dl_tapf(l, i + 1); x2 = dl_tapf(l, i + 2);
    }
    if (f == 0.0f)
        return x0;
    c1 = 0.5f * (x1 - xm);
    c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
    return ((c3 * f + c2) * f + c1) * f + x0;
}

/* Tangente hyperbolique approchée (Padé), bornée à ±1 et sans cassure à ±3 ; écart avec tanh < 0,025. */
static inline float dly_softf(float x)
{
    float x2;
    if (x >= 3.0f) return 1.0f;
    if (x <= -3.0f) return -1.0f;
    x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

static inline double dly_soft(double x)
{
    double x2;
    if (x >= 3.0) return 1.0;
    if (x <= -3.0) return -1.0;
    x2 = x * x;
    return x * (27.0 + x2) / (27.0 + 9.0 * x2);
}

/* Pente de dly_soft() en x (|x| < 3). */
static inline double dly_slope(double x)
{
    double x2 = x * x, q = 27.0 + 9.0 * x2;
    return fabs(x) >= 3.0 ? 0.0 : ((27.0 + 3.0 * x2) * q - 18.0 * x2 * (27.0 + x2)) / (q * q);
}

static inline uint32_t dly_rand(dly_t *x)            /* xorshift32 */
{
    uint32_t s = x->seed;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return x->seed = s;
}

/* Écart de modulation en fin de tranche (trames) pour chaque voie ; fait avancer les oscillateurs de len trames. */
static inline void dly_lfo(dly_t *x, double fs, int mode, double tms, int len, double m[2])
{
    const double depth = x->mod / 100.0 * fs / 1000.0;   /* ms -> trames */
    int c;
    if (mode == DLY_TAPE) {
        x->ph += 0.55 * len / fs;
        x->phf += 6.3 * len / fs;
        x->ph -= floor(x->ph);
        x->phf -= floor(x->phf);
        if ((x->rclock -= len) <= 0) {               /* dérive : nouvelle cible au hasard toutes les 0,3 à 0,7 s */
            x->rt = dly_rand(x) / 2147483648.0 - 1.0;
            x->rclock = (0.3 + 0.4 * (dly_rand(x) / 4294967296.0)) * fs;
        }
        x->rv += (x->rt - x->rv) * (1.0 - exp(-len / (0.25 * fs)));
        m[0] = m[1] = depth * ((0.25 + 0.004 * tms) * sin(2 * M_PI * x->ph) + 0.04 * sin(2 * M_PI * x->phf)
                               + (0.08 + 0.0012 * tms) * x->rv);
    } else {
        x->ph += 0.7 * len / fs;
        x->ph -= floor(x->ph);
        for (c = 0; c < 2; c++) {
            double ph = x->ph + 0.25 * c, tri;
            ph -= floor(ph);
            tri = ph < 0.5 ? 4.0 * ph - 1.0 : 3.0 - 4.0 * ph;
            m[c] = depth * (0.3 + 0.003 * tms) * tri;
        }
    }
}

/* v rejoint t d'au plus step. */
static inline double dly_step(double v, double t, double step) { return v < t ? fmin(t, v + step) : fmax(t, v - step); }

/* Délai sur n trames : in[0] gauche, in[1] droite. 1 si le son a été traité. silent : rien n'arrive (trames nulles, sirène
 * muette, départs du mixage fermés) ; une fois les répétitions éteintes, il s'arrête, même hors bypass, et repart au
 * premier son.
 * Effets en série (dry NULL) : y et in sont le même son, mélangé en place au son retardé.
 * Mixage (dry : n valeurs, voir mixer.h) : y reçoit le son retardé seul, et dry le gain à donner au son direct : 1, sauf
 * pendant le fondu avec les effets en série, où le mélange du délai le règle. mixer : 1 = réglage visé celui du mixage. */
static inline int dly_block(dly_t *x, const eq_t *t, double fs, double *const in[2], double *const y[2], int n, int silent,
                            double *dry, int mixer)
{
    const double ks = 1.0 - exp(-FX_SUB / (0.010 * fs)), kd = 1.0 - exp(-FX_SUB / (0.050 * fs));
    const double fade = FX_SUB / (0.020 * fs);
    const double dt = dsp_clamp(t->dly_time * fs / 1000.0, 2.0, x->dmax - DLY_MOD_MS * fs / 1000.0 - 2.0);
    const int want = dly_want(t), mode = t->dly_mode, two = mode == DLY_BBD;
    float peak = 0.0f;
    int s0, i, c, st, idle;

    if (!x->act) {
        if (!want || silent) {
            x->dsil = want;
            return 0;
        }
        x->act = 1;                                  /* départ : lignes vides, réglages pris tels quels, fondu d'entrée */
        x->l[0].filled = x->l[1].filled = 0;
        memset(x->hs, 0, sizeof x->hs);
        memset(x->ls, 0, sizeof x->ls);
        x->dd = dt;
        x->mix = t->dly_mix;
        x->fb = t->dly_fb;
        x->tone = t->dly_tone;
        x->low = t->dly_low;
        x->drive = t->dly_drive;
        x->mod = t->dly_mod;
        x->ph = x->phf = x->rv = x->rt = x->rclock = 0.0;
        x->m[0] = x->m[1] = 0.0;
        x->quiet = x->trail = 0;
        x->send = x->dsil ? 1.0 : 0.0;               /* après un silence : le son commence, pas de fondu */
        x->dry = x->dsil && !mixer ? cos(x->mix / 100.0 * M_PI_2) : 1.0;
        x->wet = mixer ? 1.0 : x->dsil ? sin(x->mix / 100.0 * M_PI_2) : 0.0;
        x->dsil = 0;
    }
    x->trail = x->send == 0.0 && !want ? x->trail + n : 0;
    for (s0 = 0; s0 < n; s0 += FX_SUB) {
        const int len = n - s0 < FX_SUB ? n - s0 : FX_SUB;
        const double inv = 1.0 / len, e0 = x->send, w0 = x->wet, r0 = x->dry, d0 = x->dd, m0[2] = { x->m[0], x->m[1] };
        double mt[2], pos[2], dpos[2], a, g, bias, gl, fc, tms, ws = w0, rs = r0, dws, drs;
        float ffb, fg, fbias, fz0, fnz, fgl, es = (float)e0, des, hs[2], s1[2][2], s2[2][2], qa1[2], qa2[2], qa3[2];
        svf_t lc[2];
        fx_approach(&x->mix, t->dly_mix, ks, 0.01);
        fx_approach(&x->fb, t->dly_fb, ks, 0.01);
        fx_approach_log(&x->tone, t->dly_tone, ks);
        fx_approach_log(&x->low, t->dly_low, ks);
        fx_approach(&x->drive, t->dly_drive, ks, 0.01);
        fx_approach(&x->mod, t->dly_mod, ks, 0.01);
        a = x->mix / 100.0 * M_PI_2;
        x->send = dly_step(e0, want ? 1.0 : 0.0, fade);
        /* répétitions laissées s'éteindre en bypass, coupées au bout de FX_TRAIL_S ; plugin désactivé : coupées */
        x->wet = dly_step(w0, t->dly_on && x->trail < FX_TRAIL_S * fs ? (mixer ? 1.0 : sin(a)) : 0.0, fade);
        x->dry = dly_step(r0, want && !mixer ? cos(a) : 1.0, fade);
        x->dd = fx_glide(d0, dt, len, kd);
        tms = x->dd * 1000.0 / fs;
        dly_lfo(x, fs, mode, tms, len, mt);
        x->m[0] = mt[0];
        x->m[1] = mt[1];
        g = 1.0 + 2.0 * x->drive / 100.0;            /* saturation : gain d'entrée, plafond 1/g */
        bias = mode == DLY_TAPE ? 0.05 * x->drive / 100.0 : 0.0;   /* bande : légère asymétrie (harmoniques paires) */
        gl = tan(M_PI * x->low / fs);
        gl /= 1.0 + gl;
        fc = x->tone;
        if (two)                                     /* BBD : bande passante de l'horloge, d'après le temps */
            fc = fmin(fc, 0.8 * DLY_STAGES / (4.0 * fmax(tms, 1.0) / 1000.0));
        fc = fmin(fc, fs * 0.45);
        lc[0] = svf_coef(fs, fc, two ? 0.5411961 : M_SQRT1_2);
        lc[1] = svf_coef(fs, fc, 1.3065630);
        /* boucle en simple précision : sur les Cortex-A7 et A53, le calcul en double est bien plus lent ; position de
         * lecture et mélange de sortie restent en double. Rampes linéaires sur la tranche, avancées pas à pas */
        ffb = (float)(x->fb / 100.0);
        fg = (float)g;
        fbias = (float)bias;
        fz0 = (float)dly_soft(g * bias);             /* sortie au repos, retirée (pas de continu) */
        fnz = (float)(1.0 / (g * dly_slope(g * bias)));   /* pente au repos ramenée à 1 */
        fgl = (float)gl;
        for (c = 0; c < 2; c++) {
            hs[c] = (float)x->hs[c];
            for (st = 0; st < 2; st++) {
                s1[c][st] = (float)x->ls[c][st].s1;
                s2[c][st] = (float)x->ls[c][st].s2;
            }
            qa1[c] = (float)lc[c].a1; qa2[c] = (float)lc[c].a2; qa3[c] = (float)lc[c].a3;   /* étage c */
            pos[c] = d0 + m0[c];
            dpos[c] = (x->dd - d0 + mt[c] - m0[c]) * inv;
        }
        dws = (x->wet - w0) * inv;
        drs = (x->dry - r0) * inv;
        des = (float)((x->send - e0) * inv);
        for (i = 0; i < len; i++) {
            ws += dws; rs += drs; es += des;
            if (dry)
                dry[s0 + i] = rs;
            for (c = 0; c < 2; c++) {
                dline_t *l = &x->l[c];
                const double xin = in[c][s0 + i];
                const float r = dl_read4f(l, dsp_clamp(pos[c] += dpos[c], 2.0, x->dmax));
                float v = es * (float)xin + ffb * r, lo, lp;
                lo = (v - hs[c]) * fgl;              /* coupe-bas : passe-haut trapézoïdal à un pôle */
                lp = lo + hs[c];
                hs[c] = lp + lo;
                v -= lp;
                for (st = 0; st <= two; st++) {      /* passe-bas : un étage (bande), deux (BBD) */
                    const float v3 = v - s2[c][st], v1 = qa1[st] * s1[c][st] + qa2[st] * v3;
                    const float v2 = s2[c][st] + qa2[st] * s1[c][st] + qa3[st] * v3;
                    s1[c][st] = 2.0f * v1 - s1[c][st];
                    s2[c][st] = 2.0f * v2 - s2[c][st];
                    v = v2;
                }
                v = (dly_softf(fg * (v + fbias)) - fz0) * fnz;   /* saturation douce, pente 1 au repos */
                dl_write(l, v);
                y[c][s0 + i] = dry ? ws * r : rs * xin + ws * r;
                if (fabsf(r) > peak)
                    peak = fabsf(r);
            }
        }
        for (c = 0; c < 2; c++) {
            x->hs[c] = hs[c];
            for (st = 0; st < 2; st++) {
                x->ls[c][st].s1 = s1[c][st];
                x->ls[c][st].s2 = s2[c][st];
            }
        }
    }
    /* fin : plus rien n'entre et ligne éteinte depuis un tour complet (ou retour coupé, son direct revenu) */
    idle = x->send == 0.0 && !want && x->dry == 1.0;
    x->quiet = (idle || silent) && peak < FX_QUIET ? x->quiet + n : 0;
    if ((idle && x->wet == 0.0) || (x->quiet > x->dd + DLY_MOD_MS * fs / 1000.0 + n && (!dry || x->dry == 1.0))) {
        x->act = 0;
        x->dsil = silent && want;
    }
    return 1;
}

#endif
