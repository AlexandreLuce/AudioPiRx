/*
 * siren.h : sirène dub d'AudioPiRx, reprise d'AudioPiTx (mêmes réglages, mêmes clés de fichier, même plugin « Sirène
 * dub »). Inclus par eq.h, après eq_t et fx.h.
 *
 * Générateur ajouté au son de chaque zone après les filtres, avant le délai et l'écho : la sirène part dans les
 * répétitions, comme une sirène branchée sur une voie de la table de mixage, envoyée vers l'écho. Oscillateur (sinus,
 * triangle, carré et dent de scie sans repliement : PolyBLEP), hauteur modulée par un oscillateur lent (sinus,
 * triangle, carré, rampe montante ou descendante) de part et d'autre de la hauteur de base, en demi-tons ; glissé de
 * hauteur pendant le relâchement ; attaque linéaire, relâchement exponentiel (-60 dB au bout du temps réglé, puis fin
 * 8 fois plus rapide) ; passe-bas de tonalité 12 dB. Niveau : crête de l'oscillateur (le carré filtré déborde
 * d'environ 1 dB), avant le volume de la zone. Hauteur, niveau et tonalité lissés (~20 ms) : tourner un bouton
 * pendant qu'elle sonne ne fait aucun clic.
 *
 * Déclenchement : fichier CTL_DIR/siren écrit par la page (« 1 <échéance> » ou « 0 »), relu à chaque période par le
 * moteur ; l'échéance (CLOCK_MONOTONIC, ns ; 0 = maintenu) coupe la sirène si le client qui la tient disparaît. Rien
 * n'est calculé tant qu'elle se tait : le son reste alors identique au bit près.
 *
 * Sons 8 bits, joués par la même voie que la sirène (donc aussi envoyés dans le délai et l'écho) : une voix, comme sur
 * les puces des consoles 8 bits. Impulsion de 12,5, 25 ou 50 % (PolyBLEP), triangle en 32 marches, bruit d'un registre à
 * décalage de 15 bits, long (souffle, explosion) ou court (93 pas : métallique) ; volume en 15 pas. Un son : hauteur de
 * départ, glissé jusqu'à la fin, motif (notes en demi-tons, joué une fois ou en boucle), durée et tenue à plein niveau
 * avant la descente. Réglages pris au déclenchement ; seul le niveau est suivi pendant le son. Un nouveau son coupe le
 * précédent ; amplitude lissée (~0,7 ms), donc sans claquement.
 * Son maintenu : rejoué du début dès qu'il finit, sans silence ni saut de phase ; tous ses réglages sont suivis, une
 * nouvelle onde après un bref creux (~5 ms). Arrêté, il s'éteint en quelques millisecondes.
 * Déclenchement : fichier CTL_DIR/chip écrit par la page après les réglages du son : « <instant de la demande> » (joué une
 * fois), « <instant> <échéance> » (maintenu jusque-là) ou « 0 » (arrêt).
 */
#ifndef SIREN_H
#define SIREN_H

enum { SIR_SINE, SIR_TRI, SIR_SQUARE, SIR_SAW };
enum { LFO_SINE, LFO_TRI, LFO_SQUARE, LFO_UP, LFO_DOWN };
#define SIR_LEVEL_MAX (-3.0)            /* niveau le plus fort de la sirène, dBFS */
#define SIR_CTL       16                /* trames entre deux calculs de la hauteur (modulation, glissé) */

