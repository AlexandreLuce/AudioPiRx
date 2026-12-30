/*
 * mixer.h : mixage d'une zone d'AudioPiRx, départs et retours d'effets, repris d'AudioPiTx (mêmes clés de fichier, même
 * plugin « Mixage »). Inclus par eq.h, après les effets.
 *
 * Plugin « Mixage » en service et hors bypass : les effets ne sont plus en série dans le son, mais branchés comme sur une
 * table de mixage. Quatre voies, les sources A, B, C de la zone et la sirène (sons 8 bits compris), avec chacune un fader,
 * une coupure et un départ vers chaque effet ; quatre effets (filtres résonants, délai, écho, réverbération), chacun avec
 * un retour réglable et une coupure. Un seul réglage, appliqué dans chaque zone traitée à ses propres sources.
 * - Son direct : la somme A + B + C de la zone (mix.h), qui passe comme d'habitude par les égaliseurs. Les faders de A, B
 *   et C agissent dans cette somme (mix_run_mx) ; leurs départs sont pris sur chaque source seule, après son niveau et son
 *   correcteur de la page Mixage, avant les égaliseurs. La sortie ajoute à la somme la sirène et les quatre retours.
 * - Les effets ne rendent ici que leur son propre : les départs remplacent l'envoi de l'écho et de la réverbération
 *   (« niveau ») et le mélange du délai, sans effet tant que le mixage est en service. Un effet en bypass ou dont le plugin
 *   est arrêté ne reçoit plus rien et se tait (répétitions et traîne s'éteignent d'elles-mêmes, comme d'habitude).
 * - Départs pris après le fader (la voie baissée, ses départs baissent avec elle) ou avant (l'effet seul s'entend, fader
 *   fermé). Voie coupée : ses départs aussi, dans les deux cas ; ce qui est déjà dans les effets s'y éteint.
 * - Filtres résonants : en départ et retour, ou en série sur le son de la zone (après les égaliseurs : son direct
 *   seulement, les départs sont pris avant), ou en série sur la sirène, avant son fader et ses départs.
 * - Un effet peut en alimenter un autre, placé après lui (filtre, délai, écho, réverbération) : son retour, réglage et
 *   coupure compris, part aussi dans l'autre. Jamais en arrière : aucune boucle, donc aucun accrochage possible.
 * - Passage des effets en série au mixage, et retour : les effets en série sont un cas particulier de cette matrice
 *   (filtres sur la somme, qui part dans tous les effets). Le mixage part donc de ces gains-là et glisse vers les siens en
 *   quelques dizaines de ms, sans clic et sans vider les effets ; pareil au retour.
 * - Un effet qui ne reçoit rien n'est plus calculé une fois éteint ; faders à 0 dB et effets muets : son au bit près.
 */
#ifndef MIXER_H
#define MIXER_H

#define MXS_SUM  0                                   /* signaux : somme de la zone, voies, retours des effets */
#define MXS_CH   1
#define MXS_FX   (MXS_CH + MX_CH)
#define MXS_N    (MXS_FX + MX_FX)
#define MXD_OUT  MX_FX                               /* destinations : effets, puis sortie */
#define MXD_N    (MX_FX + 1)

typedef struct {
    int    act;                 /* en service, ou en route vers les effets en série */
    int    dirty;               /* réglage changé : gains visés à refaire, repos à reprendre */
    int    rest;                /* au repos dans la zone en silence : gains déjà en place */
    double tg[MXS_N][MXD_N];    /* gains visés : [signal][destination] */
    double g[MXS_N][MXD_N];     /* gains appliqués en fin de bloc précédent */
    int    place;               /* place en cours des filtres : MXF_SEND, MXF_ZONE, MXF_SIR */
    double fon;                 /* retour des filtres en départ et retour (fondu avec leur bypass) */
    int    fseat;               /* filtres arrêtés faute de son (résonance éteinte), prêts à repartir */
    double pk[MXS_N];           /* crêtes en sortie depuis le dernier relevé (sirène et retours) */
    /* posés par l'appelant avant chaque période (mix_run_mx) */
    const double *in[MX_NSRC];  /* sources A, B, C seules : len trames de gauche, puis len de droite ; NULL : silence */
    long   len;
    double pad;                 /* la somme arrive divisée par pad (marge des faders au-dessus de 0 dB) */
} mixer_t;

static inline int mx_want(const eq_t *t) { return t->mix_on && !t->mix_bypass; }

static inline double mx_lin(double db) { return db <= MX_OFF_DB ? 0.0 : db == 0.0 ? 1.0 : pow(10.0, db / 20.0); }

