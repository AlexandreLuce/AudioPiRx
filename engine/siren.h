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
 */
#ifndef SIREN_H
#define SIREN_H

enum { SIR_SINE, SIR_TRI, SIR_SQUARE, SIR_SAW };
enum { LFO_SINE, LFO_TRI, LFO_SQUARE, LFO_UP, LFO_DOWN };
#define SIR_LEVEL_MAX (-3.0)            /* niveau le plus fort de la sirène, dBFS */
#define SIR_CTL       16                /* trames entre deux calculs de la hauteur (modulation, glissé) */

typedef struct {
    int    gate;            /* déclenchée (fichier de commande, échéance comprise) */
    int    act;             /* en calcul : déclenchée, ou relâchement pas fini */
    double env;             /* enveloppe, 0 à 1 */
    double ph, lph;         /* phases de l'oscillateur et de la modulation, 0 à 1 */
    double sw;              /* glissé en cours, demi-tons */
    double pitch, lvl, tone;    /* hauteur, niveau linéaire et tonalité appliqués (lissés) */
    svs_t  ts;              /* passe-bas de tonalité */
    svf_t  tc;
} sir_t;

/* Sirène déclenchée, ou relâchement pas fini. */
static inline int sir_want(const sir_t *s, const eq_t *t) { return s->act || (s->gate && t->sir_on); }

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

/* Ajoute la sirène aux deux voies (n trames). Renvoie 1 si elle a sonné pendant ce bloc. */
static inline int sir_block(sir_t *s, const eq_t *t, double fs, double *y0, double *y1, int n)
{
    const int gate = s->gate && t->sir_on;
    double up, rel, rel8, swstep, ksm, lvl_t;
    int i, c0;

    if (!gate && !s->act)
        return 0;
    up = 1.0 / (t->sir_attack * 0.001 * fs);
    rel = exp(-6.907755 / (t->sir_release * 0.001 * fs));
    rel8 = pow(rel, 8.0);
    swstep = t->sir_sweep / (t->sir_release * 0.001 * fs);
    ksm = 1.0 - exp(-SIR_CTL / (0.020 * fs));
    lvl_t = pow(10.0, t->sir_level / 20.0);
    if (!s->act) {                                   /* départ : réglages pris tels quels, sans lissage */
        s->act = 1;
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
        s->act = 0;
        s->env = 0.0;
    }
    return 1;
}

#endif