enum { CHP_P12, CHP_P25, CHP_P50, CHP_TRI, CHP_NOISE, CHP_METAL, CHP_NWAVE };   /* impulsion 12,5, 25 et 50 %, triangle, bruits */
#define CHP_NSEQ      8                 /* motifs des sons 8 bits */
#define CHP_NSEL      8                 /* sons mémorisés par le plugin */
#define CHP_REST      (-128)            /* silence dans un motif */
static const struct { int n, loop; signed char st[12]; } CHP_SEQ[CHP_NSEQ] = {
    { 1, 0, { 0 } },                                                /* une note */
    { 2, 0, { 0, 7 } },                                             /* deux notes */
    { 7, 0, { 0, 4, 7, 12, 16, 19, 24 } },                          /* montée */
    { 4, 0, { 0, -4, -7, -12 } },                                   /* chute */
    { 11, 0, { 0, CHP_REST, 0, 0, 4, 4, 7, 7, CHP_REST, 4, 12 } },  /* fanfare */
    { 3, 1, { 0, 4, 7 } },                                          /* arpège, en boucle */
    { 2, 1, { 0, 12 } },                                            /* alternance d'octaves, en boucle */
    { 8, 1, { 0, 12, -5, 7, 3, 15, -9, 10 } },                      /* ordinateur, en boucle */
};

typedef struct {
    int      act;           /* en calcul */
    int      loop;          /* maintenu : rejoué jusqu'à l'arrêt */
    int      wave, seq;     /* réglages du son, pris au déclenchement */
    double   pitch, slide, rate, hold;
    long     pos, len;      /* trames jouées, durée */
    int      semi;          /* note en cours du motif, demi-tons */
    double   amp;           /* amplitude appliquée (lissée) */
    double   ph;            /* phase de l'oscillateur, ou de l'horloge du bruit, 0 à 1 */
    uint32_t reg;           /* registre à décalage du bruit */
    double   n0, n1;        /* bruit : valeurs avant et après le dernier pas */
} chp_t;

typedef struct {
    int    gate;            /* déclenchée (fichier de commande, échéance comprise) */
    int    act;             /* en calcul : sirène ou son 8 bits */
    int    osc;             /* sirène en calcul : déclenchée, ou relâchement pas fini */
    chp_t  chp;             /* son 8 bits */
    const double *ext;      /* instruments des plugins (ins_sum) : la suite de leur période, NULL s'ils se taisent */
    double env;             /* enveloppe, 0 à 1 */
    double ph, lph;         /* phases de l'oscillateur et de la modulation, 0 à 1 */
    double sw;              /* glissé en cours, demi-tons */
    double pitch, lvl, tone;    /* hauteur, niveau linéaire et tonalité appliqués (lissés) */
    svs_t  ts;              /* passe-bas de tonalité */
    svf_t  tc;
} sir_t;

/* Sirène déclenchée, relâchement pas fini, son 8 bits en cours, ou synthé qui sonne. */
static inline int sir_want(const sir_t *s, const eq_t *t) { return s->act || s->ext || (s->gate && t->sir_on); }

static inline double sir_lfo_at(int shape, double p)
{
    switch (shape) {
    case LFO_SINE:   return sin(2.0 * M_PI * p);
    case LFO_SQUARE: return p < 0.5 ? 1.0 : -1.0;
    case LFO_UP:     return 2.0 * p - 1.0;
    case LFO_DOWN:   return 1.0 - 2.0 * p;
    default:         return p < 0.5 ? 4.0 * p - 1.0 : 3.0 - 4.0 * p;
    }
}

static inline double polyblep(double t, double dt)
{
    if (t < dt) { t /= dt; return t + t - t * t - 1.0; }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return t * t + t + t + 1.0; }
    return 0.0;
}

/* Réglages du son, sauf l'onde. */
static inline void chp_take(chp_t *c, const eq_t *t, double fs)
{
    c->seq = t->chp_seq;
    c->pitch = t->chp_pitch;
    c->slide = t->chp_slide;
    c->rate = t->chp_rate;
    c->hold = t->chp_hold * 0.01;
    c->len = (long)fmax(1.0, t->chp_len * 0.001 * fs);
}

/* Déclenche le son 8 bits réglé dans t, joué une fois (loop mis à 1 ensuite : maintenu). */
static inline void chp_start(sir_t *s, const eq_t *t, double fs)
{
    chp_t *c = &s->chp;
    if (!t->sir_on)
        return;
    if (!c->act)
        c->ph = c->amp = 0.0;
    c->loop = 0;
    c->wave = t->chp_wave;
    chp_take(c, t, fs);
    c->pos = 0;
    c->semi = 0;
    c->reg = 7;                                      /* départ où la suite courte n'a presque pas de composante continue */
    c->n0 = c->n1 = 0.0;
    c->act = s->act = 1;
}