/* Fader de la voie c (linéaire), coupure comprise. */
static inline double mx_fader(const eq_t *t, int c) { return t->mix_mute[c] ? 0.0 : mx_lin(t->mix_level[c]); }

/* Départs de la voie c, avant leur réglage : pris avant ou après le fader. */
static inline double mx_base(const eq_t *t, int c) { return t->mix_mute[c] ? 0.0 : t->mix_pre[c] ? 1.0 : mx_fader(t, c); }

/* L'une des sources A, B, C part vers l'effet f. */
static inline int mx_sent(const eq_t *t, int f)
{
    int c;
    for (c = 0; c < MX_NSRC; c++)
        if (t->mix_send[c][f] > 0.0 && mx_base(t, c) > 0.0)
            return 1;
    return 0;
}

/* Mixage à calculer : en service, ou en route vers les effets en série ; l'appelant donne alors les sources seules. */
static inline int mx_active(const mixer_t *x, const eq_t *t) { return x->act || mx_want(t); }

/* Gains de la matrice : ceux du mixage, ou (on = 0) ceux qui reproduisent les effets en série. */
static inline void mx_gains(const eq_t *t, int on, double g[MXS_N][MXD_N])
{
    int c, a, b;
    memset(g, 0, sizeof(double) * MXS_N * MXD_N);
    g[MXS_SUM][MXD_OUT] = 1.0;                       /* faders de A, B, C : déjà dans la somme */
    if (!on) {
        for (b = MX_DLY; b <= MXD_OUT; b++) {
            g[MXS_SUM][b] = g[MXS_CH + MX_SIR][b] = 1.0;
            for (a = MX_DLY; a < b; a++)
                g[MXS_FX + a][b] = 1.0;
        }
        return;
    }
    g[MXS_CH + MX_SIR][MXD_OUT] = mx_fader(t, MX_SIR);
    for (c = 0; c < MX_CH; c++)
        for (b = 0; b < MX_FX; b++)
            g[MXS_CH + c][b] = b == MX_FLT && t->mix_flt != MXF_SEND ? 0.0 : mx_base(t, c) * t->mix_send[c][b] / 100.0;
    for (a = 0; a < MX_FX; a++) {
        const double r = t->mix_rmute[a] ? 0.0 : mx_lin(t->mix_ret[a]);
        if (a == MX_FLT && t->mix_flt != MXF_SEND)
            continue;
        g[MXS_FX + a][MXD_OUT] = r;
        for (b = a + 1; b < MX_FX; b++)
            g[MXS_FX + a][b] = t->mix_feed[a][b] ? r : 0.0;
    }
}

/* Directement au réglage du mixage, sans passer par les effets en série ; filtres au repos (fondu d'entrée). */
static inline void mx_init(mixer_t *x, const eq_t *t)
{
    x->act = mx_want(t);
    mx_gains(t, x->act, x->tg);
    memcpy(x->g, x->tg, sizeof x->g);
    x->place = x->act ? t->mix_flt : MXF_ZONE;
    x->fon = 0.0;
    x->dirty = x->rest = x->fseat = 0;
}

/* Filtres prêts à repartir sans fondu, à leur place. */
static inline void mx_fseat(mixer_t *x, const eq_t *t, fltu_t fu[2], int on)
{
    int j;
    for (j = 0; j < 2; j++) {
        const fset_t f = fset(t, j);
        fltu_seat(&fu[j], &f, on);
    }
    x->fon = x->place == MXF_SEND && (fu[0].mix != 0.0 || fu[1].mix != 0.0) ? 1.0 : 0.0;
}

/* Résonance des deux filtres éteinte (-240 dB). */
static inline int mx_fquiet(const fltu_t fu[2])
{
    int j, i;
    for (j = 0; j < 2; j++) {
        const double *a = &fu[j].st[0][0].s1, *b = &fu[j].kst[0][0].s1;
        for (i = 0; i < (int)(sizeof fu[j].st / sizeof(double)); i++)
            if (fabs(a[i]) + fabs(b[i]) > 1e-12)
                return 0;
    }
    return 1;
}

/* Zone en silence, plus rien ne sonne : réglages en place tout de suite, une fois pour toutes ; rien d'autre à calculer. */
static inline void mx_rest(mixer_t *x, const eq_t *t, fltu_t fu[2])
{
    if (x->rest || !mx_active(x, t))
        return;
    mx_init(x, t);
    mx_fseat(x, t, fu, t->flt_on);
    x->rest = 1;
}

