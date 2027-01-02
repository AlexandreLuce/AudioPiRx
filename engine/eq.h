/*
 * eq.h : égaliseurs d'AudioPiRx, repris d'AudioPiTx (mêmes réglages, mêmes clés de fichier, mêmes plugins).
 *
 *   égaliseur paramétrique 4 bandes + gain de sortie   (plugin « Égaliseur paramétrique », dsp « peq »)
 *   égaliseur graphique 10 bandes, 31 Hz à 16 kHz      (plugin « Égaliseur 10 bandes », dsp « geq10 »)
 *
 * Ils traitent le son stéréo de la source choisie, avant le flux audio commun (plugins) et avant le volume et le
 * mode de sortie (dsp.h). Chacun n'est en service que si son plugin est activé (EQ_ON, GEQ_ON, écrits par la page
 * web) et hors bypass ; mise en service, bypass et réglages changent sans clic (fondu, gains et fréquences qui
 * glissent). Hors service, le son les traverse sans calcul : la sortie reste identique au bit près.
 *
 * Fichier de réglage (KEY=VALUE, /etc/default/audiopirx-eq ; en cours : /run/audiopirx-web/eq) :
 *   EQ_ON EQ_BYPASS EQ_GAIN  EQ_Bn_SHELF EQ_Bn_GAIN EQ_Bn_FREQ EQ_Bn_Q EQ_Bn_KILL EQ_Bn_BYPASS (n = 1 à 4)
 *   GEQ_ON GEQ_BYPASS GEQ_1 … GEQ_10
 *   FLT_ON FLT_BYPASS FLT_TYPE FLT_SLOPE FLT_FREQ FLT_RES FLT_GAIN FLT_KILL             (plugin « Filtre résonant »)
 *   FLT2_BYPASS FLT2_TYPE FLT2_SLOPE FLT2_FREQ FLT2_RES FLT2_GAIN FLT2_KILL           (second filtre, même plugin)
 *   SIR_ON SIR_WAVE SIR_PITCH SIR_LFO SIR_RATE SIR_DEPTH SIR_SWEEP SIR_ATTACK SIR_RELEASE SIR_TONE SIR_LEVEL
 *                                                                                          (plugin « Sirène dub »)
 *   CHP_WAVE CHP_PITCH CHP_SLIDE CHP_SEQ CHP_RATE CHP_LEN CHP_HOLD CHP_LEVEL CHP_SEL     (sons 8 bits, même plugin)
 *   DLY_ON DLY_BYPASS DLY_MODE DLY_TIME DLY_FB DLY_MIX DLY_TONE DLY_LOW DLY_DRIVE DLY_MOD
 *                                                                                    (plugin « Délai analogique »)
 *   FX_ON FX_BYPASS ECHO_LEVEL ECHO_TIME ECHO_FB ECHO_TONE ECHO_PING
 *   REV_LEVEL REV_SIZE REV_TIME REV_DAMP REV_PRE                              (plugin « Écho et réverbération »)
 *   MIX_ON MIX_BYPASS MIX_v_LEVEL MIX_v_MUTE MIX_v_PRE MIX_v_e (départ) MIX_e_RET MIX_e_MUTE MIX_FLT_POS
 *   MIX_e_f (retour de l'effet e dans f) ; voies v : A B C SIR ; effets e, f : FLT DLY ECHO REV     (plugin « Mixage »)
 *   LIM_ON                                                       (limiteur, bouton de la console, sans plugin)
 *
 * Calcul par blocs (au plus EQ_BLK trames) et par étages : chaque filtre passe sur toute une tranche, son état
 * reste dans les registres. Une bande à 0 dB (filtre neutre) dont l'état s'est éteint n'est plus calculée ; quand
 * plus rien ne modifie le son, il traverse sans calcul et reste identique au bit près.
 */
#ifndef EQ_H
#define EQ_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp.h"
#include "eqfit.h"
#include "mix.h"

#define EQ_NB      4
#define EQ_NG      10
#define EQ_GEQ_Q   1.41            /* une octave de large */
#define EQ_KILL_DB (-40.0)
#define EQ_SUB     32              /* trames entre deux calculs des coefficients pendant un glissement */
#define EQ_BLK     256             /* trames traitées d'un bloc */

/* Mixage (mixer.h) : voies, effets dans l'ordre où l'un peut alimenter le suivant, et place des filtres résonants */
enum { MX_A, MX_B, MX_C, MX_SIR, MX_CH };
enum { MX_FLT, MX_DLY, MX_ECHO, MX_REV, MX_FX };
enum { MXF_SEND, MXF_ZONE, MXF_SIR };                 /* départ et retour, ou en série : son de la zone, sirène */
#define MX_NSRC    MX_SIR                             /* sources de la zone : A, B, C */
#define MX_OFF_DB  (-40.0)                            /* fader ou retour tout en bas : fermé (silence) */
#define MX_MAX_DB  6.0
_Static_assert(MX_NSRC == MIX_NS, "une voie de mixage par source de la zone");

typedef struct {
    int    shelf, kill, byp;
    double gain, freq, q;
} eq_band_t;

typedef struct {
    int       eq_on, bypass;
    double    gain;
    eq_band_t b[EQ_NB];
    int       geq_on, geq_bypass;
    double    geq[EQ_NG];
    int       flt_on, flt_bypass, flt_type, flt_slope;     /* filtre résonant : FLT_LP, FLT_HP, FLT_BP ; 12 / 24 dB */
    double    flt_freq, flt_res, flt_gain;                 /* Hz, 0 à 100 %, dB */
    int       fx_on, fx_bypass, echo_ping;                 /* écho et réverbération */
    double    echo_level, echo_time, echo_fb, echo_tone;   /* %, ms, %, Hz */
    double    rev_level, rev_size, rev_time, rev_damp, rev_pre;   /* %, %, s, %, ms */
    int       flt_kill;                                    /* kill du filtre 1 : la bande qu'il laisse passer est retirée */
    int       flt2_bypass, flt2_type, flt2_slope, flt2_kill;      /* filtre 2, en série après le premier */
    double    flt2_freq, flt2_res, flt2_gain;
    int       sir_on, sir_wave, sir_lfo;                   /* sirène dub : SIR_…, LFO_… */
    double    sir_pitch, sir_rate, sir_depth, sir_sweep;   /* Hz, Hz, demi-tons (±), demi-tons */
    double    sir_attack, sir_release, sir_tone, sir_level;       /* ms, ms, Hz, dBFS */
    int       chp_wave, chp_seq, chp_sel;                  /* son 8 bits en cours : CHP_…, motif, numéro (affichage) */
    double    chp_pitch, chp_slide, chp_rate, chp_len;     /* Hz au départ, demi-tons jusqu'à la fin, notes/s, ms */
    double    chp_hold, chp_level;                         /* % de la durée à plein niveau, dBFS (commun à tous) */
    int       dly_on, dly_bypass, dly_mode;                /* délai analogique : DLY_TAPE, DLY_BBD */
    double    dly_time, dly_fb, dly_mix, dly_tone, dly_low, dly_drive, dly_mod;   /* ms, 0 à 110 %, %, Hz, Hz, %, % */
    int       lim_on;                                      /* limiteur, en dernier */
    int       mix_on, mix_bypass, mix_flt, mix_zone;       /* mixage ; zone 0 : toutes ; place des filtres : MXF_… */
    double    mix_level[MX_CH], mix_send[MX_CH][MX_FX];    /* fader de chaque voie, dB ; départ vers chaque effet, 0 à 100 % */
    int       mix_mute[MX_CH], mix_pre[MX_CH];             /* voie coupée, départs compris ; départs pris avant le fader */
    double    mix_ret[MX_FX];                              /* retour de chaque effet, dB */
    int       mix_rmute[MX_FX], mix_feed[MX_FX][MX_FX];    /* retour coupé ; [a][b] : retour de a aussi dans b (b après a) */
} eq_t;