/* Arrête le son en cours : fin en quelques millisecondes. */
static inline void chp_stop(chp_t *c)
{
    c->loop = 0;
    c->pos = c->len;
}

/* Triangle des puces 8 bits : 32 marches (15 à 0, puis 0 à 15), chaque marche adoucie par PolyBLEP. Trop aigu pour que ses
 * marches s'entendent : triangle ordinaire. */
static inline double chp_tri(double p, double dt)
{
    const double d32 = dt * 32.0, w = dsp_clamp((0.5 - d32) * 5.0, 0.0, 1.0);
    const double tri = p < 0.5 ? 1.0 - 4.0 * p : 4.0 * p - 3.0;
    double x = p * 32.0, v;
    int k = (int)x & 31, m;
    if (w == 0.0)
        return tri;
    x -= floor(x);
    v = (k < 16 ? 15 - k : k - 16) / 7.5 - 1.0;
    m = x < 0.5 ? k : (k + 1) & 31;                  /* marche la plus proche : descendante de 1 à 15, montante de 17 à 31 */
    if (m & 15)
        v += (m < 16 ? -1.0 : 1.0) / 15.0 * polyblep(x, d32);
    return tri + (v - tri) * w;
}

/* Ajoute le son 8 bits aux deux voies (n trames), jusqu'à sa fin. */
static inline void chp_block(chp_t *c, const eq_t *t, double fs, double *y0, double *y1, int n)
{
    const double ka = 1.0 - exp(-1.0 / (0.0007 * fs)), lvl = pow(10.0, t->chp_level / 20.0);
    double duty;
    int i, c0, dip;

    if (!t->sir_on)                                  /* plugin désactivé : fin tout de suite */
        chp_stop(c);
    if (c->loop) {
        chp_take(c, t, fs);
        c->pos %= c->len;
        if (c->wave != t->chp_wave && c->amp < 0.002 * lvl)
            c->wave = t->chp_wave;
    }
    dip = c->loop && c->wave != t->chp_wave;         /* nouvelle onde : le son s'efface d'abord, le changement ne s'entend pas */
    duty = c->wave == CHP_P12 ? 0.125 : c->wave == CHP_P25 ? 0.25 : 0.5;
    for (c0 = 0; c0 < n; c0 += SIR_CTL) {
        const int len = n - c0 < SIR_CTL ? n - c0 : SIR_CTL;
        const double x = (double)c->pos / c->len;
        double env = 0.0, dt, goal;
        if (x < 1.0) {
            const long k = (long)(c->pos * c->rate / fs);
            const int sn = CHP_SEQ[c->seq].n, st = CHP_SEQ[c->seq].st[CHP_SEQ[c->seq].loop ? k % sn : k < sn ? k : sn - 1];
            if (st != CHP_REST) {
                c->semi = st;
                env = x < c->hold ? 1.0 : fmin(15.0, ceil(15.0 * (1.0 - x) / (1.0 - c->hold))) / 15.0;
            }
        }
        dt = dsp_clamp(c->pitch * exp2((c->semi + c->slide * x) / 12.0), 5.0, fmin(12000.0, fs * 0.2)) / fs;
        if (c->wave >= CHP_NOISE)                    /* horloge du bruit : 16 pas par période */
            dt = fmin(1.0, dt * 16.0);
        goal = dip ? 0.0 : env * lvl;
        for (i = c0; i < c0 + len; i++) {
            const double p = c->ph;
            double v;
            if (c->wave >= CHP_NOISE) {
                v = c->n1;
                c->ph = p + dt;
                if (c->ph >= 1.0) {                  /* pas du registre pendant cette trame : moyenne des deux valeurs */
                    c->ph -= 1.0;
                    c->n0 = c->n1;
                    c->reg |= ((c->reg ^ (c->reg >> (c->wave == CHP_METAL ? 6 : 1))) & 1) << 15;
                    c->reg >>= 1;
                    c->n1 = c->reg & 1 ? -1.0 : 1.0;
                    v = c->n0 + (c->n1 - c->n0) * fmin(1.0, c->ph / dt);
                }
            } else {
                if (c->wave == CHP_TRI)
                    v = chp_tri(p, dt);
                else {                               /* impulsion sans composante continue, crête à 1 */
                    double q = p - duty;
                    q -= floor(q);
                    v = ((p < duty ? 1.0 : -1.0) + polyblep(p, dt) - polyblep(q, dt) + 1.0 - 2.0 * duty) / (2.0 - 2.0 * duty);
                }
                c->ph = p + dt;
                if (c->ph >= 1.0)
                    c->ph -= 1.0;
            }
            c->amp += (goal - c->amp) * ka;
            v *= c->amp;
            y0[i] += v;
            y1[i] += v;
        }
        if (c->pos < c->len)
            c->pos += len;
        if (c->loop && c->pos >= c->len)             /* maintenu : le son repart du début */
            c->pos %= c->len;
    }
    if (c->pos >= c->len && c->amp < 1e-6) {         /* fini : plus rien à calculer */
        c->act = 0;
        c->amp = 0.0;
    }
}