/* Une source A, B ou C seule arrive (le mixage peut avoir à la rendre par un effet, même fader fermé). */
static inline int mx_live(const mixer_t *x) { return x->in[0] || x->in[1] || x->in[2]; }

/* Somme dans b les signaux (0 à ns - 1) qui partent vers dst, chacun avec sa rampe de gain de g0 à g1 ; dry : gain du son
 * direct (somme et voies ; NULL : 1). peak (facultatif) : crête de chaque signal dans cette somme. 1 si un signal y entre. */
static inline int mx_bus(const double *const src[MXS_N][2], const int act[MXS_N], int ns, int dst, double g0[MXS_N][MXD_N],
                         double g1[MXS_N][MXD_N], const double *dry, double b[2][EQ_BLK], int n, double *peak)
{
    const double rn = 1.0 / n;
    int s, ch, i, fed = 0;
    memset(b[0], 0, (size_t)n * sizeof(double));
    memset(b[1], 0, (size_t)n * sizeof(double));
    for (s = 0; s < ns; s++) {
        const double a = g0[s][dst], st = (g1[s][dst] - a) * rn, *dr = s < MXS_FX ? dry : NULL;
        double pk = 0.0;
        if (!act[s] || (a == 0.0 && st == 0.0))
            continue;
        fed = 1;
        for (ch = 0; ch < 2; ch++) {
            const double *x = src[s][ch];
            double *o = b[ch];
            if (st == 0.0 && !dr)                    /* cas courant : gain stable */
                for (i = 0; i < n; i++)
                    o[i] += x[i] * a;
            else
                for (i = 0; i < n; i++)
                    o[i] += x[i] * (a + st * (i + 1)) * (dr ? dr[i] : 1.0);
            if (peak && s >= MXS_CH)                 /* gain qui glisse : le plus grand des deux bouts */
                for (i = 0; i < n; i++)
                    pk = fmax(pk, fabs(x[i]));
        }
        if (peak)
            peak[s] = fmax(peak[s], pk * fmax(a, g1[s][dst]));
    }
    return fed;
}

/* Voies, effets et retours, sur les n trames de y (somme de la zone, en place), à la place des effets en série. off : place
 * du bloc dans la période. Renvoie 1 si le son a été modifié. */