#include "fx.h"
#include "siren.h"
#include "delay.h"
#include "mixer.h"
#include "limiter.h"

static const double EQ_GEQ_F[EQ_NG] = { 31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
static const struct { double fmin, fmax, f, q; int can_shelf, shelf; } EQ_LIM[EQ_NB] = {
    { 20, 2000, 100.0, 0.71, 1, 1 }, { 40, 8000, 400.0, 1.0, 0, 0 },
    { 200, 16000, 2500.0, 1.0, 0, 0 }, { 1000, 20000, 8000.0, 0.71, 1, 1 }
};


static inline void eq_default(eq_t *e)
{
    int i;
    memset(e, 0, sizeof *e);
    for (i = 0; i < EQ_NB; i++) {
        e->b[i].shelf = EQ_LIM[i].shelf;
        e->b[i].freq = EQ_LIM[i].f;
        e->b[i].q = EQ_LIM[i].q;
    }
    e->flt_bypass = 1;
    e->flt_freq = 1000.0;
    e->flt_res = 25.0;
    e->fx_bypass = 1;
    e->echo_level = 20.0;
    e->echo_time = 350.0;
    e->echo_fb = 30.0;
    e->echo_tone = 6000.0;
    e->rev_level = 25.0;
    e->rev_size = 60.0;
    e->rev_time = 2.0;
    e->rev_damp = 40.0;
    e->rev_pre = 20.0;
    e->flt2_bypass = 1;                              /* filtre 2 : passe-haut 150 Hz */
    e->flt2_type = FLT_HP;
    e->flt2_freq = 150.0;
    e->flt2_res = 25.0;
    e->sir_wave = SIR_SQUARE;                        /* sirène : carré 600 Hz, triangle 4 Hz ± 5 demi-tons */
    e->sir_pitch = 600.0;
    e->sir_lfo = LFO_TRI;
    e->sir_rate = 4.0;
    e->sir_depth = 5.0;
    e->sir_sweep = -12.0;
    e->sir_attack = 5.0;
    e->sir_release = 600.0;
    e->sir_tone = 6000.0;
    e->sir_level = -18.0;
    e->chp_wave = CHP_P50;                           /* son 8 bits : « pièce », deux notes */
    e->chp_pitch = 880.0;
    e->chp_seq = 1;
    e->chp_rate = 14.0;
    e->chp_len = 450.0;
    e->chp_hold = 15.0;
    e->chp_level = -18.0;
    e->chp_sel = 1;
    e->dly_bypass = 1;                               /* délai : bande, 350 ms */
    e->dly_time = 350.0;
    e->dly_fb = 35.0;
    e->dly_mix = 30.0;
    e->dly_tone = 4500.0;
    e->dly_low = 80.0;
    e->dly_drive = 20.0;
    e->dly_mod = 20.0;
    e->mix_bypass = 1;                               /* mixage : faders et retours à 0 dB, sirène vers écho et réverbération */
    e->mix_send[MX_SIR][MX_ECHO] = 50.0;
    e->mix_send[MX_SIR][MX_REV] = 30.0;
}

static inline void eq_sanitize(eq_t *e, double fs)
{
    int i, j;
    e->eq_on = !!e->eq_on;
    e->bypass = !!e->bypass;
    e->gain = dsp_clamp(e->gain, -24.0, 12.0);
    for (i = 0; i < EQ_NB; i++) {
        eq_band_t *b = &e->b[i];
        b->shelf = EQ_LIM[i].can_shelf ? !!b->shelf : 0;
        b->kill = !!b->kill;
        b->byp = !!b->byp;
        b->gain = dsp_clamp(b->gain, -12.0, 12.0);
        b->freq = dsp_clamp(b->freq, EQ_LIM[i].fmin, fmin(EQ_LIM[i].fmax, fs * 0.45));
        b->q = dsp_clamp(b->q, 0.3, b->shelf ? 2.0 : 5.0);
    }
    e->geq_on = !!e->geq_on;
    e->geq_bypass = !!e->geq_bypass;
    for (i = 0; i < EQ_NG; i++)
        e->geq[i] = dsp_clamp(e->geq[i], -12.0, 12.0);
    e->flt_on = !!e->flt_on;
    e->flt_bypass = !!e->flt_bypass;
    e->flt_type = e->flt_type == FLT_HP || e->flt_type == FLT_BP ? e->flt_type : FLT_LP;
    e->flt_slope = !!e->flt_slope;
    e->flt_freq = dsp_clamp(e->flt_freq, 20.0, fmin(20000.0, fs * 0.45));
    e->flt_res = dsp_clamp(e->flt_res, 0.0, 100.0);
    e->flt_gain = dsp_clamp(e->flt_gain, -24.0, 12.0);
    e->fx_on = !!e->fx_on;
    e->fx_bypass = !!e->fx_bypass;
    e->echo_ping = !!e->echo_ping;
    e->echo_level = dsp_clamp(e->echo_level, 0.0, 100.0);
    e->echo_time = dsp_clamp(e->echo_time, ECHO_MIN_MS, ECHO_MAX_MS);
    e->echo_fb = dsp_clamp(e->echo_fb, 0.0, 95.0);
    e->echo_tone = dsp_clamp(e->echo_tone, 500.0, fmin(20000.0, fs * 0.45));
    e->rev_level = dsp_clamp(e->rev_level, 0.0, 100.0);
    e->rev_size = dsp_clamp(e->rev_size, 0.0, 100.0);
    e->rev_time = dsp_clamp(e->rev_time, 0.2, 10.0);
    e->rev_damp = dsp_clamp(e->rev_damp, 0.0, 100.0);
    e->rev_pre = dsp_clamp(e->rev_pre, 0.0, REV_PRE_MAX);
    e->flt_kill = !!e->flt_kill;
    e->flt2_bypass = !!e->flt2_bypass;
    e->flt2_type = e->flt2_type == FLT_LP || e->flt2_type == FLT_BP ? e->flt2_type : FLT_HP;
    e->flt2_slope = !!e->flt2_slope;
    e->flt2_freq = dsp_clamp(e->flt2_freq, 20.0, fmin(20000.0, fs * 0.45));
    e->flt2_res = dsp_clamp(e->flt2_res, 0.0, 100.0);
    e->flt2_gain = dsp_clamp(e->flt2_gain, -24.0, 12.0);
    e->flt2_kill = !!e->flt2_kill;
    e->sir_on = !!e->sir_on;
    e->sir_wave = e->sir_wave >= SIR_SINE && e->sir_wave <= SIR_SAW ? e->sir_wave : SIR_SQUARE;
    e->sir_pitch = dsp_clamp(e->sir_pitch, 30.0, fmin(5000.0, fs * 0.2));
    e->sir_lfo = e->sir_lfo >= LFO_SINE && e->sir_lfo <= LFO_DOWN ? e->sir_lfo : LFO_TRI;
    e->sir_rate = dsp_clamp(e->sir_rate, 0.05, 40.0);
    e->sir_depth = dsp_clamp(e->sir_depth, 0.0, 24.0);
    e->sir_sweep = dsp_clamp(e->sir_sweep, -36.0, 36.0);
    e->sir_attack = dsp_clamp(e->sir_attack, 1.0, 2000.0);
    e->sir_release = dsp_clamp(e->sir_release, 5.0, 8000.0);
    e->sir_tone = dsp_clamp(e->sir_tone, 200.0, fmin(20000.0, fs * 0.45));
    e->sir_level = dsp_clamp(e->sir_level, -60.0, SIR_LEVEL_MAX);
    e->chp_wave = e->chp_wave >= 0 && e->chp_wave < CHP_NWAVE ? e->chp_wave : CHP_P50;
    e->chp_pitch = dsp_clamp(e->chp_pitch, 30.0, 5000.0);
    e->chp_slide = dsp_clamp(e->chp_slide, -48.0, 48.0);
    e->chp_seq = e->chp_seq >= 0 && e->chp_seq < CHP_NSEQ ? e->chp_seq : 0;
    e->chp_rate = dsp_clamp(e->chp_rate, 1.0, 40.0);
    e->chp_len = dsp_clamp(e->chp_len, 20.0, 3000.0);
    e->chp_hold = dsp_clamp(e->chp_hold, 0.0, 100.0);
    e->chp_level = dsp_clamp(e->chp_level, -60.0, SIR_LEVEL_MAX);
    e->chp_sel = e->chp_sel >= 0 && e->chp_sel <= CHP_NSEL ? e->chp_sel : 0;
    e->dly_on = !!e->dly_on;
    e->dly_bypass = !!e->dly_bypass;
    e->dly_mode = e->dly_mode == DLY_BBD ? DLY_BBD : DLY_TAPE;
    e->dly_time = dsp_clamp(e->dly_time, DLY_MIN_MS, DLY_MAX_MS);
    e->dly_fb = dsp_clamp(e->dly_fb, 0.0, DLY_FB_MAX);
    e->dly_mix = dsp_clamp(e->dly_mix, 0.0, 100.0);
    e->dly_tone = dsp_clamp(e->dly_tone, 500.0, fmin(20000.0, fs * 0.45));
    e->dly_low = dsp_clamp(e->dly_low, 20.0, 1000.0);
    e->dly_drive = dsp_clamp(e->dly_drive, 0.0, 100.0);
    e->dly_mod = dsp_clamp(e->dly_mod, 0.0, 100.0);
    e->lim_on = !!e->lim_on;
    e->mix_on = !!e->mix_on;
    e->mix_bypass = !!e->mix_bypass;
    e->mix_flt = e->mix_flt == MXF_ZONE || e->mix_flt == MXF_SIR ? e->mix_flt : MXF_SEND;
    e->mix_zone = e->mix_zone >= 0 && e->mix_zone <= DSP_MAX_ZONES ? e->mix_zone : 0;
    for (i = 0; i < MX_CH; i++) {
        e->mix_level[i] = dsp_clamp(e->mix_level[i], MX_OFF_DB, MX_MAX_DB);
        e->mix_mute[i] = !!e->mix_mute[i];
        e->mix_pre[i] = !!e->mix_pre[i];
        for (j = 0; j < MX_FX; j++)
            e->mix_send[i][j] = dsp_clamp(e->mix_send[i][j], 0.0, 100.0);
    }
    for (i = 0; i < MX_FX; i++) {
        e->mix_ret[i] = dsp_clamp(e->mix_ret[i], MX_OFF_DB, MX_MAX_DB);
        e->mix_rmute[i] = !!e->mix_rmute[i];
        for (j = 0; j < MX_FX; j++)                  /* jamais vers lui-même ni en arrière : pas de boucle possible */
            e->mix_feed[i][j] = j > i && e->mix_feed[i][j];
    }
}

/* Tous les traitements hors service (zone sans traitement : ZONEz_EQ=0) ; en jouant, ils sortent en fondu. Le limiteur
 * de la zone est réglé ensuite par le moteur (ZONEz_LIM), à part. */
static inline void eq_all_off(eq_t *e)
{
    e->eq_on = e->geq_on = e->flt_on = e->fx_on = e->sir_on = e->dly_on = e->lim_on = e->mix_on = 0;
}

static const char *const MX_CN[MX_CH] = { "A", "B", "C", "SIR" }, *const MX_FN[MX_FX] = { "FLT", "DLY", "ECHO", "REV" };

/* Clé du mixage, sans « MIX_ » : <voie>_LEVEL, _MUTE, _PRE et _<effet> (départ) ; <effet>_RET, _MUTE et _<effet> (l'un
 * dans l'autre) ; ON, BYPASS, FLT_POS, ZONE. 1 si elle est connue. */
static inline int mx_key(eq_t *e, const char *k, double x)
{
    const char *p = strchr(k, '_');
    int i, j;
    if (!strcmp(k, "ON")) { e->mix_on = x != 0.0; return 1; }
    if (!strcmp(k, "BYPASS")) { e->mix_bypass = x != 0.0; return 1; }
    if (!strcmp(k, "FLT_POS")) { e->mix_flt = (int)lrint(dsp_clamp(x, -1.0, 9.0)); return 1; }
    if (!strcmp(k, "ZONE")) { e->mix_zone = (int)lrint(dsp_clamp(x, 0.0, DSP_MAX_ZONES)); return 1; }
    if (!p)
        return 0;
    for (i = 0; i < MX_CH; i++) {
        if (strlen(MX_CN[i]) != (size_t)(p - k) || strncmp(k, MX_CN[i], (size_t)(p - k)))
            continue;
        if (!strcmp(p, "_LEVEL")) { e->mix_level[i] = x; return 1; }
        if (!strcmp(p, "_MUTE")) { e->mix_mute[i] = x != 0.0; return 1; }
        if (!strcmp(p, "_PRE")) { e->mix_pre[i] = x != 0.0; return 1; }
        for (j = 0; j < MX_FX; j++)
            if (!strcmp(p + 1, MX_FN[j])) { e->mix_send[i][j] = x; return 1; }
        return 0;
    }
    for (i = 0; i < MX_FX; i++) {
        if (strlen(MX_FN[i]) != (size_t)(p - k) || strncmp(k, MX_FN[i], (size_t)(p - k)))
            continue;
        if (!strcmp(p, "_RET")) { e->mix_ret[i] = x; return 1; }
        if (!strcmp(p, "_MUTE")) { e->mix_rmute[i] = x != 0.0; return 1; }
        for (j = 0; j < MX_FX; j++)
            if (!strcmp(p + 1, MX_FN[j])) { e->mix_feed[i][j] = x != 0.0; return 1; }
        return 0;
    }
    return 0;
}

/* Une ligne KEY=VALUE du fichier de réglage ; 1 si la clé est connue. */
static inline int eq_parse_kv(eq_t *e, const char *k, const char *v)
{
    double x = atof(v);
    int n;
    if (!strcmp(k, "EQ_ON")) e->eq_on = (int)x;
    else if (!strcmp(k, "EQ_BYPASS")) e->bypass = (int)x;
    else if (!strcmp(k, "EQ_GAIN")) e->gain = x;
    else if (!strcmp(k, "GEQ_ON")) e->geq_on = (int)x;
    else if (!strcmp(k, "GEQ_BYPASS")) e->geq_bypass = (int)x;
    else if (!strcmp(k, "FLT_ON")) e->flt_on = (int)x;
    else if (!strcmp(k, "FLT_BYPASS")) e->flt_bypass = (int)x;
    else if (!strcmp(k, "FLT_TYPE")) e->flt_type = (int)lrint(x);
    else if (!strcmp(k, "FLT_SLOPE")) e->flt_slope = (int)x;
    else if (!strcmp(k, "FLT_FREQ")) e->flt_freq = x;
    else if (!strcmp(k, "FLT_RES")) e->flt_res = x;
    else if (!strcmp(k, "FLT_GAIN")) e->flt_gain = x;
    else if (!strcmp(k, "FX_ON")) e->fx_on = (int)x;
    else if (!strcmp(k, "FX_BYPASS")) e->fx_bypass = (int)x;
    else if (!strcmp(k, "ECHO_LEVEL")) e->echo_level = x;
    else if (!strcmp(k, "ECHO_TIME")) e->echo_time = x;
    else if (!strcmp(k, "ECHO_FB")) e->echo_fb = x;
    else if (!strcmp(k, "ECHO_TONE")) e->echo_tone = x;
    else if (!strcmp(k, "ECHO_PING")) e->echo_ping = (int)x;
    else if (!strcmp(k, "REV_LEVEL")) e->rev_level = x;
    else if (!strcmp(k, "REV_SIZE")) e->rev_size = x;
    else if (!strcmp(k, "REV_TIME")) e->rev_time = x;
    else if (!strcmp(k, "REV_DAMP")) e->rev_damp = x;
    else if (!strcmp(k, "REV_PRE")) e->rev_pre = x;
    else if (!strcmp(k, "FLT_KILL")) e->flt_kill = (int)x;
    else if (!strcmp(k, "FLT2_BYPASS")) e->flt2_bypass = (int)x;
    else if (!strcmp(k, "FLT2_TYPE")) e->flt2_type = (int)lrint(x);
    else if (!strcmp(k, "FLT2_SLOPE")) e->flt2_slope = (int)x;
    else if (!strcmp(k, "FLT2_FREQ")) e->flt2_freq = x;
    else if (!strcmp(k, "FLT2_RES")) e->flt2_res = x;
    else if (!strcmp(k, "FLT2_GAIN")) e->flt2_gain = x;
    else if (!strcmp(k, "FLT2_KILL")) e->flt2_kill = (int)x;
    else if (!strcmp(k, "SIR_ON")) e->sir_on = (int)x;
    else if (!strcmp(k, "SIR_WAVE")) e->sir_wave = (int)lrint(x);
    else if (!strcmp(k, "SIR_PITCH")) e->sir_pitch = x;
    else if (!strcmp(k, "SIR_LFO")) e->sir_lfo = (int)lrint(x);
    else if (!strcmp(k, "SIR_RATE")) e->sir_rate = x;
    else if (!strcmp(k, "SIR_DEPTH")) e->sir_depth = x;
    else if (!strcmp(k, "SIR_SWEEP")) e->sir_sweep = x;
    else if (!strcmp(k, "SIR_ATTACK")) e->sir_attack = x;
    else if (!strcmp(k, "SIR_RELEASE")) e->sir_release = x;
    else if (!strcmp(k, "SIR_TONE")) e->sir_tone = x;
    else if (!strcmp(k, "SIR_LEVEL")) e->sir_level = x;
    else if (!strcmp(k, "CHP_WAVE")) e->chp_wave = (int)lrint(x);
    else if (!strcmp(k, "CHP_PITCH")) e->chp_pitch = x;
    else if (!strcmp(k, "CHP_SLIDE")) e->chp_slide = x;
    else if (!strcmp(k, "CHP_SEQ")) e->chp_seq = (int)lrint(x);
    else if (!strcmp(k, "CHP_RATE")) e->chp_rate = x;
    else if (!strcmp(k, "CHP_LEN")) e->chp_len = x;
    else if (!strcmp(k, "CHP_HOLD")) e->chp_hold = x;
    else if (!strcmp(k, "CHP_LEVEL")) e->chp_level = x;
    else if (!strcmp(k, "CHP_SEL")) e->chp_sel = (int)lrint(x);
    else if (!strcmp(k, "DLY_ON")) e->dly_on = (int)x;
    else if (!strcmp(k, "DLY_BYPASS")) e->dly_bypass = (int)x;
    else if (!strcmp(k, "DLY_MODE")) e->dly_mode = (int)lrint(x);
    else if (!strcmp(k, "DLY_TIME")) e->dly_time = x;
    else if (!strcmp(k, "DLY_FB")) e->dly_fb = x;
    else if (!strcmp(k, "DLY_MIX")) e->dly_mix = x;
    else if (!strcmp(k, "DLY_TONE")) e->dly_tone = x;
    else if (!strcmp(k, "DLY_LOW")) e->dly_low = x;
    else if (!strcmp(k, "DLY_DRIVE")) e->dly_drive = x;
    else if (!strcmp(k, "DLY_MOD")) e->dly_mod = x;
    else if (!strcmp(k, "LIM_ON")) e->lim_on = (int)x;
    else if (!strncmp(k, "MIX_", 4)) return mx_key(e, k + 4, x);
    else if (sscanf(k, "GEQ_%d", &n) == 1 && n >= 1 && n <= EQ_NG) e->geq[n - 1] = x;
    else if (sscanf(k, "EQ_B%d_", &n) == 1 && n >= 1 && n <= EQ_NB) {
        eq_band_t *b = &e->b[n - 1];
        const char *f = k + 6;
        if (!strcmp(f, "SHELF")) b->shelf = (int)x;
        else if (!strcmp(f, "GAIN")) b->gain = x;
        else if (!strcmp(f, "FREQ")) b->freq = x;
        else if (!strcmp(f, "Q")) b->q = x;
        else if (!strcmp(f, "KILL")) b->kill = (int)x;
        else if (!strcmp(f, "BYPASS")) b->byp = (int)x;
        else return 0;
    } else
        return 0;
    return 1;
}

typedef struct {
    double     fs;
    eq_t       tgt;                       /* réglage demandé */
    double     gain[EQ_NB], freq[EQ_NB], q[EQ_NB], geq[EQ_NG];   /* valeurs en cours (glissement) */
    int        shelf[EQ_NB];              /* forme en cours : elle change quand la bande est à 0 dB */
    dsp_coef_t c[EQ_NB], gc[EQ_NG];
    dsp_bq_t   st[2][EQ_NB], gst[2][EQ_NG];
    double     mix, gmix;                 /* 0 : hors service ou bypass ; 1 : en service */
    double     out_db, out_lin;
    long       warm, gwarm;               /* trames calculées à blanc par des filtres froids, avant le fondu */
    fltu_t     fu[2];                     /* filtres résonants 1 et 2 */
    sir_t      sir;                       /* sirène dub et sons 8 bits (sir.gate : posé par le moteur à chaque période) */
    dly_t      dly;                       /* délai analogique */
    fx_t       fx;                        /* écho et réverbération */
    mixer_t    mx;                        /* mixage : départs et retours d'effets */
    lim_t      lim;                       /* limiteur */
    int        prot;                      /* un traitement modifie le son : limiteur en service, bouton éteint ou non */
    double     lim_gr;                    /* plus forte réduction du limiteur (0 à 1) depuis le dernier relevé */
    unsigned long sat[2];                 /* échantillons saturés, limiteur pas encore en place (G, D) */
    unsigned long blown;                  /* remises à zéro après une valeur non finie */
} eqp_t;

static inline double eq_band_target(const eq_band_t *b) { return b->byp ? 0.0 : b->kill ? EQ_KILL_DB : b->gain; }

static inline void eq_redesign(eqp_t *p, int i)
{
    p->c[i] = eq_design_m(!p->shelf[i] ? EQ_PEAK : i == 0 ? EQ_LOWSHELF : EQ_HIGHSHELF, p->fs, p->freq[i], p->gain[i], p->q[i]);
    dsp_adapt(&p->c[i], &p->st[0][i]);
    dsp_adapt(&p->c[i], &p->st[1][i]);
}

static inline void eq_gdesign(eqp_t *p, int i)
{
    p->gc[i] = eq_design_m(EQ_PEAK, p->fs, fmin(EQ_GEQ_F[i], p->fs * 0.45), p->geq[i], EQ_GEQ_Q);
    dsp_adapt(&p->gc[i], &p->gst[0][i]);
    dsp_adapt(&p->gc[i], &p->gst[1][i]);
}

/* Réglages demandés pris tels quels, tous les états à zéro, effets éteints (démarrage, ou calcul devenu instable). */
static inline void eq_reset(eqp_t *p)
{
    int i;
    for (i = 0; i < EQ_NB; i++) {
        p->shelf[i] = p->tgt.b[i].shelf;
        p->gain[i] = eq_band_target(&p->tgt.b[i]);
        p->freq[i] = p->tgt.b[i].freq;
        p->q[i] = p->tgt.b[i].q;
        eq_redesign(p, i);
    }
    for (i = 0; i < EQ_NG; i++) {
        p->geq[i] = p->tgt.geq[i];
        eq_gdesign(p, i);
    }
    memset(p->st, 0, sizeof p->st);
    memset(p->gst, 0, sizeof p->gst);
    p->mix = p->tgt.eq_on && !p->tgt.bypass;
    p->gmix = p->tgt.geq_on && !p->tgt.geq_bypass;
    p->out_db = p->tgt.gain;
    p->out_lin = pow(10.0, p->out_db / 20.0);
    for (i = 0; i < 2; i++) {                        /* filtres : réglages pris au premier fondu d'entrée */
        const fset_t t = fset(&p->tgt, i);
        fltu_rest(&p->fu[i], &t);
    }
    i = p->sir.gate;
    memset(&p->sir, 0, sizeof p->sir);
    p->sir.gate = i;
    p->dly.act = p->fx.eact = p->fx.ract = 0;
    p->prot = 0;
    mx_init(&p->mx, &p->tgt);
    lim_init(&p->lim, p->fs, p->tgt.lim_on);
}

/* Réserve aussi les lignes du délai, de l'écho et de la réverbération (eq_free les rend). */
static inline void eq_init(eqp_t *p, double fs, const eq_t *e0)
{
    memset(p, 0, sizeof *p);
    p->fs = fs;
    p->tgt = *e0;
    p->mx.pad = 1.0;
    eq_sanitize(&p->tgt, fs);
    fx_alloc(&p->fx, fs);
    dly_alloc(&p->dly, fs);
    eq_reset(p);
}

static inline void eq_free(eqp_t *p)
{
    fx_free(&p->fx);
    dly_free(&p->dly);
}

static inline void eq_set(eqp_t *p, const eq_t *e)
{
    p->tgt = *e;
    eq_sanitize(&p->tgt, p->fs);
    p->mx.dirty = 1;
    p->mx.rest = 0;
}

/* Rapproche v de t : en dB, pas de 0,25 dB ; en fréquence ou en Q, 5 % (logarithmique). 1 si v a bougé. */
static inline int eq_glide_lin(double *v, double t, double step)
{
    if (*v == t) return 0;
    *v = fabs(t - *v) <= step ? t : *v + (t > *v ? step : -step);
    return 1;
}

static inline int eq_glide_log(double *v, double t)
{
    double r;
    if (*v == t) return 0;
    r = t / *v;
    *v = (r > 0.95 && r < 1.0526) ? t : *v * (r > 1.0 ? 1.05 : 1 / 1.05);
    return 1;
}

static inline int eq_active(const eqp_t *p)
{
    const eq_t *t = &p->tgt;
    return p->mix > 0.0 || p->gmix > 0.0 || p->fu[0].mix > 0.0 || p->fu[1].mix > 0.0 || (t->eq_on && !t->bypass) ||
           (t->geq_on && !t->geq_bypass) || (t->flt_on && (!t->flt_bypass || !t->flt2_bypass)) || sir_want(&p->sir, t) ||
           dly_active(&p->dly, t) || fx_active(&p->fx, t) || lim_active(&p->lim, t->lim_on) || mx_active(&p->mx, t) ||
           p->mx.pad != 1.0;
}

/* Un traitement (limiteur et sirène à part) est en service ; mixage : un effet n'agit que si une source y part. */
static inline int eq_wanted(const eq_t *t)
{
    if (mx_want(t))
        return (t->eq_on && !t->bypass) || (t->geq_on && !t->geq_bypass) || (dly_want(t) && mx_sent(t, MX_DLY)) ||
               (t->flt_on && (!t->flt_bypass || !t->flt2_bypass) && (t->mix_flt == MXF_ZONE || mx_sent(t, MX_FLT))) ||
               (t->fx_on && !t->fx_bypass && (mx_sent(t, MX_ECHO) || mx_sent(t, MX_REV)));
    return (t->eq_on && !t->bypass) || (t->geq_on && !t->geq_bypass) || (t->flt_on && (!t->flt_bypass || !t->flt2_bypass)) ||
           dly_want(t) || fx_send(t, t->echo_level) > 0.0 || fx_send(t, t->rev_level) > 0.0;
}

/* Biquad sur une tranche des deux voies, en place, états dans les registres. Les deux voies sont calculées ensemble :
 * le processeur (Cortex-A53 du Pi 3, A7 du Pi 2, sans exécution dans le désordre) n'attend plus chaque résultat avant
 * le suivant. */
static inline void eq_bq_run2(const dsp_coef_t *c, dsp_bq_t *sl, dsp_bq_t *sr, double *xl, double *xr, int n)
{
    const double b0 = c->b0, b1 = c->b1, b2 = c->b2, a1 = c->a1, a2 = c->a2;
    double l1 = sl->z1, l2 = sl->z2, r1 = sr->z1, r2 = sr->z2;
    int i;
    dsp_seen(&sl->x1, &sl->x2, xl, n);
    dsp_seen(&sr->x1, &sr->x2, xr, n);
    for (i = 0; i < n; i++) {
        const double u = xl[i], v = xr[i], yl = b0 * u + l1, yr = b0 * v + r1;
        l1 = b1 * u - a1 * yl + l2;
        r1 = b1 * v - a1 * yr + r2;
        l2 = b2 * u - a2 * yl;
        r2 = b2 * v - a2 * yr;
        xl[i] = yl;
        xr[i] = yr;
    }
    sl->z1 = l1; sl->z2 = l2;
    sr->z1 = r1; sr->z2 = r2;
    dsp_seen(&sl->y1, &sl->y2, xl, n);
    dsp_seen(&sr->y1, &sr->y2, xr, n);
}

/* Bande neutre (0 dB, visée 0 dB) dont l'état s'est éteint : elle n'est plus calculée (un filtre à 0 dB laisse le
 * son tel quel). Un reste d'état sous 1e-12 (-240 dB) est effacé. */
static inline int eq_flat(dsp_bq_t *l, dsp_bq_t *r, double gain, double tgt)
{
    if (gain != 0.0 || tgt != 0.0)
        return 0;
    if (fabs(l->z1) + fabs(l->z2) + fabs(r->z1) + fabs(r->z2) > 1e-12)
        return 0;
    l->z1 = l->z2 = r->z1 = r->z2 = 0.0;
    return 1;
}

#define EQ_WARM 0.1                     /* s : filtres froids calculés à blanc avant le fondu d'entrée (graves établis) */

/* Un égaliseur (nb bandes c, dont na à calculer, act ; état st, fondu *mix vers mt, warm : trames déjà calculées à blanc) sur une tranche de y ; 1
 * s'il a modifié le son. */
static inline int eq_stage(double y[2][EQ_BLK], int s0, int len, const dsp_coef_t *c, dsp_bq_t *stl, dsp_bq_t *str,
                           int nb, const int *act, int na, double out_lin, double *mix, double mt, double mstep, long *warm, long wmax)
{
    double w[2][EQ_SUB], mv[EQ_SUB];
    int i, k, ch;
    if (*mix == 0.0 && mt > 0.0 && *warm < wmax) {
        *warm = na ? *warm + len : wmax;             /* à plat : rien à réchauffer */
        mt = 0.0;
    } else if (*mix == 0.0 && mt == 0.0)
        *warm = 0;
    for (i = 0; i < len; i++) {
        eq_glide_lin(mix, mt, mstep);
        mv[i] = *mix;
    }
    if (!na && out_lin == 1.0) {
        for (k = 0; k < nb; k++) {
            dsp_through(&stl[k], y[0] + s0, len);
            dsp_through(&str[k], y[1] + s0, len);
        }
        return 0;
    }
    memcpy(w[0], y[0] + s0, (size_t)len * sizeof(double));
    memcpy(w[1], y[1] + s0, (size_t)len * sizeof(double));
    for (i = k = 0; k < nb; k++)
        if (i < na && act[i] == k) {
            eq_bq_run2(&c[k], &stl[k], &str[k], w[0], w[1], len);
            i++;
        } else {
            dsp_through(&stl[k], w[0], len);
            dsp_through(&str[k], w[1], len);
        }
    if (mv[0] == 0.0 && mv[len - 1] == 0.0)          /* à blanc : le son passe tel quel */
        return 0;
    for (ch = 0; ch < 2; ch++) {
        double *v = y[ch] + s0;
        if (mv[0] == 1.0 && mv[len - 1] == 1.0)
            for (i = 0; i < len; i++)
                v[i] = w[ch][i] * out_lin;
        else
            for (i = 0; i < len; i++)
                v[i] += (w[ch][i] * out_lin - v[i]) * mv[i];
    }
    return 1;
}

/* États de tous les filtres sous 1e-15 (-300 dB) : mis à zéro, 1. */
static inline int eq_states_quiet(eqp_t *p)
{
    const double *v[6] = { &p->st[0][0].z1, &p->gst[0][0].z1, &p->fu[0].st[0][0].s1, &p->fu[0].kst[0][0].s1,
                           &p->fu[1].st[0][0].s1, &p->fu[1].kst[0][0].s1 };
    const int nf = (int)(sizeof p->fu[0].st / sizeof(double));
    const int nv[6] = { (int)(sizeof p->st / sizeof(double)), (int)(sizeof p->gst / sizeof(double)), nf, nf, nf, nf };
    int k, i;
    for (k = 0; k < 6; k++)
        for (i = 0; i < nv[k]; i++)
            if (fabs(v[k][i]) > 1e-15)
                return 0;
    memset(p->st, 0, sizeof p->st);
    memset(p->gst, 0, sizeof p->gst);
    for (k = 0; k < 2; k++) {
        memset(p->fu[k].st, 0, sizeof p->fu[k].st);
        memset(p->fu[k].kst, 0, sizeof p->fu[k].kst);
    }
    return 1;
}

/* Échantillon traité -> int32 : m, part du limiteur (1 : crêtes déjà tenues ; 0 : saturation douce). */
static inline int32_t eq_out(double v, double m)
{
    double s;
    if (fabs(v) <= MIX_KNEE)
        return (int32_t)lrint(v);
    s = mix_sat(v);
    s += (dsp_clamp(v, -2147483647.0, 2147483647.0) - s) * m;
    return (int32_t)lrint(s);
}

/* Au plus EQ_BLK trames : égaliseurs par tranches de EQ_SUB trames, filtres, sirène, délai, écho, réverbération (ou, à
 * leur place, le mixage), limiteur. off : place du bloc dans la période. Silence qui arrive (trames nulles), filtres éteints, sirène muette et effets sans traîne : rien n'est
 * calculé, le silence reste exact. */
static inline int eq_block(eqp_t *p, int32_t *buf, int n, long off)
{
    const double s = p->mx.pad / 2147483648.0, mstep = 1.0 / (0.02 * p->fs);
    const double mt = p->tgt.eq_on && !p->tgt.bypass, gmt = p->tgt.geq_on && !p->tgt.geq_bypass;
    const long wmax = (long)(EQ_WARM * p->fs);
    const eq_t *t = &p->tgt;
    double y[2][EQ_BLK], *yp[2] = { y[0], y[1] };
    int i, j, s0, mod = p->mx.pad != 1.0, silent = 1, bad = 0, lim;
    double m0, m1;

    for (i = 0; i < 2 * n; i++)
        if (buf[i]) {
            silent = 0;
            break;
        }
    if (silent && !mx_live(&p->mx) && !sir_want(&p->sir, t) && !p->dly.act && !fx_running(&p->fx) &&
        (!lim_active(&p->lim, t->lim_on) || lim_quiet(&p->lim)) && eq_states_quiet(p)) {
        const int mx = mx_want(t);                   /* mixage : envois ouverts en grand, les départs les règlent */
        mx_rest(&p->mx, t, p->fu);
        p->fx.esil = fx_send(t, mx ? 100.0 : t->echo_level) > 0.0;   /* au premier son : envois en place, limiteur déjà en service */
        p->fx.rsil = fx_send(t, mx ? 100.0 : t->rev_level) > 0.0;
        p->dly.dsil = dly_want(t);
        p->prot = (p->prot || p->fx.esil || p->fx.rsil || p->dly.dsil) && eq_wanted(t);
        lim = t->lim_on || p->prot;
        if (p->lim.mix != lim)
            lim_init(&p->lim, p->fs, lim);
        return 0;
    }
    for (i = 0; i < n; i++) {
        y[0][i] = buf[2 * i] * s;
        y[1][i] = buf[2 * i + 1] * s;
    }
    for (s0 = 0; s0 < n; s0 += EQ_SUB) {
        const int len = n - s0 < EQ_SUB ? n - s0 : EQ_SUB;
        int act[EQ_NG], na = 0;
        if (p->mix > 0.0 || mt > 0.0) {              /* paramétrique : réglages qui glissent, bandes calculées */
            for (j = 0; j < EQ_NB; j++) {
                /* plateau <-> cloche : la bande repasse par 0 dB (filtre neutre) avant de changer de forme */
                const int retype = p->shelf[j] != t->b[j].shelf;
                const double bt = retype ? 0.0 : eq_band_target(&t->b[j]);
                int mv = eq_glide_lin(&p->gain[j], bt, 0.25);
                if (retype && p->gain[j] == 0.0) {
                    p->shelf[j] = t->b[j].shelf;
                    mv = 1;
                }
                mv |= eq_glide_log(&p->freq[j], p->tgt.b[j].freq);
                mv |= eq_glide_log(&p->q[j], p->tgt.b[j].q);
                if (mv)
                    eq_redesign(p, j);
                if (!eq_flat(&p->st[0][j], &p->st[1][j], p->gain[j], bt))
                    act[na++] = j;
            }
            if (eq_glide_lin(&p->out_db, p->tgt.gain, 0.25))
                p->out_lin = pow(10.0, p->out_db / 20.0);
            mod |= eq_stage(y, s0, len, p->c, p->st[0], p->st[1], EQ_NB, act, na, p->out_lin, &p->mix, mt, mstep,
                            &p->warm, wmax);
            if (p->mix == 0.0 && mt == 0.0)
                memset(p->st, 0, sizeof p->st);
        }
        if (p->gmix > 0.0 || gmt > 0.0) {            /* 10 bandes */
            na = 0;
            for (j = 0; j < EQ_NG; j++) {
                if (eq_glide_lin(&p->geq[j], p->tgt.geq[j], 0.25))
                    eq_gdesign(p, j);
                if (!eq_flat(&p->gst[0][j], &p->gst[1][j], p->geq[j], p->tgt.geq[j]))
                    act[na++] = j;
            }
            mod |= eq_stage(y, s0, len, p->gc, p->gst[0], p->gst[1], EQ_NG, act, na, 1.0, &p->gmix, gmt, mstep,
                            &p->gwarm, wmax);
            if (p->gmix == 0.0 && gmt == 0.0)
                memset(p->gst, 0, sizeof p->gst);
        }
    }
    if (mx_active(&p->mx, t))                        /* mixage : départs et retours, à la place des effets en série */
        mod |= mx_block(&p->mx, t, p->fs, p->fu, &p->sir, &p->dly, &p->fx, y, n, off);
    else {
        for (j = 0; j < 2; j++) {
            const fset_t f = fset(t, j);
            mod |= flt_unit(&p->fu[j], &f, t->flt_on, p->fs, y[0], y[1], n);
        }
        if (sir_block(&p->sir, t, p->fs, y[0], y[1], n)) {
            mod = 1;
            silent = 0;                              /* ce qui suit reçoit du son, même si aucune source ne joue */
        }
        if (dly_active(&p->dly, t))
            mod |= dly_block(&p->dly, t, p->fs, yp, yp, n, silent, NULL, 0);
        if (fx_active(&p->fx, t)) {                  /* répétitions en cours : l'effet qui suit n'est pas au repos */
            mod |= echo_block(&p->fx, t, p->fs, yp, yp, n, fx_send(t, t->echo_level), silent && !p->dly.act);
            mod |= rev_block(&p->fx, t, p->fs, yp, yp, n, fx_send(t, t->rev_level), silent && !p->dly.act && !p->fx.eact);
        }
    }
    p->prot = mod;
    lim = t->lim_on || mod;
    m0 = p->lim.mix;
    if (lim_active(&p->lim, lim)) {
        p->lim_gr = fmax(p->lim_gr, lim_block(&p->lim, lim, t->lim_on ? LIM_CEIL : LIM_SAFE, p->fs, y[0], y[1], n));
        mod = 1;
    } else
        p->lim.warm = 0;
    if (!mod)
        return 0;
    for (i = 0; i < n; i++)                          /* filet : jamais de valeur non finie vers le DAC */
        bad |= !(fabs(y[0][i]) < 1e9) || !(fabs(y[1][i]) < 1e9);
    if (bad) {
        memset(buf, 0, (size_t)n * 2 * sizeof *buf);
        eq_reset(p);
        p->blown++;
        return 1;
    }
    /* limiteur en place : ses crêtes sont déjà tenues, le son sort tel quel ; pendant son entrée ou sa sortie en fondu,
     * la saturation douce au-dessus de -1 dBFS (mix.h) prend le relais, dosée de même */
    m1 = p->lim.mix;
    for (i = 0; i < n; i++) {
        const double m = m0 == m1 ? m1 : m0 + (m1 - m0) * ((i + 1.0) / n);
        p->sat[0] += fabs(y[0][i]) > 1.0;
        p->sat[1] += fabs(y[1][i]) > 1.0;
        buf[2 * i] = eq_out(y[0][i] * 2147483648.0, m);
        buf[2 * i + 1] = eq_out(y[1][i] * 2147483648.0, m);
    }
    return 1;
}

/* Limiteurs des nz zones, avant chaque période : la recherche des crêtes entre les échantillons est trop lourde pour un Pi 3
 * quand plusieurs zones ont du son à limiter ou à protéger à 88,2 kHz ou plus ; échantillons seuls alors (limiter.h). */
static inline void eq_lim_share(eqp_t *p, int nz)
{
    int z, run = 0;
    for (z = 0; z < nz; z++)
        run += p[z].lim.mix != 0.0 && !lim_quiet(&p[z].lim);
    for (z = 0; z < nz; z++)
        p[z].lim.light = run > 1 && p[z].fs > 80000;
}

/* n trames stéréo en place. Renvoie 1 si le son a été modifié (pour le voyant BitPerfect). */
static inline int eq_process(eqp_t *p, int32_t *buf, int n)
{
    int done, mod = 0;
    if (!eq_active(p))
        return 0;
    for (done = 0; done < n; done += EQ_BLK)
        mod |= eq_block(p, buf + 2 * done, n - done < EQ_BLK ? n - done : EQ_BLK, done);
    return mod;
}

/* Réglages en JSON pour le relevé des niveaux (champ « eq », lu par les plugins : ap.eq()). gate, act : sirène
 * déclenchée, sirène ou son 8 bits qui sonne (relâchement compris) dans une zone au moins ; held : son 8 bits maintenu. */
static inline int eq_json(const eq_t *e, int gate, int act, int held, char *out, size_t len)
{
    static const char *const cn[MX_CH] = { "a", "b", "c", "sir" }, *const fn[MX_FX] = { "flt", "dly", "echo", "rev" };
    size_t el;
    int i, j, r;
    r = snprintf(out, len, "{\"eq_on\":%d,\"bypass\":%d,\"gain\":%.2f", e->eq_on, e->bypass, e->gain);
    if (r < 0 || (size_t)r >= len) return -1;
    el = (size_t)r;
    for (i = 0; i < EQ_NB; i++) {
        const eq_band_t *b = &e->b[i];
        r = snprintf(out + el, len - el, ",\"b%d_gain\":%.2f,\"b%d_freq\":%.1f,\"b%d_q\":%.3f,\"b%d_kill\":%d,\"b%d_byp\":%d",
                     i + 1, b->gain, i + 1, b->freq, i + 1, b->q, i + 1, b->kill, i + 1, b->byp);
        if (r < 0 || (el += (size_t)r) >= len) return -1;
        if (EQ_LIM[i].can_shelf) {
            r = snprintf(out + el, len - el, ",\"b%d_shelf\":%d", i + 1, b->shelf);
            if (r < 0 || (el += (size_t)r) >= len) return -1;
        }
    }
    r = snprintf(out + el, len - el, ",\"geq_on\":%d,\"geq_bypass\":%d", e->geq_on, e->geq_bypass);
    if (r < 0 || (el += (size_t)r) >= len) return -1;
    for (i = 0; i < EQ_NG; i++) {
        r = snprintf(out + el, len - el, ",\"geq_%d\":%.2f", i + 1, e->geq[i]);
        if (r < 0 || (el += (size_t)r) >= len) return -1;
    }
    r = snprintf(out + el, len - el, ",\"flt_on\":%d,\"flt_bypass\":%d,\"flt_type\":%d,\"flt_slope\":%d,\"flt_freq\":%.1f,"
                 "\"flt_res\":%.1f,\"flt_gain\":%.2f,\"fx_on\":%d,\"fx_bypass\":%d,\"echo_level\":%.1f,\"echo_time\":%.1f,"
                 "\"echo_fb\":%.1f,\"echo_tone\":%.0f,\"echo_ping\":%d,\"rev_level\":%.1f,\"rev_size\":%.1f,"
                 "\"rev_time\":%.2f,\"rev_damp\":%.1f,\"rev_pre\":%.1f",
                 e->flt_on, e->flt_bypass, e->flt_type, e->flt_slope, e->flt_freq, e->flt_res, e->flt_gain, e->fx_on,
                 e->fx_bypass, e->echo_level, e->echo_time, e->echo_fb, e->echo_tone, e->echo_ping, e->rev_level,
                 e->rev_size, e->rev_time, e->rev_damp, e->rev_pre);
    if (r < 0 || (el += (size_t)r) >= len) return -1;
    r = snprintf(out + el, len - el, ",\"flt_kill\":%d,\"flt2_bypass\":%d,\"flt2_type\":%d,\"flt2_slope\":%d,"
                 "\"flt2_freq\":%.1f,\"flt2_res\":%.1f,\"flt2_gain\":%.2f,\"flt2_kill\":%d,\"dly_on\":%d,\"dly_bypass\":%d,"
                 "\"dly_mode\":%d,\"dly_time\":%.1f,\"dly_fb\":%.1f,\"dly_mix\":%.1f,\"dly_tone\":%.0f,\"dly_low\":%.1f,"
                 "\"dly_drive\":%.1f,\"dly_mod\":%.1f,\"lim_on\":%d",
                 e->flt_kill, e->flt2_bypass, e->flt2_type, e->flt2_slope, e->flt2_freq, e->flt2_res, e->flt2_gain,
                 e->flt2_kill, e->dly_on, e->dly_bypass, e->dly_mode, e->dly_time, e->dly_fb, e->dly_mix, e->dly_tone,
                 e->dly_low, e->dly_drive, e->dly_mod, e->lim_on);
    if (r < 0 || (el += (size_t)r) >= len) return -1;
    r = snprintf(out + el, len - el, ",\"sir_on\":%d,\"sir_wave\":%d,\"sir_pitch\":%.2f,\"sir_lfo\":%d,\"sir_rate\":%.3f,"
                 "\"sir_depth\":%.2f,\"sir_sweep\":%.2f,\"sir_attack\":%.1f,\"sir_release\":%.1f,\"sir_tone\":%.1f,"
                 "\"sir_level\":%.2f,\"sir_gate\":%d,\"sir_act\":%d", e->sir_on, e->sir_wave, e->sir_pitch, e->sir_lfo,
                 e->sir_rate, e->sir_depth, e->sir_sweep, e->sir_attack, e->sir_release, e->sir_tone, e->sir_level,
                 gate && e->sir_on, act);
    if (r < 0 || (el += (size_t)r) >= len) return -1;
    r = snprintf(out + el, len - el, ",\"chp_wave\":%d,\"chp_pitch\":%.2f,\"chp_slide\":%.2f,\"chp_seq\":%d,\"chp_rate\":%.3f,"
                 "\"chp_len\":%.1f,\"chp_hold\":%.1f,\"chp_level\":%.2f,\"chp_sel\":%d,\"chp_gate\":%d", e->chp_wave, e->chp_pitch,
                 e->chp_slide, e->chp_seq, e->chp_rate, e->chp_len, e->chp_hold, e->chp_level, e->chp_sel, held && e->sir_on);
    if (r < 0 || (el += (size_t)r) >= len) return -1;
    r = snprintf(out + el, len - el, ",\"mix_on\":%d,\"mix_bypass\":%d,\"mix_flt_pos\":%d,\"mix_zone\":%d",
                 e->mix_on, e->mix_bypass, e->mix_flt, e->mix_zone);
    if (r < 0 || (el += (size_t)r) >= len) return -1;
    for (i = 0; i < MX_CH; i++) {
        const double *q = e->mix_send[i];
        r = snprintf(out + el, len - el, ",\"mix_%s_level\":%.2f,\"mix_%s_mute\":%d,\"mix_%s_pre\":%d,\"mix_%s_flt\":%.2f,"
                     "\"mix_%s_dly\":%.2f,\"mix_%s_echo\":%.2f,\"mix_%s_rev\":%.2f", cn[i], e->mix_level[i], cn[i], e->mix_mute[i],
                     cn[i], e->mix_pre[i], cn[i], q[MX_FLT], cn[i], q[MX_DLY], cn[i], q[MX_ECHO], cn[i], q[MX_REV]);
        if (r < 0 || (el += (size_t)r) >= len) return -1;
    }
    for (i = 0; i < MX_FX; i++) {
        r = snprintf(out + el, len - el, ",\"mix_%s_ret\":%.2f,\"mix_%s_mute\":%d", fn[i], e->mix_ret[i], fn[i], e->mix_rmute[i]);
        if (r < 0 || (el += (size_t)r) >= len) return -1;
        for (j = i + 1; j < MX_FX; j++) {
            r = snprintf(out + el, len - el, ",\"mix_%s_%s\":%d", fn[i], fn[j], e->mix_feed[i][j]);
            if (r < 0 || (el += (size_t)r) >= len) return -1;
        }
    }
    if (el + 2 > len) return -1;
    out[el++] = '}';
    out[el] = 0;
    return (int)el;
}

#endif