/* Demande de son 8 bits pendant cette période : CHP_ONCE ou CHP_HELD, à jouer ; CHP_STOP, à arrêter ; 0, rien de neuf. */
enum { CHP_STOP = -1, CHP_ONCE = 1, CHP_HELD = 2 };

/* Suit la demande dans une zone (ask) ; held : un son est maintenu. Une zone dont les traitements s'allument pendant un son
 * maintenu le prend en route, comme la sirène ; une zone qui revient après son arrêt ne le garde pas. */
static inline void chp_sync(sir_t *s, const eq_t *t, double fs, int ask, int held)
{
    if (ask == CHP_STOP || (s->chp.loop && !held))
        chp_stop(&s->chp);
    if (t->sir_on && (ask > 0 || (held && !s->chp.act))) {
        chp_start(s, t, fs);
        s->chp.loop = held;
    }
}

/* Ajoute la sirène aux deux voies (n trames). Renvoie 1 si elle a sonné pendant ce bloc. */
static inline int sir_osc(sir_t *s, const eq_t *t, double fs, double *y0, double *y1, int n)
{
    const int gate = s->gate && t->sir_on;
    double up, rel, rel8, swstep, ksm, lvl_t;
    int i, c0;

    if (!gate && !s->osc)
        return 0;
    up = 1.0 / (t->sir_attack * 0.001 * fs);
    rel = exp(-6.907755 / (t->sir_release * 0.001 * fs));
    rel8 = pow(rel, 8.0);
    swstep = t->sir_sweep / (t->sir_release * 0.001 * fs);
    ksm = 1.0 - exp(-SIR_CTL / (0.020 * fs));
    lvl_t = pow(10.0, t->sir_level / 20.0);
    if (!s->osc) {                                   /* départ : réglages pris tels quels, sans lissage */
        s->osc = 1;
        s->pitch = t->sir_pitch;
        s->lvl = lvl_t;
        s->tone = t->sir_tone;
        s->tc = svf_coef(fs, s->tone, M_SQRT1_2);
        s->ts = (svs_t){ 0, 0 };
        s->env = s->sw = s->lph = 0.0;
    }
    for (c0 = 0; c0 < n; c0 += SIR_CTL) {
        const int len = n - c0 < SIR_CTL ? n - c0 : SIR_CTL;
        double semis, dt;
        fx_approach_log(&s->pitch, t->sir_pitch, ksm);
        fx_approach(&s->lvl, lvl_t, ksm, 1e-7);
        if (fx_approach_log(&s->tone, t->sir_tone, ksm))
            s->tc = svf_coef(fs, s->tone, M_SQRT1_2);
        semis = t->sir_depth * sir_lfo_at(t->sir_lfo, s->lph) + s->sw;
        dt = fmin(s->pitch * exp2(semis / 12.0), fs * 0.45) / fs;     /* pas de phase : hauteur instantanée / fs */
        s->lph += t->sir_rate * len / fs;
        s->lph -= floor(s->lph);
        if (gate)
            s->sw = 0.0;
        else if (s->sw != t->sir_sweep) {            /* glissé pendant le relâchement, jusqu'à la valeur réglée */
            s->sw += swstep * len;
            if ((swstep >= 0 && s->sw > t->sir_sweep) || (swstep <= 0 && s->sw < t->sir_sweep))
                s->sw = t->sir_sweep;
        }
        for (i = c0; i < c0 + len; i++) {
            const double p = s->ph, a1 = s->tc.a1, a2 = s->tc.a2, a3 = s->tc.a3;
            double v, v1, v2, v3;
            switch (t->sir_wave) {
            case SIR_SINE:   v = sin(2.0 * M_PI * p); break;
            case SIR_TRI:    v = p < 0.5 ? 4.0 * p - 1.0 : 3.0 - 4.0 * p; break;
            case SIR_SAW:    v = 2.0 * p - 1.0 - polyblep(p, dt); break;
            default: {
                double q = p + 0.5;
                q -= floor(q);
                v = (p < 0.5 ? 1.0 : -1.0) + polyblep(p, dt) - polyblep(q, dt);
            }
            }
            s->ph = p + dt;
            if (s->ph >= 1.0)
                s->ph -= 1.0;
            if (gate)
                s->env = fmin(1.0, s->env + up);
            else                                     /* sous -60 dB (fin du temps réglé) : fin 8 fois plus rapide */
                s->env *= s->env > 1e-3 ? rel : rel8;
            v *= s->env * s->lvl;
            v3 = v - s->ts.s2;                       /* passe-bas de tonalité (filtre à variables d'état) */
            v1 = a1 * s->ts.s1 + a2 * v3;
            v2 = s->ts.s2 + a2 * s->ts.s1 + a3 * v3;
            s->ts.s1 = 2 * v1 - s->ts.s1;
            s->ts.s2 = 2 * v2 - s->ts.s2;
            y0[i] += v2;
            y1[i] += v2;
        }
    }
    if (!gate && s->env < 1e-6 && fabs(s->ts.s1) + fabs(s->ts.s2) < 1e-6) {   /* éteinte : plus rien à calculer */
        s->osc = 0;
        s->env = 0.0;
    }
    return 1;
}