static inline int mx_block(mixer_t *x, const eq_t *t, double fs, fltu_t fu[2], sir_t *sir, dly_t *dly, fx_t *fx,
                           double y[2][EQ_BLK], int n, long off)
{
    const double k = 1.0 - exp(-n / (0.010 * fs)), fstep = n / (0.020 * fs);
    const int want = mx_want(t), place = want ? t->mix_flt : MXF_ZONE;
    const double fxs = t->fx_on && !t->fx_bypass ? 1.0 : 0.0;
    double g0[MXS_N][MXD_N], sig[MXS_N][2][EQ_BLK], b[2][EQ_BLK], dry[EQ_BLK], f0, f1;
    double *bp[2] = { b[0], b[1] }, *fl[2];
    const double *src[MXS_N][2], *dr = NULL;
    int act[MXS_N] = { 0 }, i, j, ch, fed, fon, same = 1, mod = 0;

    if (!x->act) {                                   /* départ : gains des effets en série, filtres sur la somme */
        mx_gains(t, 0, x->g);
        x->act = x->dirty = 1;
        x->place = MXF_ZONE;
        x->fon = 0.0;
    }
    if (x->dirty) {
        mx_gains(t, want, x->tg);
        x->dirty = x->fseat = 0;
    }
    x->rest = 0;
    memcpy(g0, x->g, sizeof g0);
    for (i = 0; i < MXS_N; i++)
        for (j = 0; j < MXD_N; j++) {
            fx_approach(&x->g[i][j], x->tg[i][j], k, 1e-4);
            same &= x->g[i][j] == x->tg[i][j];
        }

    for (i = 0; i < MXS_N; i++)
        for (ch = 0; ch < 2; ch++)
            src[i][ch] = i == MXS_SUM ? y[ch] : sig[i][ch];
    act[MXS_SUM] = 1;
    for (i = 0; i < MX_NSRC; i++)                    /* sources A, B, C seules */
        if (x->in[i]) {
            act[MXS_CH + i] = 1;
            src[MXS_CH + i][0] = x->in[i] + off;
            src[MXS_CH + i][1] = x->in[i] + x->len + off;
        }
    if (sir_want(sir, t)) {                          /* sirène et son 8 bits : leur voie */
        memset(sig[MXS_CH + MX_SIR], 0, sizeof sig[0]);
        act[MXS_CH + MX_SIR] = sir_block(sir, t, fs, sig[MXS_CH + MX_SIR][0], sig[MXS_CH + MX_SIR][1], n);
    }
    /* filtres : sur leur départ, ou en série. Place changée : fondu vers le son sans filtre (retour fermé, en départ et
     * retour), puis reprise à l'autre place */
    fon = t->flt_on && place == x->place;
    f0 = f1 = x->fon;
    i = x->place == MXF_SEND ? MXS_FX + MX_FLT : x->place == MXF_ZONE ? MXS_SUM : MXS_CH + MX_SIR;
    fl[0] = i == MXS_SUM ? y[0] : sig[i][0];
    fl[1] = i == MXS_SUM ? y[1] : sig[i][1];
    if (x->place == MXF_SEND) {
        fed = mx_bus(src, act, MXS_FX, MX_FLT, g0, x->g, NULL, sig[i], n, NULL);
        f1 = fon && (!t->flt_bypass || !t->flt2_bypass) ? fmin(1.0, f0 + fstep) : fmax(0.0, f0 - fstep);
    } else
        fed = act[i];
    if (fed)
        x->fseat = 0;
    if (!fed && (x->fseat || mx_fquiet(fu))) {       /* plus rien n'entre, résonance éteinte : plus de calcul */
        if (!x->fseat)
            mx_fseat(x, t, fu, fon);
        x->fseat = 1;
    } else {
        if (x->place == MXF_SIR && !act[i]) {        /* sirène muette : la résonance du filtre s'éteint */
            memset(sig[i], 0, sizeof sig[i]);
            act[i] = fu[0].mix != 0.0 || fu[1].mix != 0.0;
        }
        for (j = 0; j < 2; j++) {
            const fset_t f = fset(t, j);
            mod |= flt_unit(&fu[j], &f, fon, fs, fl[0], fl[1], n);
        }
        mod &= x->place == MXF_ZONE;                 /* ailleurs, la somme n'est pas touchée : leur retour compte à part */
        x->fon = f1;
        if (x->place == MXF_SEND) {
            act[i] = f0 != 0.0 || f1 != 0.0;
            if (f0 != 1.0 || f1 != 1.0)
                for (ch = 0; ch < 2; ch++)
                    for (j = 0; j < n; j++)
                        fl[ch][j] *= f0 + (f1 - f0) * (j + 1.0) / n;
        }
    }
    if (place != x->place && fu[0].mix == 0.0 && fu[1].mix == 0.0 && x->fon == 0.0) {
        x->place = place;
        x->fseat = 0;
    }
    /* délai, écho, réverbération : chacun sur la somme de ses départs */
    if (dly->ok) {
        const double r0 = dly->act ? dly->dry : 1.0;
        i = MXS_FX + MX_DLY;
        fed = mx_bus(src, act, i, MX_DLY, g0, x->g, NULL, b, n, NULL);
        fl[0] = sig[i][0];
        fl[1] = sig[i][1];
        act[i] = dly_block(dly, t, fs, bp, fl, n, !fed, dry, want);
        if (act[i] && (r0 != 1.0 || dly->dry != 1.0))
            dr = dry;
    }
    if (fx->ok)
        for (j = MX_ECHO; j <= MX_REV; j++) {
            const double st = want ? fxs : fx_send(t, j == MX_ECHO ? t->echo_level : t->rev_level);
            i = MXS_FX + j;
            fed = mx_bus(src, act, i, j, g0, x->g, dr, b, n, NULL);
            memset(sig[i], 0, sizeof sig[i]);
            fl[0] = sig[i][0];
            fl[1] = sig[i][1];
            act[i] = j == MX_ECHO ? echo_block(fx, t, fs, bp, fl, n, st, !fed) : rev_block(fx, t, fs, bp, fl, n, st, !fed);
        }
    /* sortie ; rien à ajouter à la somme : y reste tel quel */
    mod |= dr != NULL;
    for (i = MXS_CH; i < MXS_N; i++)
        mod |= act[i] && (g0[i][MXD_OUT] != 0.0 || x->g[i][MXD_OUT] != 0.0);
    if (mod) {
        mx_bus(src, act, MXS_N, MXD_OUT, g0, x->g, dr, b, n, x->pk);
        for (ch = 0; ch < 2; ch++)
            memcpy(y[ch], b[ch], (size_t)n * sizeof(double));
    }
    if (!want && same && x->place == MXF_ZONE)       /* revenu aux effets en série : ils reprennent là où ils en sont */
        x->act = 0;
    return mod;
}

#endif