/* Instruments des plugins (synthé, basse acid, boîte à rythmes, sampler) : chacun calcule sa période dans son tampon b[k], on[k] : il l'a remplie.
 * Renvoie leur somme, dans le premier qui sonne ; un seul sonne : son tampon tel quel ; aucun : NULL. */
enum { INS_SYNTH, INS_BASS33, INS_BEAT88, INS_SAMPLER, INS_N };
static inline double *ins_sum(double *const *b, const int *on, int n)
{
    double *sum = NULL;
    int k, i;
    for (k = 0; k < INS_N; k++) {
        if (!on[k])
            continue;
        if (!sum)
            sum = b[k];
        else
            for (i = 0; i < n; i++)
                sum[i] += b[k][i];
    }
    return sum;
}

/* Sirène, son 8 bits et instruments, ajoutés aux deux voies (n trames). Renvoie 1 si l'un d'eux a sonné pendant ce bloc. */
static inline int sir_block(sir_t *s, const eq_t *t, double fs, double *y0, double *y1, int n)
{
    int on = sir_osc(s, t, fs, y0, y1, n);
    if (s->chp.act) {
        chp_block(&s->chp, t, fs, y0, y1, n);
        on = 1;
    }
    if (s->ext) {
        int i;
        for (i = 0; i < n; i++) {
            y0[i] += s->ext[i];
            y1[i] += s->ext[i];
        }
        s->ext += n;
        on = 1;
    }
    s->act = s->osc || s->chp.act;
    return on;
}

#endif
