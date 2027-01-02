/*
 * audiopirx-engine : moteur audio d'AudioPiRx.
 *
 *   sources (VBAN, Snapcast, AirPlay, DLNA, Bluetooth…) -> anneaux directs ou ALSA Loopback
 *     -> 1 à 4 zones, chacune sa source (auto ou imposée) -> égaliseurs (plugins) -> flux audio commun (zone 1)
 *     -> matrice de sortie : 2 à 8 voies (stéréo, mono, 2.1, 2 × 4 voies, 4 zones stéréo… ; Linkwitz-Riley)
 *     -> DAC (I2S, USB, ou S/PDIF optique : PCM stéréo, ou AC-3 5.1 par le plugin ALSA a52)
 *
 * - Les sources ALSA jouent dans leur sous-voie snd-aloop, via « audiopirx_<source> » défini dans
 *   /etc/alsa/conf.d/60-audiopirx.conf. VBAN 2/3 gardent leur anneau direct à RX_RATE ; sinon, leurs PCM dédiés
 *   convertissent dans le sens inverse du Loopback. Le moteur lit la capture associée et détecte les lecteurs actifs
 *   via /proc/asound/Loopback/pcm0p (sources usuelles) ou pcm1p (VBAN 2/3).
 * - Zones : plusieurs sources jouent en même temps, chacune sur ses voies (par exemple Music Assistant par Snapcast
 *   sur les voies 1-2 du DAC, le téléphone en Bluetooth sur les voies 3-4). Une source imposée peut être partagée
 *   entre plusieurs zones ; en auto, une source déjà écoutée ou imposée reste réservée aux zones explicites.
 *   L'auto choisit la dernière source qui se met à jouer ; quand elle se tait plus de 5 s, une autre qui joue la remplace.
 * - Mixage : chaque zone peut mélanger à sa source A deux autres sources, B et C (ZONEz_MIX_SOURCE,
 *   ZONEz_MIX2_SOURCE, chacune mise hors service sans perdre son choix), chacune à son niveau et avec son correcteur
 *   graves / médiums / aigus (mix.h), et mettre les égaliseurs en service ou non (ZONEz_EQ). Limiteur à -1 dBFS par
 *   zone (ZONEz_LIM), que les traitements de la zone soient en service ou non.
 *   Plugin « Mixage » : départs de A, B, C et de la sirène vers les effets, et leurs retours (mixer.h), dans chaque zone
 *   traitée.
 * - Sendspin (Music Assistant) : audiopirx-sendspin dépose chaque trame dans son anneau partagé au moment voulu par
 *   le serveur (moins le retard du moteur) : lu directement, comme VBAN direct, la zone reste synchronisée. Trois
 *   lecteurs (sources sendspin, sendspin2, sendspin3 : trois lecteurs de Music Assistant, un anneau chacun) qu'une
 *   zone mélange sur ses sources A, B et C ; les deux derniers n'ont pas de sous-voie du Loopback.
 * - VBAN direct : quand le flux VBAN est déjà à la fréquence du moteur, audiopirx-vban le dépose dans un anneau en
 *   mémoire partagée (/run/audiopirx-vban/audio) que le moteur lit lui-même, sans passer par le Loopback : ni tampon
 *   ALSA du lecteur ni réserve de sous-voie, la seule réserve est celle contre la gigue du réseau (VBAN_LATENCY).
 *   L'écart d'horloge entre l'émetteur et le DAC est alors tenu en glissant de loin en loin d'une trame (glide.h).
 * - Latence minimale : le tampon du DAC est court (3 périodes de 128 trames : 8 ms à 48 kHz), et la réserve de
 *   chaque source part du minimum réglé (RX_TARGET_MS, VBAN_LATENCY) puis grandit seule à chaque manque de son et
 *   redescend sans manque (reserve.h) : elle se cale au plus juste du réseau et du lecteur. Mémoire verrouillée
 *   (pas d'attente du disque), priorité temps réel. Les filtres (IIR) n'ajoutent aucun retard.
 * - Le DAC donne le rythme : le moteur attend la place d'une période, puis lit les sources, calcule et écrit aussitôt.
 *   Le son lu passe ainsi derrière le tampon moins une période (5,3 ms), au lieu d'attendre, déjà lu, la place d'être
 *   écrit. (Sortie qui n'est pas la carte elle-même, comme l'AC-3 : écriture bloquante, puis lecture.) L'écart d'horloge
 *   entre le DAC (quartz) et le Loopback (horloge système) est rattrapé source par source en accélérant ou ralentissant
 *   très légèrement sa sous-voie (« PCM Rate Shift 100000 » de snd-aloop, ±0,2 % au plus) : sans rééchantillonnage
 *   dans le moteur, la sortie reste identique au son reçu au bit près (stéréo, une zone, 0 dB).
 * - Réglages lus en direct (toutes les 10 ms) : sortie (/run/audiopirx-web/dsp, sinon /etc/default/audiopirx-dsp) et
 *   égaliseurs (/run/audiopirx-web/eq, sinon /etc/default/audiopirx-eq), écrits par la page web. Les égaliseurs
 *   traitent toutes les zones (mêmes réglages). Déclenchement de la sirène dub (/run/audiopirx-web/siren) et de ses sons
 *   8 bits (/run/audiopirx-web/chip) : relu à chaque période.
 * - Synthé (plugin « Synthé », plugins/synth/synth.h) : note et réglages lus à chaque période dans le dossier du plugin,
 *   calculé une fois, ajouté à la voie de la sirène de chaque zone traitée. Basse acid et boîte à rythmes Beat88
 *   (plugins/bass33/bass33.h, plugins/beat88/beat88.h) : de même, avec leur séquenceur, compté en trames ; les instruments sont
 *   additionnés (ins_sum). Sampler (plugins/sampler/sampler.h) : de même ; ses sons et ses séquences, trop longs à lire dans la
 *   boucle audio, sont lus et vérifiés par un second fil, sans priorité temps réel, créé avant elle et qui dort le reste du temps.
 *   Relevé des niveaux, « proto » : version du bloc attendue de chacun (MAGIC de son .h) ; un plugin d'une autre version le dit.
 * - Niveau de chaque bande des égaliseurs (bandmeter.h), pour les bargraphes de la console : mesuré seulement tant
 *   qu'une page le demande (/run/audiopirx-web/bands, touché chaque seconde), dans une zone, sans toucher au son.
 * - Publie 20 fois par seconde les niveaux et l'état (/dev/shm/audiopirx-level), lus par la page web et les plugins,
 *   et le son de la zone 1 après les égaliseurs dans le flux audio commun (/run/audiopirx/audio).
 *
 * Compilation : gcc -O2 -Wall -o audiopirx-engine engine/audiopirx_engine.c -pthread -lasound -lm
 */
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

#include "audiobus.h"
#include "bandmeter.h"
#include "dsp.h"
#include "eq.h"
#include "mix.h"
#include "reserve.h"
#include "sampler_reader.h"
#include "sdnotify.h"
#include "../plugins/synth/synth.h"
#include "../plugins/bass33/bass33.h"
#include "../plugins/beat88/beat88.h"

#define VERSION     "0.4.4"
#define NLOOP       8             /* sous-voies du Loopback (snd-aloop : 8 au plus) : sources 0 à 7 */
#define NSRC        12            /* sources 0-7 Loopback direct, 8-9 anneaux seuls, 10-11 VBAN sur Loopback inversé */
#define NZ          DSP_MAX_ZONES
#define NMX         (MIX_NS - 1)  /* sources mélangées d'une zone : B et C */
#define CTL_DIR     "/run/audiopirx-web"              /* écrit par la page web (root) seule */
#define DSP_LIVE    CTL_DIR "/dsp"
#define DSP_SAVED   "/etc/default/audiopirx-dsp"
#define EQ_LIVE     CTL_DIR "/eq"
#define EQ_SAVED    "/etc/default/audiopirx-eq"
#define SIR_FILE    CTL_DIR "/siren"                  /* déclenchement de la sirène, jamais enregistré */
#define CHP_FILE    CTL_DIR "/chip"                   /* son 8 bits demandé, de même */
#define BANDS_FILE  CTL_DIR "/bands"                  /* touché tant qu'une page affiche les niveaux par bande */
#define BANDS_MS    200                                /* demande relue tous les... */
#define BANDS_AGE   3                                  /* s : demande plus ancienne, plus personne ne regarde */
#define LEVEL_FILE  "/dev/shm/audiopirx-level"
#define SOUND_DB    (-70.0)                            /* au-dessus : la source a du son */
#define HOLD_MS     5000                               /* silence toléré avant de lâcher une source */
#define EDGE_MS     2                                  /* son qui manque ou qui reprend : fondu de 2 ms, sans clic */
#define POLL_MS     20                                 /* état d'une source relu tous les... (départ d'un morceau) */
#define SET_MS      10                                 /* réglages relus, sources choisies */
#define XF_MAX      512                                /* trames d'un fondu de bord au plus (2 ms à 192 kHz : 384) */
#define SHIFT_MAX   200                                /* écart de vitesse max du Loopback, en 1/100000 */
#define VBAN_SRC    0
#define SENDSPIN_SRC 6                                 /* lecteur Sendspin 1 ; lecteurs 2 et 3 : sources 8 et 9 */
#define VBAN2_SRC   10
#define VBAN3_SRC   11
#define VBAN_BUS    "/run/audiopirx-vban/audio"       /* VBAN direct, écrit par audiopirx-vban */
#define VBAN2_BUS   "/run/audiopirx-vban/audio2"
#define VBAN3_BUS   "/run/audiopirx-vban/audio3"
#define SENDSPIN_BUS "/run/audiopirx-sendspin/audio"  /* Sendspin, écrit par audiopirx-sendspin */
#define SENDSPIN2_BUS "/run/audiopirx-sendspin2/audio"
#define SENDSPIN3_BUS "/run/audiopirx-sendspin3/audio"
#define SENDSPIN_MS 60.0                               /* réserve de Sendspin : fixe. Le son arrive des secondes à
                                                          l'avance et part à l'heure : elle n'ajoute aucun retard, et
                                                          absorbe les pauses du lecteur (Python) */
#define LOOP_MAX_MS 60.0                               /* plafond de la réserve adaptative : Loopback */
#define VBAN_MAX_MS 200.0                              /*   VBAN direct (Wi-Fi chargé) */

/* Sources du Loopback normal, sources directes seules, puis VBAN 2/3 sur les deux voies inverses. */
static const char *SRC_NAME[NSRC] = { "vban", "snapcast", "airplay", "dlna", "bluetooth", "spotify", "sendspin", "test",
                                      "sendspin2", "sendspin3", "vban2", "vban3" };
static int is_sendspin(int i) { return i == SENDSPIN_SRC || i == NLOOP || i == NLOOP + 1; }
static int is_vban_extra(int i) { return i == VBAN2_SRC || i == VBAN3_SRC; }

static volatile sig_atomic_t running = 1;
static void on_signal(int s) { (void)s; running = 0; }

static void logmsg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static int64_t now_ms(void) { return bus_now_ns(CLOCK_MONOTONIC) / 1000000; }
static double to_db(double x) { return x > 1e-7 ? 20.0 * log10(x) : -140.0; }

/* ------------------------------------------------------------------ Sources */

typedef struct {
    snd_pcm_t *pcm;
    int        playing;           /* le lecteur de la source a ouvert sa sous-voie et joue (/proc) */
    int        primed;            /* assez de son en réserve pour commencer à l'écouter */
    int        zone;              /* première zone qui l'écoute, -1 : aucune */
    unsigned   zones;             /* zones qui écoutent la source */
    int64_t    last_sound, sound_since, retry_at;
    double     win_peak;          /* crête sur la fenêtre du relevé */
    double     integ, fill_avg;   /* régulation de la réserve */
    unsigned long xruns, under, over;
    snd_ctl_elem_value_t *shift;  /* « PCM Rate Shift 100000 » de la sous-voie, NULL si introuvable */
    long       shift_cur;
    reserve_t  res;               /* réserve visée, adaptative */
    int        on_bus;            /* VBAN direct : lue dans l'anneau partagé br, à la position rpos */
    busr_t     br;
    uint32_t   rpos;
    uint32_t   wait;              /* sa position d'écriture tant que le lecteur attend : la première trame du son */
    int        waited;
    long       heard;             /* trames lues sans être écoutées, encore dans l'anneau (reprises si on l'écoute) */
    int        proc;              /* /proc/asound/.../status, gardé ouvert */
    int        fresh;             /* réserve prête à cette période : le son entre par le fondu de 2 ms */
    int        down;              /* relevés de suite où l'anneau ne joue plus : fermée au second */
    skew_t     sk;
    long       fin;               /* trames du fondu d'entrée déjà jouées (reprise après un manque) */
    int32_t    last[2];           /* dernière trame jouée : point de départ du fondu de sortie si le son manque */
    long       dk;                /* trames du fondu de sortie déjà jouées (il continue d'une période à l'autre) */
    int32_t    xf[2 * XF_MAX];    /* suite de l'ancienne position quand la réserve est ramenée d'un coup : */
    long       nxf;               /*   fondu enchaîné vers la nouvelle, au lieu d'un saut */
} src_t;

/* Anneaux directs des lecteurs ; VBAN 2/3 ont aussi un chemin Loopback de repli si la fréquence diffère. */
static const char *DIRECT_BUS[NSRC] = { [VBAN_SRC] = VBAN_BUS, [SENDSPIN_SRC] = SENDSPIN_BUS,
                                        [NLOOP] = SENDSPIN2_BUS, [NLOOP + 1] = SENDSPIN3_BUS,
                                        [VBAN2_SRC] = VBAN2_BUS, [VBAN3_SRC] = VBAN3_BUS };

typedef struct {
    src_t   s[NSRC];
    unsigned rate;
    long    period, edge;         /* edge : trames d'un fondu de bord (EDGE_MS) */
    double  loop_min_ms, vban_min_ms;
    int     nz;                   /* zones en service */
    int     active[NZ], pref[NZ]; /* source écoutée par chaque zone (-1 : aucune) ; imposée (-1 : auto) */
    int     mixact[NZ][NMX], mixpref[NZ][NMX]; /* sources mélangées B et C de chaque zone (-1 : aucune) ; demandées */
    int     mixoff[NZ][NMX];      /* B et C mises hors service (-1 : aucune) : l'auto de la zone ne les reprend pas en A */
    snd_ctl_t *ctl;
    char    card[32];
} srcs_t;

/* Le lecteur joue-t-il dans la sous-voie i ? Fichier gardé ouvert : relu depuis le début à chaque fois. */
static int proc_playing(srcs_t *S, int i)
{
    char b[256];
    ssize_t n;
    src_t *s = &S->s[i];
    const int dev = is_vban_extra(i) ? 1 : 0;
    const int sub = is_vban_extra(i) ? i - VBAN2_SRC : i;
    if (s->proc < 0) {
        snprintf(b, sizeof b, "/proc/asound/%s/pcm%dp/sub%d/status", S->card, dev, sub);
        if ((s->proc = open(b, O_RDONLY | O_CLOEXEC)) < 0)
            return 0;
    }
    if ((n = pread(s->proc, b, sizeof b - 1, 0)) < 0) {      /* carte retirée : rouvert la prochaine fois */
        close(s->proc);
        s->proc = -1;
        return 0;
    }
    b[n] = 0;
    return strstr(b, "RUNNING") || strstr(b, "DRAINING");
}

static int set_hw(snd_pcm_t *p, snd_pcm_stream_t dir, unsigned rate, unsigned ch, const snd_pcm_format_t *fmts, int nfmt,
                  snd_pcm_format_t *fmt, snd_pcm_uframes_t *period, snd_pcm_uframes_t *buffer, char *why, size_t wl)
{
    snd_pcm_hw_params_t *hw;
    snd_pcm_sw_params_t *sw;
    unsigned r = rate;
    int i, e;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_sw_params_alloca(&sw);
    if ((e = snd_pcm_hw_params_any(p, hw)) < 0
        || (e = snd_pcm_hw_params_set_rate_resample(p, hw, 0)) < 0
        || (e = snd_pcm_hw_params_set_access(p, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0) {
        snprintf(why, wl, "paramètres : %s", snd_strerror(e));
        return -1;
    }
    for (i = 0; i < nfmt; i++)
        if (snd_pcm_hw_params_set_format(p, hw, fmts[i]) == 0)
            break;
    if (i == nfmt) {
        snprintf(why, wl, "aucun format accepté (%s…)", snd_pcm_format_name(fmts[0]));
        return -1;
    }
    *fmt = fmts[i];
    if ((e = snd_pcm_hw_params_set_channels(p, hw, ch)) < 0) {
        snprintf(why, wl, "%u voies refusées : %s", ch, snd_strerror(e));
        return -1;
    }
    if ((e = snd_pcm_hw_params_set_rate_near(p, hw, &r, 0)) < 0 || r != rate) {
        snprintf(why, wl, "%u Hz refusé (proposé : %u Hz)", rate, r);
        return -1;
    }
    snd_pcm_hw_params_set_period_size_near(p, hw, period, 0);
    snd_pcm_hw_params_set_buffer_size_near(p, hw, buffer);
    if ((e = snd_pcm_hw_params(p, hw)) < 0) {
        snprintf(why, wl, "paramètres refusés : %s", snd_strerror(e));
        return -1;
    }
    snd_pcm_hw_params_get_period_size(hw, period, 0);
    snd_pcm_hw_params_get_buffer_size(hw, buffer);
    snd_pcm_sw_params_current(p, sw);
    snd_pcm_sw_params_set_avail_min(p, sw, *period);
    snd_pcm_sw_params_set_start_threshold(p, sw, dir == SND_PCM_STREAM_PLAYBACK ? *buffer - *period : 1);
    if ((e = snd_pcm_sw_params(p, sw)) < 0 || (e = snd_pcm_prepare(p)) < 0) {
        snprintf(why, wl, "préparation : %s", snd_strerror(e));
        return -1;
    }
    return 0;
}

/* Rattrapage d'horloge : vitesse de la sous-voie i, en 1/100000 d'écart (0 = vitesse nominale). */
static void src_shift(srcs_t *S, int i, long ppm100k)
{
    src_t *s = &S->s[i];
    if (!S->ctl || !s->shift || ppm100k == s->shift_cur)
        return;
    snd_ctl_elem_value_set_integer(s->shift, 0, 100000 + ppm100k);
    if (snd_ctl_elem_write(S->ctl, s->shift) >= 0)
        s->shift_cur = ppm100k;
}

static void src_close(srcs_t *S, int i)
{
    src_t *s = &S->s[i];
    if (s->pcm)
        snd_pcm_close(s->pcm);
    s->pcm = NULL;
    s->on_bus = 0;
    s->primed = 0;
    s->sound_since = 0;
    src_shift(S, i, 0);
}

static int src_open(srcs_t *S, int i, unsigned rate, snd_pcm_uframes_t period)
{
    static const snd_pcm_format_t f32[] = { SND_PCM_FORMAT_S32_LE };
    src_t *s = &S->s[i];
    snd_pcm_format_t fmt;
    snd_pcm_uframes_t per = period, buf = period * 16;
    char dev[80], why[160];             /* nom de carte (32) + hw:CARD=,DEV=,SUBDEV= */
    int e = 0;
    const int devno = is_vban_extra(i) ? 0 : 1;
    const int subdev = is_vban_extra(i) ? i - VBAN2_SRC : i;
    snprintf(dev, sizeof dev, "hw:CARD=%s,DEV=%d,SUBDEV=%d", S->card, devno, subdev);
    if ((e = snd_pcm_open(&s->pcm, dev, SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK)) < 0) {
        logmsg("Source %s : ouverture de %s impossible : %s", SRC_NAME[i], dev, snd_strerror(e));
        s->pcm = NULL;
        return -1;
    }
    if (set_hw(s->pcm, SND_PCM_STREAM_CAPTURE, rate, 2, f32, 1, &fmt, &per, &buf, why, sizeof why) < 0
        || (e = snd_pcm_start(s->pcm)) < 0) {
        logmsg("Source %s : %s (le lecteur doit jouer dans le pcm « audiopirx_%s », %u Hz)", SRC_NAME[i],
               e < 0 ? snd_strerror(e) : why, SRC_NAME[i], rate);
        snd_pcm_close(s->pcm);
        s->pcm = NULL;
        return -1;
    }
    logmsg("Source %s : en lecture (%s)", SRC_NAME[i], dev);
    return 0;
}

static void ctl_init(srcs_t *S)
{
    char name[48];
    int i, dev;
    snprintf(name, sizeof name, "hw:CARD=%s", S->card);
    if (snd_ctl_open(&S->ctl, name, 0) < 0) {
        logmsg("Loopback « %s » introuvable : module snd-aloop chargé ? (sans lui, aucune source)", S->card);
        S->ctl = NULL;
        return;
    }
    for (i = 0; i < NLOOP; i++) {
        snd_ctl_elem_value_t *v;
        for (dev = 0; dev < 2; dev++) {
            snd_ctl_elem_value_malloc(&v);
            snd_ctl_elem_value_set_interface(v, SND_CTL_ELEM_IFACE_PCM);
            snd_ctl_elem_value_set_name(v, "PCM Rate Shift 100000");
            snd_ctl_elem_value_set_device(v, dev);
            snd_ctl_elem_value_set_subdevice(v, i);
            if (snd_ctl_elem_read(S->ctl, v) >= 0) {
                S->s[i].shift = v;
                break;
            }
            snd_ctl_elem_value_free(v);
        }
        if (!S->s[i].shift && i == 0)
            logmsg("Loopback : réglage « PCM Rate Shift 100000 » introuvable, écart d'horloge non rattrapé");
        S->s[i].shift_cur = LONG_MIN;              /* écrit une première fois : vitesse nominale */
        src_shift(S, i, 0);
    }
    for (i = VBAN2_SRC; i <= VBAN3_SRC; i++) {
        snd_ctl_elem_value_t *v;
        S->s[i].shift_cur = LONG_MIN;
        if (snd_ctl_elem_value_malloc(&v) < 0)
            continue;
        snd_ctl_elem_value_set_interface(v, SND_CTL_ELEM_IFACE_PCM);
        snd_ctl_elem_value_set_name(v, "PCM Rate Shift 100000");
        snd_ctl_elem_value_set_device(v, 1);
        snd_ctl_elem_value_set_subdevice(v, i - VBAN2_SRC);
        if (snd_ctl_elem_read(S->ctl, v) >= 0)
            S->s[i].shift = v;
        else
            snd_ctl_elem_value_free(v);
        src_shift(S, i, 0);
    }
}

static int src_live(const src_t *s) { return s->pcm || s->on_bus; }
static int sounding(const src_t *s, int64_t t) { return src_live(s) && s->sound_since && t - s->last_sound < HOLD_MS; }

/* Réserve de la source : bornes selon son chemin (Loopback ou VBAN direct) ; pas : 2 ou 3 ms, au moins une période. */
static void src_reserve_init(srcs_t *S, int i, int64_t t)
{
    int bus = S->s[i].on_bus;
    double ms = !bus ? S->loop_min_ms : is_sendspin(i) ? SENDSPIN_MS : S->vban_min_ms;
    double max = !bus ? LOOP_MAX_MS : is_sendspin(i) ? SENDSPIN_MS : VBAN_MAX_MS;
    long step = (long)((bus ? 3.0 : 2.0) * S->rate / 1000.0);
    if (step < S->period)
        step = S->period;
    reserve_init(&S->s[i].res, (long)(ms * S->rate / 1000.0), (long)(max * S->rate / 1000.0), step, t);
}

/* ------------------------------------------------------------------ VBAN direct */

/* Position d'écriture ; en-tête illisible (écrivain arrêté en pleine mise à jour) : rien de nouveau. */
static uint32_t bus_wpos(const src_t *s)
{
    bus_snap_t sn;
    return bus_snapshot_try(s->br.h, &sn, 20000) ? sn.wpos : s->rpos;
}

/* L'anneau du lecteur de la source i est-il là, à la fréquence du moteur, et reçoit-il ? */
static int direct_live(srcs_t *S, int i)
{
    src_t *s = &S->s[i];
    bus_snap_t sn;
    if (s->br.h && bus_replaced(&s->br, DIRECT_BUS[i])) {   /* lecteur redémarré : nouvel anneau */
        if (s->on_bus)
            src_close(S, i);
        bus_unmap(&s->br);
    }
    if (!s->br.h && bus_open(&s->br, DIRECT_BUS[i]) < 0)
        return 0;
    if (s->br.h->rate != S->rate || s->br.h->channels != 2 || !bus_snapshot_try(s->br.h, &sn, 20000))
        return 0;
    if (sn.state == BUS_RUNNING && bus_now_ns(CLOCK_MONOTONIC) - sn.hb_ns < 1500000000LL)
        return 1;
    s->wait = sn.wpos;                                      /* il attend : le son commencera ici */
    s->waited = 1;
    return 0;
}

/* Recule la lecture d'au plus back trames (ce que l'anneau garde encore), sans dépasser la réserve visée et une
 * période : le début du son est joué, et la réserve est prête tout de suite. */
static void src_rewind(srcs_t *S, src_t *s, long back)
{
    const long most = s->res.cur + S->period;
    s->rpos -= (uint32_t)(back < 0 ? 0 : back > most ? most : back);
}

/* État de la source i : ouverte dès que son lecteur joue, fermée quand il s'arrête. Renvoie 1 si elle a changé. */
static int src_poll(srcs_t *S, int i, int64_t t)
{
    src_t *s = &S->s[i];
    const int was = src_live(s);
    if (DIRECT_BUS[i] && direct_live(S, i)) {               /* lu dans l'anneau du lecteur, sans Loopback */
        if (!s->on_bus) {
            uint32_t w;
            if (s->pcm)
                src_close(S, i);
            s->on_bus = 1;
            s->primed = 0;
            s->sound_since = 0;
            s->heard = 0;
            s->rpos = w = bus_wpos(s);
            src_reserve_init(S, i, t);
            if (s->waited)
                src_rewind(S, s, (long)(w - s->wait));
            s->waited = 0;
            logmsg("Source %s : lecture directe, sans Loopback (réserve %.0f ms)", SRC_NAME[i], 1000.0 * s->res.cur / S->rate);
        }
        s->playing = 1;
        s->down = 0;
        return !was;
    }
    if (s->on_bus && ++s->down < 2)                         /* un seul relevé : peut-être lu pendant une mise à jour */
        return 0;
    if (s->on_bus) {
        logmsg("Source %s : arrêtée", SRC_NAME[i]);
        src_close(S, i);
        src_reserve_init(S, i, t);
    }
    if (i >= NLOOP && !is_vban_extra(i)) {                  /* pas de sous-voie du Loopback : son anneau, ou rien */
        s->playing = 0;
        return was != src_live(s);
    }
    s->playing = proc_playing(S, i);
    if (s->playing)
        s->down = 0;
    else if (s->pcm && ++s->down < 2)                       /* un seul relevé : le lecteur se reprend après un manque */
        return 0;
    if (s->playing && !s->pcm && t >= s->retry_at) {
        if (src_open(S, i, S->rate, (snd_pcm_uframes_t)S->period) < 0)
            s->retry_at = t + 5000;
    } else if (!s->playing && s->pcm) {
        logmsg("Source %s : arrêtée", SRC_NAME[i]);
        src_close(S, i);
    }
    return was != src_live(s);
}

/* La source i est-elle B ou C mise hors service dans la zone z ? */
static int is_off(const srcs_t *S, int z, int i)
{
    int j, off = 0;
    for (j = 0; j < NMX; j++)
        off |= S->mixoff[z][j] == i;
    return off;
}

/* Source de chaque zone. Imposée : écoutée seule (si elle joue). Auto : le dernier arrivé gagne, parmi les sources
 * qu'aucune autre zone n'impose ni n'écoute déjà ; rien ne joue : la zone reste sur sa source tant qu'elle est ouverte. */
static void choose(srcs_t *S, int64_t t, int *next, int (*mnext)[NMX])
{
    int z, i, y, j, q, taken[NSRC] = { 0 };
    for (z = 0; z < S->nz; z++) {
        if (S->pref[z] >= 0)
            taken[S->pref[z]] = 1;
        for (j = 0; j < NMX; j++)
            if (S->mixpref[z][j] >= 0)
                taken[S->mixpref[z][j]] = 1;
    }
    for (z = 0; z < S->nz; z++) {
        int best = -1, cur = S->active[z];
        if (S->pref[z] >= 0) {
            next[z] = src_live(&S->s[S->pref[z]]) ? S->pref[z] : -1;
            continue;
        }
        for (i = 0; i < NSRC; i++) {
            int other = 0;
            for (y = 0; y < z; y++)
                other |= next[y] == i;
            if (taken[i] || other || is_off(S, z, i) || !sounding(&S->s[i], t))
                continue;
            if (best < 0 || S->s[i].sound_since > S->s[best].sound_since)
                best = i;
        }
        if (best < 0 && cur >= 0 && src_live(&S->s[cur]) && !taken[cur] && !is_off(S, z, cur)) {
            int other = 0;
            for (y = 0; y < z; y++)
                other |= next[y] == cur;
            if (!other)
                best = cur;
        }
        next[z] = best;
    }
    for (z = S->nz; z < NZ; z++)
        next[z] = -1;
    /* Sources mélangées B et C : partage entre zones autorisé, mais pas deux fois dans une même zone. */
    for (z = 0; z < NZ; z++)
        for (j = 0; j < NMX; j++) {
            int m = z < S->nz ? S->mixpref[z][j] : -1, other = m >= 0 && next[z] == m;
            for (q = 0; q < j && m >= 0; q++)
                other |= mnext[z][q] == m;
            mnext[z][j] = m >= 0 && !other && src_live(&S->s[m]) ? m : -1;
        }
}

static double peak_s32(const int32_t *b, long n)
{
    int32_t m = 0;
    long i;
    for (i = 0; i < n; i++) {
        int32_t v = b[i] == INT32_MIN ? INT32_MAX : abs(b[i]);
        if (v > m)
            m = v;
    }
    return m / 2147483648.0;
}

/* Trames prêtes ; -1 si la source a disparu (fermée). */
static long src_avail(srcs_t *S, int i)
{
    src_t *s = &S->s[i];
    snd_pcm_sframes_t av;
    if (s->on_bus) {
        uint32_t w = bus_wpos(s), n = w - s->rpos;
        if (n > s->br.h->capacity - s->br.h->guard) {        /* rattrapée par l'écrivain : on repart de sa position */
            s->xruns++;
            s->primed = 0;
            s->rpos = w;
            return 0;
        }
        return (long)n;
    }
    if (!s->pcm)
        return -1;
    av = snd_pcm_avail(s->pcm);
    if (av == -EPIPE || av == -ESTRPIPE) {
        s->xruns++;
        s->primed = 0;
        if (snd_pcm_prepare(s->pcm) < 0 || snd_pcm_start(s->pcm) < 0) {
            src_close(S, i);
            return -1;
        }
        return 0;
    }
    if (av < 0) {
        src_close(S, i);
        return -1;
    }
    return (long)av;
}

/* Lit ce qu'une source a produit, au plus max trames ; renvoie les trames lues, -1 si elle a disparu. */
static long src_read(src_t *s, int32_t *buf, long max)
{
    snd_pcm_sframes_t r;
    if (max <= 0)
        return 0;
    if (s->on_bus) {
        uint32_t w = bus_wpos(s), n = w - s->rpos, done = 0;
        if (n > s->br.h->capacity - s->br.h->guard) {
            s->xruns++;
            s->primed = 0;
            s->rpos = w;
            return 0;
        }
        if (n > (uint32_t)max)
            n = (uint32_t)max;
        while (done < n) {
            uint32_t c = bus_rcontig(&s->br, s->rpos + done);
            if (c > n - done)
                c = n - done;
            memcpy(buf + (size_t)done * 2, bus_rslot(&s->br, s->rpos + done), (size_t)c * 2 * sizeof(int32_t));
            done += c;
        }
        if (!bus_intact(&s->br, s->rpos)) {                  /* réécrites pendant la copie */
            s->xruns++;
            s->primed = 0;
            s->rpos = bus_wpos(s);
            return 0;
        }
        s->rpos += n;
        return (long)n;
    }
    r = snd_pcm_readi(s->pcm, buf, max);
    if (r == -EAGAIN)
        return 0;
    if (r == -EPIPE || r == -ESTRPIPE) {
        s->xruns++;
        s->primed = 0;
        if (snd_pcm_prepare(s->pcm) < 0 || snd_pcm_start(s->pcm) < 0)
            return -1;
        return 0;
    }
    return r < 0 ? -1 : r;
}

/* Une période lue pendant un glissement (rattrapage d'horloge) : les trames d'avant et d'après sont dans l'anneau. */
static long src_glide(src_t *s, int32_t *buf, int32_t *scratch, long period)
{
    const uint32_t need = (uint32_t)(GL_PRE + period + 1 + GL_POST), pos = s->rpos - GL_PRE;
    uint32_t done = 0;
    long used;
    if (bus_wpos(s) - s->rpos < need - GL_PRE) {             /* réserve presque vide : lecture simple */
        s->sk.g.dir = 0;
        return src_read(s, buf, period);
    }
    while (done < need) {
        uint32_t c = bus_rcontig(&s->br, pos + done);
        if (c > need - done)
            c = need - done;
        memcpy(scratch + (size_t)done * 2, bus_rslot(&s->br, pos + done), (size_t)c * 2 * sizeof(int32_t));
        done += c;
    }
    if (!bus_intact(&s->br, pos)) {                          /* réécrites pendant la copie */
        s->xruns++;
        s->primed = 0;
        s->rpos = bus_wpos(s);
        return 0;
    }
    glide_run(&s->sk.g, buf, period, scratch + 2 * GL_PRE, period + 2, 2, &used);
    skew_moved(&s->sk, used - period);
    s->rpos += (uint32_t)used;
    return period;
}

/* Jette n trames (trop d'avance). */
static void src_skip(srcs_t *S, int i, long n, int32_t *scratch)
{
    src_t *s = &S->s[i];
    if (s->on_bus) {
        s->rpos += (uint32_t)n;
        return;
    }
    while (n > 0) {
        long r = src_read(s, scratch, n > S->period * 16 ? S->period * 16 : n);
        if (r <= 0) {
            if (r < 0)
                src_close(S, i);
            break;
        }
        n -= r;
    }
}

static void note_sound(src_t *s, const int32_t *b, long frames, int64_t t)
{
    double pk = peak_s32(b, frames * 2);
    if (pk > s->win_peak)
        s->win_peak = pk;
    if (to_db(pk) > SOUND_DB) {
        if (!s->sound_since || t - s->last_sound >= HOLD_MS)
            s->sound_since = t;
        s->last_sound = t;
    } else if (s->sound_since && t - s->last_sound >= HOLD_MS) {
        s->sound_since = 0;
    }
}

/* Une période de la source i dans buf (silence si elle n'en a pas assez), avec la tenue de sa réserve :
 * Loopback, vitesse de la sous-voie (PI) ; VBAN direct, un glissement d'une trame de loin en loin. */
static void src_take(srcs_t *S, int i, int32_t *buf, int32_t *scratch, int64_t t)
{
    src_t *s = &S->s[i];
    long period = S->period, av, got = 0, target, lim, lead = 0;
    double alpha = (double)period / (0.25 * S->rate);

    s->fresh = 0;
    if (!src_live(s) || (av = src_avail(S, i)) < 0)
        goto out;
    reserve_relax(&s->res, t);
    target = s->res.cur;
    if (!s->primed && s->on_bus && is_sendspin(i) && av > target && av < target + period)
        lead = target + period - av;                        /* départ au milieu de la période : réserve juste dès la
                                                               première trame, rien à rattraper ensuite */
    if (!s->primed && av + lead >= target + period) {
        s->primed = s->fresh = 1;
        s->fin = 0;                                          /* reprise : fondu d'entrée */
        s->fill_avg = (double)target;
        skew_reset(&s->sk, target);
    }
    lim = target + (8 * period > target ? 8 * period : target);
    if (av > lim) {                                         /* beaucoup trop d'avance : retour à la réserve */
        long drop = av - target - period;
        s->nxf = 0;
        if (s->primed && s->fin >= S->edge && S->edge <= XF_MAX) {   /* en pleine lecture : la suite de l'ancienne
                                                                        position, pour un fondu enchaîné */
            long r = src_read(s, s->xf, S->edge);
            if (r > 0) {
                s->nxf = r;
                drop -= r;
            }
        }
        if (drop > 0)
            src_skip(S, i, drop, scratch);
        s->over++;
        s->fill_avg = (double)target;                       /* la moyenne aussi : restée haute, elle ferait encore retirer */
        skew_reset(&s->sk, target);                         /* des trames pendant des secondes, à une réserve déjà juste */
        if (!src_live(s) || (av = src_avail(S, i)) < 0)
            goto out;
    }
    if (s->primed) {
        if (s->on_bus)
            skew_step(&s->sk, av + lead - period, target, (long)(S->rate / 1000), (double)period / (SKEW_AVG * S->rate));
        got = s->on_bus && s->sk.g.dir ? src_glide(s, buf, scratch, period) : src_read(s, buf + 2 * lead, period - lead);
        if (got < 0) {
            src_close(S, i);
            got = 0;
        }
        if (lead && got == period - lead) {                 /* silence, puis le son (fondu d'entrée décalé d'autant) */
            memset(buf, 0, (size_t)lead * 2 * sizeof(int32_t));
            got = period;
        } else if (lead) {
            got = 0;                                        /* anneau repris de zéro : silence, réserve à refaire */
        }
        if (got > 0 && s->nxf) {                            /* réserve ramenée d'un coup : fondu enchaîné */
            long k, n = s->nxf < got ? s->nxf : got;
            for (k = 0; k < n; k++) {
                double g = (double)(k + 1) / (double)(n + 1);
                buf[2 * k] = (int32_t)lrint(s->xf[2 * k] + (buf[2 * k] - (double)s->xf[2 * k]) * g);
                buf[2 * k + 1] = (int32_t)lrint(s->xf[2 * k + 1] + (buf[2 * k + 1] - (double)s->xf[2 * k + 1]) * g);
            }
        }
        s->nxf = 0;
        if (got > 0 && s->fin < S->edge) {                  /* fondu d'entrée (début, reprise après un manque) */
            long k;
            for (k = lead; k < got && s->fin < S->edge; k++, s->fin++) {
                double g = (double)(s->fin + 1) / (double)(S->edge + 1);
                buf[2 * k] = (int32_t)lrint(buf[2 * k] * g);
                buf[2 * k + 1] = (int32_t)lrint(buf[2 * k + 1] * g);
            }
        }
        if (got < period) {                                 /* manque de son : la réserve grandit */
            s->under++;
            s->primed = 0;
            reserve_miss(&s->res, t);
        }
        if (got > 0)
            note_sound(s, buf, got, t);
        if (s->on_bus) {
            s->fill_avg = s->sk.avg;
        } else if (s->pcm && (av = snd_pcm_avail(s->pcm)) >= 0) {   /* réserve moyenne -> vitesse (PI) */
            double err, u;
            s->fill_avg += (av - s->fill_avg) * alpha;
            err = (s->fill_avg - target) / S->rate;          /* s */
            s->integ = dsp_clamp(s->integ + err * period / S->rate, -0.5, 0.5);
            u = -(err * 4000.0 + s->integ * 400.0);          /* en 1/100000 */
            src_shift(S, i, lrint(dsp_clamp(u, -SHIFT_MAX, SHIFT_MAX)));
        }
    }
out:
    if (got > 0) {
        s->last[0] = buf[2 * got - 2];
        s->last[1] = buf[2 * got - 1];
        s->dk = 0;
    }
    if (got < period) {             /* le son manque : il descend en 2 ms depuis la dernière trame, même à cheval sur
                                       deux périodes, sans marche */
        long k = 0, n = period - got;
        if (s->last[0] || s->last[1]) {
            for (; k < n && s->dk < S->edge; k++, s->dk++) {
                double g = 1.0 - (double)(s->dk + 1) / (double)(S->edge + 1);
                buf[2 * (got + k)] = (int32_t)lrint(s->last[0] * g);
                buf[2 * (got + k) + 1] = (int32_t)lrint(s->last[1] * g);
            }
            if (s->dk >= S->edge)
                s->last[0] = s->last[1] = 0;
        }
        memset(buf + (got + k) * 2, 0, (size_t)(n - k) * 2 * sizeof(int32_t));
    }
}

/* ------------------------------------------------------------------ Réglages */

typedef struct {
    struct stat st_live, st_saved;
    int have;
} watch_t;

/* À la nanoseconde : deux réglages écrits dans la même seconde se distinguent toujours. */
static int same_time(const struct stat *a, const struct stat *b)
{
    return a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec;
}

static int changed(watch_t *w, const char *live, const char *saved, const char **use)
{
    struct stat a, b;
    int la = stat(live, &a) == 0, lb = stat(saved, &b) == 0, ch;
    if (!la) memset(&a, 0, sizeof a);
    if (!lb) memset(&b, 0, sizeof b);
    ch = !w->have || a.st_ino != w->st_live.st_ino || a.st_size != w->st_live.st_size || !same_time(&a, &w->st_live)
       || b.st_size != w->st_saved.st_size || !same_time(&b, &w->st_saved);
    w->st_live = a;
    w->st_saved = b;
    w->have = 1;
    *use = la ? live : lb ? saved : NULL;
    return ch;
}

/* Fichier KEY=VALUE : cb(clé, valeur) pour chaque ligne. */
static int read_kv(const char *path, void (*cb)(void *, const char *, const char *), void *ctx)
{
    char line[256];
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '='), *v, *e;
        if (line[0] == '#' || !eq)
            continue;
        *eq = 0;
        v = eq + 1;
        if (*v == '"' || *v == '\'')
            v++;
        for (e = v + strlen(v); e > v && strchr("\r\n\"' \t", e[-1]); e--)
            ;
        *e = 0;
        cb(ctx, line, v);
    }
    fclose(f);
    return 0;
}

typedef struct {
    dsp_cfg_t c;
    int    pref[NZ], mix[NZ][NMX], mixon[NZ][NMX], eq[NZ];
    int    lim[NZ];               /* limiteur de la zone (ZONEz_LIM) ; -1 : clé absente, ancien réglage commun LIM_ON */
    double lvl[NZ][MIX_NS], tone[NZ][MIX_NS][TONE_NB];  /* niveaux et correcteurs de A, B, C (dB) */
} outcfg_t;

static void oc_reset(outcfg_t *o, const dsp_cfg_t *c0)
{
    int z, j;
    memset(o, 0, sizeof *o);
    o->c = *c0;
    for (z = 0; z < NZ; z++) {
        o->pref[z] = -1;
        o->eq[z] = 1;
        o->lim[z] = -1;
        for (j = 0; j < NMX; j++) {
            o->mix[z][j] = -1;
            o->mixon[z][j] = 1;
        }
    }
}

static int src_index(const char *v)
{
    int i;
    for (i = 0; i < NSRC; i++)
        if (!strcmp(v, SRC_NAME[i]))
            return i;
    return -1;
}

static void dsp_kv(void *ctx, const char *k, const char *v)
{
    outcfg_t *o = ctx;
    dsp_cfg_t *c = &o->c;
    int n;
    char f[16];
    if (!strcmp(k, "XO_SLOPE")) c->slope = atoi(v);
    else if (!strcmp(k, "ZONES")) c->n_zones = atoi(v);
    else if (!strcmp(k, "SOURCE")) o->pref[0] = src_index(v);           /* ancien nom de ZONE1_SOURCE */
    else if (!strcmp(k, "VOLUME_DB")) c->volume_db[0] = atof(v);        /* ancien nom de ZONE1_VOLUME_DB */
    else if (sscanf(k, "ZONE%d_%15s", &n, f) == 2 && n >= 1 && n <= NZ) {
        if (!strcmp(f, "SOURCE")) o->pref[n - 1] = src_index(v);
        else if (!strcmp(f, "VOLUME_DB")) c->volume_db[n - 1] = atof(v);
        else if (!strcmp(f, "MIX_SOURCE")) o->mix[n - 1][0] = src_index(v);
        else if (!strcmp(f, "MIX2_SOURCE")) o->mix[n - 1][1] = src_index(v);
        else if (!strcmp(f, "MIX_B_ON")) o->mixon[n - 1][0] = atoi(v) != 0;
        else if (!strcmp(f, "MIX_C_ON")) o->mixon[n - 1][1] = atoi(v) != 0;
        else if (!strncmp(f, "MIX_", 4) && f[4] >= 'A' && f[4] <= 'C' && !strcmp(f + 5, "_DB"))
            o->lvl[n - 1][f[4] - 'A'] = dsp_clamp(atof(v), MIX_OFF_DB, 0.0);
        else if (f[0] >= 'A' && f[0] <= 'C' && f[1] == '_') {               /* correcteur : A_BASS_DB, B_MID_DB… */
            int b = !strcmp(f + 2, "BASS_DB") ? 0 : !strcmp(f + 2, "MID_DB") ? 1 : !strcmp(f + 2, "TREBLE_DB") ? 2 : -1;
            if (b >= 0)
                o->tone[n - 1][f[0] - 'A'][b] = dsp_clamp(atof(v), -TONE_MAX_DB, TONE_MAX_DB);
        }
        else if (!strcmp(f, "EQ")) o->eq[n - 1] = atoi(v) != 0;
        else if (!strcmp(f, "LIM")) o->lim[n - 1] = atoi(v) != 0;
    } else if (sscanf(k, "OUT%d_%15s", &n, f) == 2 && n >= 1 && n <= DSP_MAX_OUT) {
        dsp_out_t *x = &c->o[n - 1];
        if (!strcmp(f, "ZONE")) x->zone = atoi(v) - 1;
        else if (!strcmp(f, "SRC"))
            x->src = !strcmp(v, "L") ? SRC_L : !strcmp(v, "R") ? SRC_R : !strcmp(v, "M") ? SRC_M : SRC_OFF;
        else if (!strcmp(f, "HP")) x->hp = atof(v);
        else if (!strcmp(f, "LP")) x->lp = atof(v);
        else if (!strcmp(f, "GAIN_DB")) x->gain_db = atof(v);
        else if (!strcmp(f, "DELAY_MS")) x->delay_ms = atof(v);
        else if (!strcmp(f, "INVERT")) x->invert = atoi(v);
        else if (!strcmp(f, "SUBSONIC")) x->subsonic = atof(v);
    }
}

static void eq_kv(void *ctx, const char *k, const char *v) { eq_parse_kv(ctx, k, v); }

/* Limiteur de la zone z : son propre interrupteur, que ses traitements soient en service ou non. Réglages d'avant
 * (sans ZONEz_LIM) : le limiteur commun LIM_ON, qui n'agissait que dans les zones traitées. */
static int zone_lim(const outcfg_t *o, const eq_t *e, int z) { return o->lim[z] >= 0 ? o->lim[z] : e->lim_on && o->eq[z]; }

/* Déclenchement de la sirène : fichier « 1 <échéance en ns, CLOCK_MONOTONIC ; 0 = maintenu> » ou « 0 », écrit par la
 * page web (jamais enregistré : au démarrage, la sirène se tait). Relu seulement quand il change ; l'échéance est
 * vérifiée à chaque appel. */
typedef struct { struct stat st; int seen, flag; long long deadline; } sirwatch_t;

/* Contenu du fichier et état de ce même fichier (fstat du descripteur) : remplacé entre-temps par la page web, il
 * serait sinon pris pour déjà lu. Longueur lue, -1 si le fichier manque. */
static int sir_read(const char *path, char *buf, size_t size, struct stat *st)
{
    int len = -1, fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (fstat(fd, st) == 0)
        len = (int)read(fd, buf, size - 1);
    close(fd);
    return len;
}

static int sir_poll(sirwatch_t *w, const char *path)
{
    struct stat st;
    struct timespec now;
    if (stat(path, &st) != 0) {
        w->seen = 0;
        w->flag = 0;
    } else if (!w->seen || st.st_ino != w->st.st_ino || st.st_size != w->st.st_size
               || st.st_mtim.tv_sec != w->st.st_mtim.tv_sec || st.st_mtim.tv_nsec != w->st.st_mtim.tv_nsec) {
        char buf[64];
        int len = sir_read(path, buf, sizeof buf, &st);
        long long flag = 0, dl = 0;
        w->seen = 1;
        w->st = st;
        w->flag = 0;
        w->deadline = 0;
        if (len > 0) {
            buf[len] = 0;
            if (sscanf(buf, "%lld %lld", &flag, &dl) >= 1 && flag == 1) {
                w->flag = 1;
                w->deadline = dl > 0 ? dl : 0;
            }
        }
    }
    if (!w->flag)
        return 0;
    if (w->deadline) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        if ((long long)now.tv_sec * 1000000000LL + now.tv_nsec >= w->deadline)
            return 0;                                /* client disparu : la sirène se relâche */
    }
    return 1;
}

/* Son 8 bits demandé ? Fichier « <instant de la demande> », « <instant> <échéance> » (son maintenu jusque-là) ou « 0 »
 * (arrêt), écrit par la page web ; ns, CLOCK_MONOTONIC. Un son se joue tout de suite : une demande de plus d'une seconde
 * (moteur ou plugin qui vient de démarrer) est ignorée, sauf maintenue et pas encore échue, comme pour la sirène.
 * Renvoie CHP_ONCE, CHP_HELD ou CHP_STOP une seule fois par demande (CHP_STOP aussi à l'échéance), sinon 0. */
#define CHP_FRESH_NS 1000000000LL
static int chp_expired(sirwatch_t *w, long long now)
{
    if (!w->flag || now < w->deadline)
        return 0;
    w->flag = 0;
    return CHP_STOP;
}

static int chp_poll(sirwatch_t *w, const char *path)
{
    struct stat st;
    struct timespec now;
    char buf[64];
    long long t = 0, dl = 0, ns, age;
    int len, held = w->flag;
    clock_gettime(CLOCK_MONOTONIC, &now);
    ns = (long long)now.tv_sec * 1000000000LL + now.tv_nsec;
    if (stat(path, &st) != 0) {
        w->seen = w->flag = 0;
        return held ? CHP_STOP : 0;
    }
    if (w->seen && st.st_ino == w->st.st_ino && st.st_size == w->st.st_size && st.st_mtim.tv_sec == w->st.st_mtim.tv_sec
        && st.st_mtim.tv_nsec == w->st.st_mtim.tv_nsec)
        return chp_expired(w, ns);
    len = sir_read(path, buf, sizeof buf, &st);
    w->seen = 1;
    w->st = st;
    w->flag = 0;
    buf[len > 0 ? len : 0] = 0;
    if (sscanf(buf, "%lld %lld", &t, &dl) < 1 || t < 0)
        return held ? CHP_STOP : 0;                  /* illisible : un son maintenu ne doit pas rester sans fin */
    if (t == 0)
        return CHP_STOP;
    age = ns - t;
    if (age > -CHP_FRESH_NS && dl > ns) {
        w->flag = 1;
        w->deadline = dl;
        return CHP_HELD;
    }
    if (age > -CHP_FRESH_NS && age < CHP_FRESH_NS && dl <= 0)
        return CHP_ONCE;
    return held ? CHP_STOP : 0;
}

/* ------------------------------------------------------------------ Sortie DAC */

/* 16 et 24 bits : au bit près si le son y tient déjà, sinon tramage triangulaire (dsp.h). */
static void to_dac(const int32_t *in, void *out, long samples, snd_pcm_format_t fmt, uint32_t *rng)
{
    if (fmt == SND_PCM_FORMAT_S32_LE)
        memcpy(out, in, (size_t)samples * 4);
    else if (fmt == SND_PCM_FORMAT_S24_LE)
        dsp_to24(in, out, samples, rng);
    else
        dsp_to16(in, out, samples, rng);
}

/* ------------------------------------------------------------------ Cartes supplémentaires
 *
 * Le DAC principal donne l'horloge (écritures bloquantes). Chaque carte supplémentaire (-a « dev:voies ... », trois au
 * plus) reçoit les voies de la matrice qui suivent celles du DAC principal. Elle a son propre quartz : sa réserve est
 * tenue au niveau de celle du DAC principal (latences alignées) en glissant de loin en loin d'une trame (glide.h, qui
 * demande GL_POST trames d'avance : 0,35 ms, comptées dans la réserve). Écritures non bloquantes : une carte absente,
 * débranchée ou en difficulté ne coupe jamais le son des autres ; elle est rouverte toutes les 5 s.
 *
 * Carte USB : au moins XO_USB_MS de réserve, quitte à jouer un peu après le DAC principal. Avec 3 ms (tampon de 192 / 64
 * à 48 kHz, PCM2704, Pi 3), le pilote sautait des paquets de 1 ms sans signaler de manque, et chaque trou demandait
 * ensuite 48 rattrapages ; aucun avec 6,3 ms. */
#define XO_MAX 3
#define XO_USB_MS 6

typedef struct {
    char dev[128];
    unsigned ch, off;                 /* voies de la carte ; première voie de la matrice qui lui revient */
    snd_pcm_t *pcm;
    snd_pcm_format_t fmt;
    snd_pcm_uframes_t per, buf;
    long target;                      /* réserve visée (trames) : celle du DAC principal */
    skew_t sk;
    int64_t retry_at;
    unsigned long xruns, drops;
    int32_t *in, *tmp, *res;          /* dernières trames reçues ; voies extraites (à leur suite) ; période à écrire */
    int32_t *xf;                      /* début de la période jetée (suite du son écrit) : fondu enchaîné ensuite */
    long nxf;
    void *obuf;
    char why[160];
} xout_t;

static xout_t XO[XO_MAX];
static int NXO;

/* « dev:voies dev:voies » (le dernier « : » sépare les voies) ; renvoie les voies de toutes les cartes, -1 si erreur */
static int xo_parse(const char *spec, unsigned main_ch)
{
    char buf[512], *save = NULL, *tok;
    unsigned off = main_ch;
    snprintf(buf, sizeof buf, "%s", spec ? spec : "");
    NXO = 0;
    for (tok = strtok_r(buf, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save)) {
        char *c = strrchr(tok, ':');
        int ch = c ? atoi(c + 1) : 0;
        if (!c || ch < 1 || off + (unsigned)ch > DSP_MAX_OUT || NXO >= XO_MAX || c - tok >= (long)sizeof XO[0].dev)
            return -1;
        *c = 0;
        memset(&XO[NXO], 0, sizeof XO[NXO]);
        snprintf(XO[NXO].dev, sizeof XO[NXO].dev, "%s", tok);
        XO[NXO].ch = (unsigned)ch;
        XO[NXO].off = off;
        off += (unsigned)ch;
        NXO++;
    }
    return (int)off;
}

static void xo_close(xout_t *x)
{
    if (x->pcm) {
        snd_pcm_drop(x->pcm);
        snd_pcm_close(x->pcm);
        x->pcm = NULL;
    }
}

/* Réserve de silence, puis départ */
static void xo_prime(xout_t *x)
{
    long left = x->target;
    x->nxf = 0;                                  /* après le silence : rien à enchaîner */
    memset(x->obuf, 0, (size_t)(x->per + 1) * x->ch * 4);
    while (left > 0) {
        long n = left > (long)x->per ? (long)x->per : left;
        snd_pcm_sframes_t w = snd_pcm_writei(x->pcm, x->obuf, (snd_pcm_uframes_t)n);
        if (w <= 0)
            break;
        left -= w;
    }
    snd_pcm_start(x->pcm);
    skew_reset(&x->sk, x->target);
    memset(x->in, 0, (size_t)(GL_PRE + GL_POST) * x->ch * sizeof(int32_t));
}

/* La carte ouverte est-elle en USB ? (/proc/asound/cardN/usbid n'existe que pour elles) */
static int xo_usb(snd_pcm_t *p)
{
    snd_pcm_info_t *info;
    char path[64];
    int card;
    snd_pcm_info_alloca(&info);
    if (snd_pcm_type(p) != SND_PCM_TYPE_HW || snd_pcm_info(p, info) < 0 || (card = snd_pcm_info_get_card(info)) < 0)
        return 0;
    snprintf(path, sizeof path, "/proc/asound/card%d/usbid", card);
    return access(path, F_OK) == 0;
}

static void xo_open(xout_t *x, unsigned rate, snd_pcm_uframes_t period, snd_pcm_uframes_t main_buf, int64_t t)
{
    static const snd_pcm_format_t fmts[] = { SND_PCM_FORMAT_S32_LE, SND_PCM_FORMAT_S24_LE, SND_PCM_FORMAT_S16_LE };
    char why[160];
    long low = 0;                                /* réserve minimale de cette carte */
    x->retry_at = t + 5000;
    x->per = period;
    x->buf = 2 * main_buf + 4 * period;
    if (!x->in) {
        x->in = calloc((GL_PRE + GL_POST + period) * x->ch, sizeof(int32_t));
        x->res = calloc((period + 1) * x->ch, sizeof(int32_t));
        x->xf = calloc((size_t)XF_MAX * x->ch, sizeof(int32_t));
        x->obuf = calloc((period + 1) * x->ch, sizeof(int32_t));
        if (!x->in || !x->res || !x->xf || !x->obuf) {
            free(x->in);
            free(x->res);
            free(x->xf);
            free(x->obuf);
            x->in = x->res = x->xf = NULL;
            x->obuf = NULL;
            return;
        }
        x->tmp = x->in + (GL_PRE + GL_POST) * x->ch;
    }
    if (snd_pcm_open(&x->pcm, x->dev, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) < 0)
        x->pcm = NULL;
    else if (xo_usb(x->pcm))
        low = (long)rate * XO_USB_MS / 1000;
    if (x->buf < (snd_pcm_uframes_t)low + 4 * period)
        x->buf = (snd_pcm_uframes_t)low + 4 * period;
    if (!x->pcm) {
        snprintf(why, sizeof why, "introuvable (carte branchée ?)");
    } else if (set_hw(x->pcm, SND_PCM_STREAM_PLAYBACK, rate, x->ch, fmts, 3, &x->fmt, &x->per, &x->buf, why, sizeof why) < 0) {
        xo_close(x);
    } else if (x->per != period) {               /* même période que le DAC principal : une période écrite par tour */
        snprintf(why, sizeof why, "période %lu refusée (proposé : %lu)", (unsigned long)period, (unsigned long)x->per);
        xo_close(x);
    } else {
        const long level = (long)main_buf - (long)period / 2 - GL_POST;
        x->target = level > low ? level : low;
        if (x->target > (long)x->buf - 2 * (long)period)
            x->target = (long)x->buf - 2 * (long)period;
        if (x->target < 2 * (long)period)
            x->target = 2 * (long)period;
        xo_prime(x);
        x->why[0] = 0;
        logmsg("Carte supplémentaire %s : voies %u à %u de la matrice, %s, réserve %.1f ms (%s)", x->dev, x->off + 1,
               x->off + x->ch, snd_pcm_format_name(x->fmt), 1000.0 * x->target / rate,
               low > level ? "minimum d'une carte USB, un peu après le DAC principal"
                           : "alignée sur le DAC principal");
        return;
    }
    if (strcmp(why, x->why)) {                   /* une fois par motif, pas toutes les 5 s */
        logmsg("Carte supplémentaire %s : %s ; nouvel essai toutes les 5 s", x->dev, why);
        snprintf(x->why, sizeof x->why, "%s", why);
    }
}

/* Une période (voies x->off à x->off + ch - 1 de out, nt voies) vers la carte x. late : trames jouées depuis que le DAC
 * principal a fait de la place (temps de calcul) ; ajoutées à la réserve mesurée, l'alignement n'en dépend pas */
static void xo_write(xout_t *x, const int32_t *out, unsigned nt, long period, unsigned rate, snd_pcm_uframes_t main_buf,
                     uint32_t *rng, int64_t t, long late)
{
    snd_pcm_sframes_t dl, w;
    long i, m, used;
    unsigned c;
    if (!x->pcm) {
        if (t >= x->retry_at)
            xo_open(x, rate, (snd_pcm_uframes_t)period, main_buf, t);
        if (!x->pcm)
            return;
    }
    for (i = 0; i < period; i++)
        for (c = 0; c < x->ch; c++)
            x->tmp[i * x->ch + c] = out[i * nt + x->off + c];
    if (snd_pcm_delay(x->pcm, &dl) == 0) {
        if (dl > x->target + 2 * period) {       /* bien trop d'avance (démarrage du DAC principal, à-coup) : une
                                                    période sautée d'un coup plutôt que des centaines de rattrapages */
            long e = (long)rate * EDGE_MS / 1000;
            if (e > XF_MAX)
                e = XF_MAX;
            if (e > period)
                e = period;
            x->drops++;
            x->sk.avg = (double)(dl + late - period);
            if (x->xf && !x->nxf) {              /* la suite de ce qui a été écrit, pour enchaîner sans saut */
                memcpy(x->xf, x->tmp, (size_t)e * x->ch * sizeof(int32_t));
                x->nxf = e;
            }
            return;
        }
        skew_step(&x->sk, dl + late, x->target, (long)rate / 2000, (double)period / (SKEW_AVG * rate));   /* ± 0,5 ms */
    }
    if (x->nxf) {                                /* après une période jetée : fondu enchaîné, pas de saut */
        long n = x->nxf, j;
        for (j = 0; j < n; j++) {
            double g = (double)(j + 1) / (double)(n + 1);
            for (c = 0; c < x->ch; c++) {
                double a = x->xf[j * x->ch + c];
                x->tmp[j * x->ch + c] = (int32_t)lrint(a + (x->tmp[j * x->ch + c] - a) * g);
            }
        }
        x->nxf = 0;
    }
    m = glide_run(&x->sk.g, x->res, period + 1, x->in + GL_PRE * x->ch, period, x->ch, &used);
    skew_moved(&x->sk, period - m);
    memmove(x->in, x->in + period * x->ch, (size_t)(GL_PRE + GL_POST) * x->ch * sizeof(int32_t));
    to_dac(x->res, x->obuf, m * (long)x->ch, x->fmt, rng);
    w = snd_pcm_writei(x->pcm, x->obuf, (snd_pcm_uframes_t)m);
    if (w == -EAGAIN || (w >= 0 && w < m)) {
        x->drops++;
    } else if (w == -EPIPE || w == -ESTRPIPE) {  /* la carte a manqué de son : on repart avec la réserve */
        x->xruns++;
        if (snd_pcm_prepare(x->pcm) == 0)
            xo_prime(x);
    } else if (w < 0) {
        logmsg("Carte supplémentaire %s perdue (%s) : nouvel essai toutes les 5 s", x->dev, snd_strerror((int)w));
        snprintf(x->why, sizeof x->why, "perdue");
        xo_close(x);
        x->retry_at = t + 5000;
    }
}

/* Arrêt : le son de la carte descend en 5 ms depuis sa dernière trame, puis elle se vide */
static void xo_stop(xout_t *x, unsigned rate, uint32_t *rng)
{
    long k, n = (long)rate * 5 / 1000 < (long)x->per ? (long)rate * 5 / 1000 : (long)x->per;
    unsigned c;
    if (!x->pcm)
        return;
    for (k = 0; k < (long)x->per; k++)
        for (c = 0; c < x->ch; c++)
            x->res[k * x->ch + c] = k < n ? (int32_t)lrint(x->in[(GL_PRE - 1) * x->ch + c]
                                                           * (1.0 - (double)(k + 1) / (double)(n + 1))) : 0;
    to_dac(x->res, x->obuf, (long)x->per * x->ch, x->fmt, rng);
    snd_pcm_nonblock(x->pcm, 0);
    if (snd_pcm_writei(x->pcm, x->obuf, x->per) == (snd_pcm_sframes_t)x->per)
        snd_pcm_drain(x->pcm);
    xo_close(x);
}

static int xo_json(char *b, size_t n, unsigned rate)
{
    int i, l = 0;
    for (i = 0; i < NXO && l >= 0 && l < (int)n; i++) {
        const xout_t *x = &XO[i];
        l += snprintf(b + l, n - l, "%s{\"dev\":\"%s\",\"ch\":%u,\"first\":%u,\"ok\":%d,\"fmt\":\"%s\",\"reserve_ms\":%.1f,"
                      "\"fill_ms\":%.1f,\"corr\":%lu,\"xrun\":%lu,\"drops\":%lu,\"why\":\"%s\"}", i ? "," : "", x->dev, x->ch,
                      x->off + 1, x->pcm != NULL, x->pcm ? snd_pcm_format_name(x->fmt) : "", 1000.0 * x->target / rate,
                      1000.0 * x->sk.avg / rate, x->sk.corr, x->xruns, x->drops, x->why);
    }
    return l >= 0 && l < (int)n ? l : -1;
}

/* ------------------------------------------------------------------ Relevé */

typedef struct { double pk[DSP_MAX_OUT], sum[DSP_MAX_OUT]; unsigned long clip[DSP_MAX_OUT]; } meter_t;

/* n trames de nch voies, dont on mesure les voies first à first + 1 (ou toutes si cnt = nch). */
/* scale : gain à appliquer au son mesuré (marge des faders du mixage, voir mix.h). */
static void meter(meter_t *m, const int32_t *b, long n, int nch, int first, int cnt, double scale)
{
    long i;
    int c;
    for (i = 0; i < n; i++)
        for (c = 0; c < cnt; c++) {
            double x = b[nch * i + first + c] / 2147483648.0 * scale, a = fabs(x);
            if (a > m->pk[c]) m->pk[c] = a;
            if (a >= 0.99999) m->clip[c]++;
            m->sum[c] += x * x;
        }
}

static int write_atomic(const char *path, const char *txt, size_t len)
{
    char tmp[300];
    int fd;
    ssize_t w;
    snprintf(tmp, sizeof tmp, "%s.%d.tmp", path, (int)getpid());
    unlink(tmp);
    if ((fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644)) < 0)
        return -1;
    w = write(fd, txt, len);
    if (close(fd) != 0 || w != (ssize_t)len) {
        unlink(tmp);
        return -1;
    }
    return rename(tmp, path);
}

typedef struct {
    meter_t in[NZ], out[NZ], dac;
    double busy, busy_max;                           /* temps de calcul depuis le dernier relevé, au pire d'une période (s) */
    long dacq;                                       /* trames encore dans le DAC quand les sources sont lues */
    unsigned long frames, dac_xruns, blown;          /* blown : traitements remis à zéro (valeur non finie) */
    int bitperfect;
    unsigned long held[NZ];                          /* relevés où le limiteur a retenu des crêtes */
    int own;                                         /* zone 1 : son né des traitements, sans source (sirène, traînes) */
    bandm_t bm;                                      /* niveaux par bande des égaliseurs (bandmeter.h) */
} stats_t;

/* Une page affiche-t-elle les niveaux par bande ? */
static int bands_wanted(void)
{
    struct stat st;
    long age;
    if (stat(BANDS_FILE, &st) != 0)
        return 0;
    age = (long)(time(NULL) - st.st_mtim.tv_sec);
    return age >= -1 && age <= BANDS_AGE;
}

/* Zone dont les bandes sont mesurées : la première aux traitements en service qui joue, sinon la première aux traitements
 * en service (sirène, traînes) ; -1 : aucune. */
static int bands_zone(const srcs_t *S, const outcfg_t *oc, int64_t t)
{
    int z, j, first = -1;
    for (z = 0; z < S->nz; z++) {
        int on = S->active[z] >= 0 && sounding(&S->s[S->active[z]], t);
        if (!oc->eq[z])
            continue;
        for (j = 0; j < NMX; j++)
            on |= S->mixact[z][j] >= 0 && sounding(&S->s[S->mixact[z][j]], t);
        if (on)
            return z;
        if (first < 0)
            first = z;
    }
    return first;
}

static int json_meter(char *o, size_t len, const meter_t *m, int n, unsigned long fr, int silent)
{
    size_t l = 0;
    int c, r;
    for (c = 0; c < n; c++) {
        r = snprintf(o + l, len - l, "%s[%.1f,%.1f,%lu]", c ? "," : "",
                     silent ? -120.0 : fmax(-120.0, to_db(m->pk[c])),
                     silent ? -120.0 : fmax(-120.0, to_db(sqrt(m->sum[c] / fr))), m->clip[c]);
        if (r < 0 || (l += (size_t)r) >= len)
            return -1;
    }
    return (int)l;
}

/* Plus forte réduction du limiteur d'une zone depuis le dernier relevé, dB. */
static double lim_db(const eqp_t *p) { return p->lim_gr > 0.0 ? -20.0 * log10(fmax(1.0 - p->lim_gr, 1e-6)) : 0.0; }

/* Plugin « Mixage », par zone : crêtes de A, B, C, de la sirène et des retours (filtre, délai, écho, réverbération) après
 * leur fader depuis le dernier relevé, dBFS ; null hors service. */
static void mixer_json(char *o, size_t len, const eqp_t *p, const mixz_t *m)
{
    size_t l = 1;
    int i, r;
    snprintf(o, len, "null");
    if (!mx_active(&p->mx, &p->tgt))
        return;
    o[0] = '[';
    for (i = 0; i < MX_CH + MX_FX; i++) {
        const double v = i < MX_NSRC ? m->pk[i] : p->mx.pk[MXS_CH + i];
        r = snprintf(o + l, len - l, "%s%.1f", i ? "," : "", fmin(fmax(-120.0, to_db(v)), 99.9));
        if (r < 0 || (l += (size_t)r) + 2 > len) {
            snprintf(o, len, "null");
            return;
        }
    }
    strcpy(o + l, "]");
}

static int ins_on[INS_N];                            /* instruments : ils sonnent (relevé des niveaux) */
static tb3_t tb3;                                    /* basse acid ; ici pour son relevé : elle sonne, pas en cours */
static tr8_t tr8;                                    /* boîte à rythmes ; de même */
static smp_t smp;                                    /* sampler ; de même, et sa banque */

static void write_level(srcs_t *S, stats_t *st, const dsp_t *d, const eq_t *eqg, int held, eqp_t *eqp, mixz_t *mg,
                        const outcfg_t *oc, unsigned rate,
                        const char *dac_dev,
                        snd_pcm_format_t fmt, snd_pcm_uframes_t period, snd_pcm_uframes_t buffer, int bus_ok)
{
    char buf[22000], eqs[5200], srcs[3000], zones[4600], dacl[400], in0[100], out0[100], xo[1400], bands[256];
    struct timespec ts;
    int i, z, sl = 0, zl = 0, n, nosrc = S->active[0] < 0 && S->mixact[0][0] < 0 && S->mixact[0][1] < 0;
    int stall = nosrc && !st->own, nch = d->cfg.n_out, sact = 0;
    int64_t t = now_ms();
    unsigned long fr = st->frames ? st->frames : 1;
    double lim0 = lim_db(&eqp[0]);
    const src_t *a0 = S->active[0] < 0 ? NULL : &S->s[S->active[0]];
    double dac_ms = 1000.0 * (double)st->dacq / rate;

    for (z = 0; z < NZ; z++)
        sact |= eqp[z].sir.act;
    if (eq_json(eqg, eqp[0].sir.gate, sact, held, eqs, sizeof eqs) < 0)
        strcpy(eqs, "null");
    for (i = 0; i < NSRC && sl >= 0 && sl < (int)sizeof srcs; i++) {
        src_t *s = &S->s[i];
        char zone_list[32];
        int q, zl = 0;
        for (q = 0; q < NZ; q++)
            if (s->zones & (1u << q))
                zl += snprintf(zone_list + zl, sizeof zone_list - (size_t)zl, "%s%d", zl ? "," : "", q + 1);
        zone_list[zl] = 0;
        sl += snprintf(srcs + sl, sizeof srcs - sl, "%s{\"name\":\"%s\",\"state\":\"%s\",\"zone\":%d,\"zones\":[%s],\"peak\":%.1f,"
                       "\"xrun\":%lu,\"under\":%lu,\"over\":%lu,\"shift_ppm\":%.0f,\"fill_ms\":%.1f,"
                       "\"reserve_ms\":%.1f,\"direct\":%d,\"corr\":%lu}", i ? "," : "",
                       SRC_NAME[i], !src_live(s) ? (s->playing ? "error" : "idle") : sounding(s, t) ? "sound" : "open",
                       s->zone + 1, zone_list, src_live(s) ? to_db(s->win_peak) : -140.0, s->xruns, s->under, s->over,
                       s->shift_cur == LONG_MIN ? 0.0 : s->shift_cur * 10.0, 1000.0 * s->fill_avg / rate,
                       1000.0 * s->res.cur / rate, s->on_bus, s->sk.corr);
        s->win_peak = 0.0;
    }
    if (sl < 0 || sl >= (int)sizeof srcs)
        return;
    for (z = 0; z < NZ && zl >= 0 && zl < (int)sizeof zones; z++) {
        char zi[100], zm[90];
        int act = S->active[z];
        if (json_meter(zi, sizeof zi, &st->in[z], 2, fr, act < 0 && S->mixact[z][0] < 0 && S->mixact[z][1] < 0) < 0)
            return;
        mixer_json(zm, sizeof zm, &eqp[z], &mg[z]);
        st->held[z] += lim_db(&eqp[z]) >= 0.1;
        zl += snprintf(zones + zl, sizeof zones - zl, "%s{\"zone\":%d,\"on\":%d,\"source\":\"%s\",\"pref\":\"%s\","
                       "\"volume_db\":%.1f,\"latency_ms\":%.1f,\"mix\":\"%s\",\"mix_pref\":\"%s\",\"mix2\":\"%s\","
                       "\"mix2_pref\":\"%s\",\"mix_b_on\":%d,\"mix_c_on\":%d,\"mix_a_db\":%.1f,\"mix_b_db\":%.1f,"
                       "\"mix_c_db\":%.1f,\"eq\":%d,\"lim_on\":%d,\"fx\":%d,\"dly\":%d,\"sir\":%d,\"lim\":%.1f,\"held\":%lu,"
                       "\"sat\":[%lu,%lu],\"in\":[%s],\"peak_out\":%.1f,\"mixer\":%s}", z ? "," : "", z + 1, z < S->nz,
                       act >= 0 ? SRC_NAME[act] : "", S->pref[z] >= 0 ? SRC_NAME[S->pref[z]] : "auto",
                       d->cfg.volume_db[z], act >= 0 ? dac_ms + 1000.0 * S->s[act].fill_avg / rate : 0.0,
                       S->mixact[z][0] >= 0 ? SRC_NAME[S->mixact[z][0]] : "", oc->mix[z][0] >= 0 ? SRC_NAME[oc->mix[z][0]] : "",
                       S->mixact[z][1] >= 0 ? SRC_NAME[S->mixact[z][1]] : "", oc->mix[z][1] >= 0 ? SRC_NAME[oc->mix[z][1]] : "",
                       oc->mixon[z][0], oc->mixon[z][1], oc->lvl[z][0], oc->lvl[z][1], oc->lvl[z][2], oc->eq[z], zone_lim(oc, eqg, z),
                       eqp[z].fx.eact || eqp[z].fx.ract, eqp[z].dly.act, eqp[z].sir.act, lim_db(&eqp[z]), st->held[z],
                       mg[z].sat[0] + eqp[z].sat[0] + d->zclip[z][0], mg[z].sat[1] + eqp[z].sat[1] + d->zclip[z][1], zi,
                       to_db(fmax(st->out[z].pk[0], st->out[z].pk[1])), zm);
    }
    if (zl < 0 || zl >= (int)sizeof zones || json_meter(dacl, sizeof dacl, &st->dac, nch, fr, 0) < 0
        || json_meter(in0, sizeof in0, &st->in[0], 2, fr, nosrc) < 0 || json_meter(out0, sizeof out0, &st->out[0], 2, fr, stall) < 0
        || xo_json(xo, sizeof xo, rate) < 0 || bm_json(&st->bm, bands, sizeof bands) < 0)
        return;
    clock_gettime(CLOCK_REALTIME, &ts);
    /* rate, bits, ch, stall, in, out, eq : comme AudioPiTx, pour les plugins (zone 1 ; out : après les égaliseurs,
     * le flux commun) ; zones, sources, dacl (voies du DAC) : pour la page web. Par zone, comptés depuis le démarrage
     * (un relevé manqué ne perd rien) : sat, échantillons saturés à G et à D ; held, relevés où le limiteur a agi */
    n = snprintf(buf, sizeof buf,
        "{\"t\":%.3f,\"pid\":%d,\"version\":\"" VERSION "\",\"engine\":1,\"rate\":%u,\"bits\":%d,\"ch\":2,"
        "\"stall\":%d,\"bus\":%d,\"dac\":{\"dev\":\"%s\",\"fmt\":\"%s\",\"period\":%lu,\"buffer\":%lu,\"xrun\":%lu},\"extra\":[%s],"
        "\"latency_ms\":%.1f,\"source\":\"%s\",\"shift_ppm\":%.0f,\"fill_ms\":%.1f,\"zones\":[%s],\"sources\":[%s],"
        "\"load\":[%.1f,%.1f],\"channels\":%d,\"clips\":%lu,\"bitperfect\":%d,\"blown\":%lu,\"lim\":%.1f,\"synth\":%d,\"bass33\":" TB3_JSON ",\"beat88\":" TR8_JSON ",\"sampler\":" SMP_JSON ",\"proto\":{\"synth\":%u,\"bass33\":%u,\"beat88\":%u,\"sampler\":%u},\"eq\":%s,%s,\"in\":[%s],\"out\":[%s],\"dacl\":[%s]}\n",
        ts.tv_sec + ts.tv_nsec / 1e9, (int)getpid(), rate, BUS_VALID_BITS, stall, bus_ok, dac_dev,
        snd_pcm_format_name(fmt), (unsigned long)period, (unsigned long)buffer, st->dac_xruns, xo,
        dac_ms, a0 ? SRC_NAME[S->active[0]] : "",
        a0 && a0->shift_cur != LONG_MIN ? a0->shift_cur * 10.0 : 0.0, a0 ? 1000.0 * a0->fill_avg / rate : 0.0,
        zones, srcs, 100.0 * st->busy * rate / fr, 100.0 * st->busy_max * rate / period, nch, d->clips, !stall && st->bitperfect, st->blown, lim0, ins_on[INS_SYNTH], TB3_JSON_ARGS(&tb3), TR8_JSON_ARGS(&tr8), SMP_JSON_ARGS(&smp), SYN_MAGIC, TB3_MAGIC, TR8_MAGIC, SMP_MAGIC, eqs, bands, in0, out0, dacl);
    if (n > 0 && n < (int)sizeof buf)
        write_atomic(LEVEL_FILE, buf, n);
    memset(st->in, 0, sizeof st->in);
    memset(st->out, 0, sizeof st->out);
    memset(&st->dac, 0, sizeof st->dac);
    bm_clear(&st->bm);
    for (z = 0; z < NZ; z++) {
        eqp[z].lim_gr = 0.0;
        memset(mg[z].pk, 0, sizeof mg[z].pk);
        memset(eqp[z].mx.pk, 0, sizeof eqp[z].mx.pk);
    }
    st->frames = 0;
    st->busy = st->busy_max = 0.0;
    st->bitperfect = 1;
    st->own = 0;
}

/* ------------------------------------------------------------------ Boucle */

static void usage(void)
{
    printf("audiopirx-engine " VERSION " : moteur audio d'AudioPiRx (sources -> zones -> égaliseurs -> matrice -> DAC)\n\n"
           "  -d DEV     DAC (ALSA), par exemple hw:CARD=sndrpihifiberry,DEV=0, ou audiopirx_ac3\n"
           "  -r HZ      fréquence du moteur, des sources et du DAC (48000)\n"
           "  -x TRAMES  tampon du DAC (384 : 8 ms à 48 kHz)\n"
           "  -P TRAMES  période du DAC (128)\n"
           "  -c VOIES   voies du DAC : 1 à 8 (2) ; AC-3 5.1 par S/PDIF : 6\n"
           "  -a LISTE   cartes supplémentaires « dev:voies dev:voies » (3 au plus, 8 voies en tout) : voies de la matrice\n"
           "             après celles du DAC, horloge rattrapée, latence alignée sur le DAC\n"
           "  -l NOM     carte Loopback (Loopback)\n"
           "  -t MS      réserve minimale de chaque source du Loopback (8 ; grandit seule si le son manque)\n"
           "  -V MS      réserve minimale de VBAN direct, contre la gigue du réseau (10)\n");
}

/* Nombres dénormaux (traînes des filtres et des effets qui s'éteignent) ramenés à zéro : calcul toujours à pleine
 * vitesse, sans effet audible (sous -300 dB). */
static void flush_denormals(void)
{
#if defined(__aarch64__)
    uint64_t f;
    __asm__ volatile("mrs %0, fpcr" : "=r"(f));
    f |= 1ull << 24;                                 /* FZ */
    __asm__ volatile("msr fpcr, %0" : : "r"(f));
#elif defined(__arm__) && defined(__ARM_FP)
    uint32_t f;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(f));
    f |= 1u << 24;                                   /* FZ */
    __asm__ volatile("vmsr fpscr, %0" : : "r"(f));
#elif defined(__SSE__)
    _mm_setcsr(_mm_getcsr() | 0x8040);               /* FTZ et DAZ */
#endif
}

int main(int argc, char **argv)
{
    static const snd_pcm_format_t dac_fmts[] = { SND_PCM_FORMAT_S32_LE, SND_PCM_FORMAT_S24_LE, SND_PCM_FORMAT_S16_LE };
    const char *dac_dev = "hw:CARD=sndrpihifiberry,DEV=0", *use;
    unsigned rate = 48000, nch = 2, ntot;
    const char *extra = "";
    snd_pcm_uframes_t period = 128, buffer = 384;
    double target_ms = 8.0, vban_ms = 10.0;
    snd_pcm_t *dac = NULL;
    unsigned long dac_fail = 0;
    int dac_lost = 0, dac_hw;      /* dac_hw : la carte elle-même (hw:), dont on peut attendre la place */
    int64_t t_wake = 0;
    snd_pcm_format_t dac_fmt = SND_PCM_FORMAT_S32_LE;
    srcs_t S;
    dsp_t d;
    eqp_t eqp[NZ];
    eq_t eq_cur;
    mixz_t mg[NZ];
    int afade[NZ] = { 0 };       /* source A qui part : fondue avant que la nouvelle entre */
    int ain[NZ] = { 0 };         /* source A qui vient d'arriver : gain à 0 tant que sa réserve n'est pas prête */
    double ztail[NZ][2] = { { 0 } };   /* dernière trame de chaque zone : descente en 2 ms si sa source disparaît */
    double mixk;
    dsp_cfg_t c0;
    eq_t e0;
    outcfg_t oc;
    watch_t wd = { 0 }, we = { 0 };
    sirwatch_t wsir = { 0 }, wchp = { 0 };
    syn_t syn;
    static smp_reader_t smr;                         /* sampler : son fil de lecture, seul à ouvrir ses fichiers de sons */
    double *ins[INS_N], *insbuf;                     /* instruments : leur période, commune aux zones ; leur somme */
    stats_t st;
    bus_t bus[NZ];
    int bus_ok[NZ] = { 0 }, alloc_ok = 1, opt, i, z, nz_run = 1, gate, ask, held, own;
    int32_t *zbuf[NZ], *din, *scratch, *outb, *mainb, *mbuf[NMX], *srcbuf[NSRC];
    unsigned char srcdone[NSRC] = { 0 };
    unsigned char zone_own[NZ] = { 0 };
    double *tap;                        /* plugin « Mixage » : sources A, B, C de la zone, chacune seule */
    void *dacbuf;
    uint32_t rng = 22222;
    int64_t t_poll = 0, t_level = 0, t_busy = 0, t_bands = 0, now_ns;
    int bands = 0;               /* une page affiche les niveaux par bande */
    int kick = 1, npoll, ipoll = 0;
    char why[200];

    memset(&S, 0, sizeof S);
    snprintf(S.card, sizeof S.card, "Loopback");
    while ((opt = getopt(argc, argv, "d:r:x:P:c:a:l:t:V:h")) != -1) {
        switch (opt) {
        case 'd': dac_dev = optarg; break;
        case 'r': rate = (unsigned)atoi(optarg); break;
        case 'x': buffer = (snd_pcm_uframes_t)atol(optarg); break;
        case 'P': period = (snd_pcm_uframes_t)atol(optarg); break;
        case 'c': nch = (unsigned)atoi(optarg); break;
        case 'a': extra = optarg; break;
        case 'l': snprintf(S.card, sizeof S.card, "%s", optarg); break;
        case 't': target_ms = atof(optarg); break;
        case 'V': vban_ms = atof(optarg); break;
        default: usage(); return opt == 'h' ? 0 : 2;
        }
    }
    if (rate < 8000 || rate > 384000 || period < 32 || period > 4096 || buffer < 2 * period || nch < 1 || nch > DSP_MAX_OUT
            || !(target_ms >= 1.0 && target_ms <= LOOP_MAX_MS) || !(vban_ms >= 1.0 && vban_ms <= VBAN_MAX_MS)) {
        usage();
        return 2;
    }
    if (xo_parse(extra, nch) < 0) {
        fprintf(stderr, "cartes supplémentaires « %s » : « dev:voies », 3 au plus, 8 voies en tout avec le DAC\n", extra);
        return 2;
    }
    ntot = nch;
    for (i = 0; i < NXO; i++)
        ntot += XO[i].ch;
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);
    /* systemd (Type=notify) : prêt tout de suite, même sans DAC ; puis signe de vie à chaque tour de boucle */
    sdn_init();
    sdn_send("READY=1");

    /* DAC : ouvert une fois, gardé ouvert (le silence part en continu : pas de « pop » à chaque morceau) */
    for (;;) {
        snd_pcm_uframes_t per = period, buf = buffer;
        if (snd_pcm_open(&dac, dac_dev, SND_PCM_STREAM_PLAYBACK, 0) == 0) {
            if (set_hw(dac, SND_PCM_STREAM_PLAYBACK, rate, nch, dac_fmts, 3, &dac_fmt, &per, &buf, why, sizeof why) == 0) {
                period = per;
                buffer = buf;
                break;
            }
            snd_pcm_close(dac);
        } else {
            snprintf(why, sizeof why, "introuvable (carte branchée ? overlay dans config.txt ?)");
        }
        logmsg("DAC %s : %s ; nouvel essai dans 5 s", dac_dev, why);
        for (i = 0; i < 50 && running; i++) {
            sdn_watchdog(now_ms());
            usleep(100000);
        }
        if (!running)
            return 0;
    }
    logmsg("AudioPiRx " VERSION " : DAC %s, %u Hz, %u voies, %s, période %lu, tampon %lu", dac_dev, rate, nch,
           snd_pcm_format_name(dac_fmt), (unsigned long)period, (unsigned long)buffer);
    if (NXO)
        logmsg("Matrice : %u voies (DAC %u, cartes supplémentaires %u)", ntot, nch, ntot - nch);

    for (z = 0; z < NZ; z++)
        zbuf[z] = calloc(period * 2, sizeof(int32_t));
    for (i = 0; i < NSRC; i++) {
        srcbuf[i] = calloc(period * 2, sizeof(int32_t));
        alloc_ok &= srcbuf[i] != NULL;
    }
    din = calloc(period * 2 * NZ, sizeof(int32_t));
    mbuf[0] = calloc(period * 2, sizeof(int32_t));
    mbuf[1] = calloc(period * 2, sizeof(int32_t));
    tap = calloc(period * 2 * MIX_NS, sizeof(double));
    ins[0] = calloc(period * INS_N, sizeof(double));
    for (i = 1; i < INS_N; i++)
        ins[i] = ins[0] ? ins[0] + i * period : NULL;
    syn_init(&syn, rate);
    tb3_init(&tb3, rate);
    tr8_init(&tr8, rate);
    smp_init(&smp, rate);
    outb = calloc(period * ntot, sizeof(int32_t));
    mainb = NXO ? calloc(period * nch, sizeof(int32_t)) : outb;
    scratch = calloc(period * 32, sizeof(int32_t));
    dacbuf = calloc(period * nch, sizeof(int32_t));
    dsp_cfg_default(&c0, (int)ntot);                    /* matrice : voies du DAC puis des cartes supplémentaires */
    eq_default(&e0);
    lim_simple = lim_pi2("/proc/device-tree/model");     /* Pi 2 : limiteur sans crête vraie (limiter.h) */
    if (!zbuf[NZ - 1] || !alloc_ok || !din || !mbuf[0] || !mbuf[1] || !tap || !ins[0] || !outb || !mainb
            || !scratch || !dacbuf || dsp_init(&d, rate, &c0) < 0) {
        logmsg("Mémoire insuffisante");
        return 1;
    }
    for (z = 0; z < NZ; z++) {
        eq_init(&eqp[z], rate, &e0);
        mix_init(&mg[z], rate);
        S.active[z] = S.pref[z] = -1;
        S.mixact[z][0] = S.mixact[z][1] = S.mixpref[z][0] = S.mixpref[z][1] = S.mixoff[z][0] = S.mixoff[z][1] = -1;
    }
    oc_reset(&oc, &c0);
    eq_cur = e0;
    mixk = mix_coef((long)period, rate);
    S.rate = rate;
    S.period = (long)period;
    S.edge = (long)rate * EDGE_MS / 1000;
    S.loop_min_ms = target_ms;
    S.vban_min_ms = vban_ms;
    for (i = 0; i < NSRC; i++) {
        S.s[i].zone = S.s[i].proc = -1;
        src_reserve_init(&S, i, now_ms());
    }
    S.nz = 1;
    glide_init();
    npoll = (int)dsp_clamp(rint(NSRC * 1000.0 * period / (POLL_MS * (double)rate)), 1.0, NSRC);
    ctl_init(&S);
    for (z = 0; z < NZ; z++) {
        char path[128];
        if (z == 0)
            snprintf(path, sizeof path, "%s", BUS_PATH);
        else
            snprintf(path, sizeof path, "%s-zone%d", BUS_PATH, z + 1);
        bus_ok[z] = bus_create(&bus[z], path, rate, 2) == 0;
        if (!bus_ok[z]) {
            if (z == 0)
                logmsg("Flux audio commun %s non créé : %s (plugins sans son)", path, strerror(errno));
            else
                logmsg("Flux audio de la zone %d non créé : %s", z + 1, strerror(errno));
        }
    }
    memset(&st, 0, sizeof st);
    dac_hw = snd_pcm_type(dac) == SND_PCM_TYPE_HW;
    st.dacq = (long)buffer - (dac_hw ? (long)period : 0);
    bm_init(&st.bm, rate);
    st.bitperfect = 1;
    flush_denormals();
    {   /* mémoire verrouillée : la boucle audio n'attend jamais le disque (mémoire à venir seulement sans limite). Celle à
           venir l'est page par page, à l'usage : l'anneau d'une source (2 Mio) chargé d'un bloc à son ouverture prenait
           plusieurs ms, et le DAC manquait de son */
        struct rlimit rl;
        int fut = getrlimit(RLIMIT_MEMLOCK, &rl) == 0 && rl.rlim_cur == RLIM_INFINITY;
        if (mlockall(MCL_CURRENT) != 0 || (fut && mlockall(MCL_FUTURE | MCL_ONFAULT) != 0))
            logmsg("Mémoire non verrouillée (%s) : à-coups possibles si le Pi manque de mémoire", strerror(errno));
    }
    if ((i = smp_start(&smr, &smp, SMP_DIR)) != 0)       /* sans priorité temps réel ; en échec : sampler muet, le moteur continue */
        logmsg("Sampler indisponible : son fil de lecture n'a pas pu être créé (%s)", strerror(i));

    while (running) {
        int64_t t;
        snd_pcm_sframes_t w;
        int bp = 1;
        memset(srcdone, 0, sizeof srcdone);

        if (dac_hw) {                   /* la place d'abord : les sources sont lues au dernier moment. DAC figé ou perdu :
                                           l'écriture, plus bas, le dira */
            if (snd_pcm_state(dac) == SND_PCM_STATE_RUNNING)
                snd_pcm_wait(dac, 200);
            t_busy = t_wake = bus_now_ns(CLOCK_MONOTONIC);
        }
        t = now_ms();
        sdn_watchdog(t);                /* boucle bloquée (DAC figé) : plus de signe de vie, systemd relance */

        /* Sources qui jouent : quelques-unes à chaque période, toutes en 20 ms (la charge ne tombe pas d'un coup) */
        for (i = 0; i < npoll; i++) {
            kick |= src_poll(&S, ipoll, t);
            ipoll = (ipoll + 1) % NSRC;
        }

        ask = eq_cur.sir_on ? chp_poll(&wchp, CHP_FILE) : 0;
        held = eq_cur.sir_on && wchp.flag;

        /* Toutes les 10 ms, dès qu'une source part ou s'arrête, ou pour un son 8 bits (ses réglages viennent d'être écrits,
         * juste avant la demande) : réglages, source de chaque zone */
        if (kick || ask > 0 || t - t_poll >= SET_MS) {
            int next[NZ], mnext[NZ][NMX], eq_changed = 0, j, q;
            t_poll = t;
            kick = 0;
            if (changed(&wd, DSP_LIVE, DSP_SAVED, &use)) {
                oc_reset(&oc, &c0);
                if (use)
                    read_kv(use, dsp_kv, &oc);
                oc.c.n_out = (int)ntot;
                dsp_set(&d, &oc.c);
                S.nz = oc.c.n_zones < 1 || oc.c.n_zones > NZ ? 1 : oc.c.n_zones;
                memcpy(S.pref, oc.pref, sizeof S.pref);
                for (z = 0; z < NZ; z++)                         /* B, C hors service : source libérée */
                    for (j = 0; j < NMX; j++) {
                        S.mixpref[z][j] = oc.mixon[z][j] ? oc.mix[z][j] : -1;
                        S.mixoff[z][j] = oc.mixon[z][j] ? -1 : oc.mix[z][j];
                    }
                eq_changed = 1;                                  /* égaliseurs en service par zone */
            }
            if (changed(&we, EQ_LIVE, EQ_SAVED, &use)) {
                eq_cur = e0;
                if (use)
                    read_kv(use, eq_kv, &eq_cur);
                eq_changed = 1;
            }
            if (eq_changed) {
                const int mix_zone = eq_cur.mix_zone <= oc.c.n_zones ? eq_cur.mix_zone : 0;
                for (z = 0; z < NZ; z++) {
                    eq_t e = eq_cur;
                    if (!oc.eq[z])                               /* traitements hors service dans cette zone (fondu) */
                        eq_all_off(&e);
                    e.mix_on = e.mix_on && (!mix_zone || mix_zone == z + 1);
                    e.lim_on = zone_lim(&oc, &eq_cur, z);        /* limiteur : à part, zone par zone */
                    eq_set(&eqp[z], &e);
                }
            }
            choose(&S, t, next, mnext);
            for (z = 0; z < NZ; z++)                             /* B ou C retirée en jouant : fondu de sortie d'abord */
                for (j = 0; j < NMX; j++) {
                    int m = S.mixact[z][j], y, used = 0;
                    if (m < 0 || mnext[z][j] == m || mg[z].g[j + 1] <= 0.0 || !src_live(&S.s[m]))
                        continue;
                    for (y = 0; y < NZ; y++) {
                        used |= next[y] == m;
                        for (q = 0; q < NMX; q++)
                            used |= (y != z || q != j) && mnext[y][q] == m;
                    }
                    if (!used)
                        mnext[z][j] = m;                         /* gardée jusqu'au silence (gain à 0) */
                }
            for (z = 0; z < NZ; z++) {                           /* A changée en jouant : fondu de sortie d'abord */
                int m = S.active[z], y, used = 0;
                afade[z] = 0;
                if (m < 0 || next[z] == m || mg[z].g[0] <= 0.0 || !src_live(&S.s[m]))
                    continue;
                for (y = 0; y < NZ; y++) {
                    used |= y != z && next[y] == m;
                    for (q = 0; q < NMX; q++)
                        used |= mnext[y][q] == m;
                }
                if (!used) {
                    next[z] = m;                                 /* gardée jusqu'au silence, la nouvelle entre après */
                    afade[z] = 1;
                }
            }
            for (z = 0; z < NZ; z++) {
                if (next[z] != S.active[z])
                    logmsg("Zone %d : %s", z + 1, next[z] >= 0 ? SRC_NAME[next[z]] : "aucune source");
                for (j = 0; j < NMX; j++)
                    if (mnext[z][j] != S.mixact[z][j])
                        logmsg("Zone %d, source %c : %s", z + 1, 'B' + j,
                               mnext[z][j] >= 0 ? SRC_NAME[mnext[z][j]] : "plus de source mélangée");
            }
            for (z = 0; z < NZ; z++)
                if (bus_ok[z] && S.active[z] < 0 && S.mixact[z][0] < 0 && S.mixact[z][1] < 0
                    && (next[z] >= 0 || mnext[z][0] >= 0 || mnext[z][1] >= 0))
                    bus_discontinuity(&bus[z]);
            for (i = 0; i < NSRC; i++) {                         /* zones de chaque source */
                src_t *s = &S.s[i];
                unsigned zones = 0;
                for (z = 0; z < NZ; z++)
                    if (next[z] == i || mnext[z][0] == i || mnext[z][1] == i)
                        zones |= 1u << z;
                if (zones == s->zones)
                    continue;
                if (zones && !s->zones) {
                    if (s->on_bus) {                             /* lue sans être écoutée : reprise un peu avant */
                        const uint32_t w1 = bus_wpos(s);
                        const long late = (long)(w1 - s->rpos);  /* arrivées depuis la dernière lecture : à jouer aussi */
                        s->rpos = w1;
                        src_rewind(&S, s, s->heard + late);
                    }
                    s->heard = 0;
                    s->primed = 0;
                    s->integ = 0.0;
                    s->fill_avg = (double)s->res.cur;
                } else if (!zones && s->zones) {
                    src_shift(&S, i, 0);
                }
                s->zones = zones;
                s->zone = -1;
                for (z = 0; z < NZ; z++)
                    if (zones & (1u << z)) {
                        s->zone = z;
                        break;
                    }
            }
            for (z = 0; z < NZ; z++)
                if (next[z] != S.active[z] && next[z] >= 0)
                    ain[z] = 1;
            memcpy(S.active, next, sizeof S.active);
            memcpy(S.mixact, mnext, sizeof S.mixact);
        }
        nz_run = d.pending ? (d.next.n_zones > d.cfg.n_zones ? d.next.n_zones : d.cfg.n_zones) : d.cfg.n_zones;
        if (nz_run < S.nz)
            nz_run = S.nz;

        /* Sources qu'aucune zone n'écoute : lues et jetées, pour savoir si elles ont du son */
        for (i = 0; i < NSRC; i++) {
            src_t *s = &S.s[i];
            long r;
            if (!src_live(s) || s->zones)
                continue;
            while ((r = src_read(s, scratch, period * 16)) > 0) {
                const int64_t was = s->sound_since;
                note_sound(s, scratch, r, t);
                kick |= !was && s->sound_since;              /* du son arrive : zones choisies à la période suivante */
                s->heard = s->heard + r > S.rate ? (long)S.rate : s->heard + r;
            }
            if (r < 0)
                src_close(&S, i);
        }

        gate = eq_cur.sir_on ? sir_poll(&wsir, SIR_FILE) : 0;
        now_ns = bus_now_ns(CLOCK_MONOTONIC);
        syn_poll(&syn, SYN_FILE, now_ns);
        tb3_poll(&tb3, TB3_FILE, now_ns);
        tr8_poll(&tr8, TR8_FILE, now_ns);
        smp_follow(&smr, now_ns);
        ins_on[INS_SYNTH] = syn_render(&syn, ins[INS_SYNTH], (int)period);
        ins_on[INS_BASS33] = tb3_render(&tb3, ins[INS_BASS33], (int)period);
        ins_on[INS_BEAT88] = tr8_render(&tr8, ins[INS_BEAT88], (int)period);
        ins_on[INS_SAMPLER] = smp_render(&smp, ins[INS_SAMPLER], (int)period);
        insbuf = ins_sum(ins, ins_on, (int)period);
        own = 0;
        if (t - t_bands >= BANDS_MS) {
            t_bands = t;
            bands = bands_wanted();
        }
        bm_zone(&st.bm, bands ? bands_zone(&S, &oc, t) : -1);

        /* Chaque zone : une période de sa source, égaliseurs et effets, vumètres, et son propre flux audio */
        memset(zone_own, 0, sizeof zone_own);
        eq_lim_share(eqp, nz_run);                           /* plusieurs zones traitées à 88,2 kHz ou plus : limiteurs allégés */
        for (z = 0; z < nz_run; z++) {
            const int32_t *mx[NMX];
            double tg[MIX_NS], fd[MIX_NS];
            int j, mxa;
            if (S.active[z] >= 0) {
                const int a = S.active[z];
                if (!srcdone[a]) {
                    src_take(&S, a, srcbuf[a], scratch, t);
                    srcdone[a] = 1;
                }
                memcpy(zbuf[z], srcbuf[a], period * 2 * sizeof(int32_t));
            } else
                memset(zbuf[z], 0, period * 2 * sizeof(int32_t));
            /* source A qui part, ou qui arrive sans réserve prête : gain à 0, elle entrera en fondu (10 ms). Un simple
               manque de son en jouant garde le gain (fondus de 2 ms de src_take, au bit près en dehors) */
            if (ain[z] && (S.active[z] < 0 || S.s[S.active[z]].primed)) {
                ain[z] = 0;
                if (S.active[z] >= 0 && S.s[S.active[z]].fresh)   /* elle commence : fondu de 2 ms, attaque gardée */
                    mg[z].g[0] = mix_lin(oc.lvl[z][0]);
            }
            tg[0] = afade[z] || ain[z] ? 0.0 : mix_lin(oc.lvl[z][0]);
            for (j = 0; j < NMX; j++) {                          /* page Mixage : sources B et C */
                mx[j] = NULL;
                if (S.mixact[z][j] >= 0) {
                    const int m = S.mixact[z][j];
                    if (!srcdone[m]) {
                        src_take(&S, m, srcbuf[m], scratch, t);
                        srcdone[m] = 1;
                    }
                    memcpy(mbuf[j], srcbuf[m], period * 2 * sizeof(int32_t));
                    mx[j] = mbuf[j];
                }
                tg[j + 1] = S.mixpref[z][j] == S.mixact[z][j] ? mix_lin(oc.lvl[z][j + 1]) : 0.0;   /* sinon : fondu de sortie */
            }
            mxa = mx_active(&eqp[z].mx, &eqp[z].tgt);            /* plugin « Mixage » : faders, sources seules */
            for (j = 0; j < MIX_NS; j++)
                fd[j] = mx_want(&eqp[z].tgt) ? mx_fader(&eqp[z].tgt, j) : 1.0;
            bp &= mix_run_mx(&mg[z], zbuf[z], mx[0], mx[1], (long)period, tg, (const double (*)[TONE_NB])oc.tone[z], mixk,
                             fd, mxa ? tap : NULL);
            for (j = 0; j < MIX_NS; j++)
                eqp[z].mx.in[j] = mg[z].live[j] ? tap + 2 * period * j : NULL;
            eqp[z].mx.len = (long)period;
            eqp[z].mx.pad = mg[z].pad;
            if (S.active[z] >= 0 || mx[0] || mx[1]) {
                ztail[z][0] = zbuf[z][2 * period - 2] * mg[z].pad;
                ztail[z][1] = zbuf[z][2 * period - 1] * mg[z].pad;
            } else if (ztail[z][0] != 0.0 || ztail[z][1] != 0.0) {             /* source fermée en plein son (lecteur arrêté) */
                const long e = S.edge < (long)period ? S.edge : (long)period;
                long k;
                for (k = 0; k < e; k++) {
                    const double g = 1.0 - (double)(k + 1) / (double)(e + 1);
                    zbuf[z][2 * k] = (int32_t)lrint(dsp_clamp(ztail[z][0] * g / mg[z].pad, -2147483647.0, 2147483647.0));
                    zbuf[z][2 * k + 1] = (int32_t)lrint(dsp_clamp(ztail[z][1] * g / mg[z].pad, -2147483647.0, 2147483647.0));
                }
                ztail[z][0] = ztail[z][1] = 0.0;
            }
            if (afade[z] && mg[z].g[0] <= 0.0)                   /* ancienne source éteinte : la nouvelle dès la période suivante */
                kick = 1;
            meter(&st.in[z], zbuf[z], period, 2, 0, 2, mg[z].pad);
            eqp[z].sir.gate = gate;
            eqp[z].sir.ext = oc.eq[z] ? insbuf : NULL;
            chp_sync(&eqp[z].sir, &eqp[z].tgt, rate, ask, held);
            j = eq_process(&eqp[z], zbuf[z], period);
            zone_own[z] = (unsigned char)j;
            bp &= !j;
            if (z == 0 && j && S.active[0] < 0 && S.mixact[0][0] < 0 && S.mixact[0][1] < 0)
                st.own = own = 1;                    /* sirène ou traîne, sans source : du son quand même */
            if (eqp[z].blown) {                      /* remis à zéro tout de suite ; journal mesuré si cela se répète */
                eqp[z].blown = 0;
                if (++st.blown <= 3 || !(st.blown & (st.blown - 1)))
                    logmsg("Zone %d : calcul instable (valeur non finie, %lu fois), traitements remis à zéro", z + 1, st.blown);
            }
            meter(&st.out[z], zbuf[z], period, 2, 0, 2, 1.0);
            if (z == st.bm.zone)
                bm_run(&st.bm, &eqp[z].tgt, zbuf[z], (long)period);
            for (i = 0; i < (int)period; i++) {
                din[(i * nz_run + z) * 2] = zbuf[z][2 * i];
                din[(i * nz_run + z) * 2 + 1] = zbuf[z][2 * i + 1];
            }
        }
        for (z = 0; z < NZ; z++) {
            if (!bus_ok[z])
                continue;
            if (z < nz_run && (S.active[z] >= 0 || S.mixact[z][0] >= 0 || S.mixact[z][1] >= 0 || zone_own[z])) {
                uint32_t pos = bus[z].h->wpos, left = period, done = 0;
                while (left) {
                    uint32_t n = bus_contig(&bus[z], pos), k;
                    int32_t *dst = bus_slot(&bus[z], pos);
                    if (n > left)
                        n = left;
                    for (k = 0; k < n * 2; k++)
                        dst[k] = zbuf[z][done * 2 + k] & (int32_t)0xFFFFFF00;
                    pos += n;
                    done += n;
                    left -= n;
                }
                bus_publish(&bus[z], period, bus_now_ns(CLOCK_MONOTONIC));
            } else {
                bus_heartbeat(&bus[z], BUS_STALL);
            }
        }

        /* Matrice de sortie -> DAC */
        if (!dsp_process_z(&d, din, nz_run, outb, period)) {
            int same = NXO && nz_run == 1 && nch == 2;   /* cartes supplémentaires : le DAC principal est-il intact ? */
            for (i = 0; same && i < (int)period; i++)
                same = outb[(long)i * ntot] == din[2 * i] && outb[(long)i * ntot + 1] == din[2 * i + 1];
            bp &= same;
        }
        meter(&st.dac, outb, period, ntot, 0, ntot, 1.0);
        st.frames += period;
        st.bitperfect &= bp;
        if (NXO)                                         /* voies du DAC principal */
            for (i = 0; i < (int)period; i++)
                memcpy(mainb + (long)i * nch, outb + (long)i * ntot, nch * sizeof(int32_t));
        to_dac(mainb, dacbuf, period * nch, dac_fmt, &rng);
        if (t_busy) {
            const double b = (double)(bus_now_ns(CLOCK_MONOTONIC) - t_busy) * 1e-9;
            st.busy += b;
            st.busy_max = fmax(st.busy_max, b);
        }
        w = snd_pcm_writei(dac, dacbuf, period);
        t_busy = bus_now_ns(CLOCK_MONOTONIC);
        if (w < 0) {
            st.dac_xruns++;
            /* DAC débranché (USB) ou perdu : la poignée ALSA ne revient jamais. On s'arrête en erreur, systemd relance
               le moteur, qui attend la carte (nouvel essai toutes les 5 s) puis la rouvre, même sur un autre port. */
            if (w == -ENODEV || w == -EBADFD || w == -ESHUTDOWN) {
                logmsg("DAC %s perdu (%s) : redémarrage du moteur pour le rouvrir", dac_dev, snd_strerror((int)w));
                running = 0;
                dac_lost = 1;
            } else if (snd_pcm_recover(dac, (int)w, 1) < 0) {
                if (++dac_fail == 1 || dac_fail % 100 == 0)
                    logmsg("DAC : %s (%lu fois)", snd_strerror((int)w), dac_fail);
                if (dac_fail >= 50) {   /* environ 5 s sans réussir : même remède */
                    logmsg("DAC %s : erreurs en série, redémarrage du moteur", dac_dev);
                    running = 0;
                    dac_lost = 1;
                }
                usleep(100000);
            }
        } else {
            dac_fail = 0;
        }
        for (i = 0; i < NXO; i++)                        /* cartes supplémentaires : jamais bloquantes */
            xo_write(&XO[i], outb, ntot, (long)period, rate, buffer, &rng, t,
                     dac_hw ? (long)((double)(bus_now_ns(CLOCK_MONOTONIC) - t_wake) * 1e-9 * rate) : 0);

        if (t - t_level >= 50) {
            t_level = t;
            write_level(&S, &st, &d, &eq_cur, held, eqp, mg, &oc, rate, dac_dev, dac_fmt, period, buffer, bus_ok[0]);
        }
    }

    logmsg(dac_lost ? "Arrêt : DAC perdu" : "Arrêt");
    for (i = 0; i < NSRC; i++) {
        src_close(&S, i);
        if (S.s[i].proc >= 0)
            close(S.s[i].proc);
        bus_unmap(&S.s[i].br);
    }
    for (i = 0; i < NZ; i++)
        if (bus_ok[i])
            bus_close(&bus[i]);
    unlink(LEVEL_FILE);
    if (!dac_lost) {            /* arrêt demandé : le son descend en 5 ms depuis la dernière trame, puis le DAC se vide */
        long k, n = (long)rate * 5 / 1000 < (long)period ? (long)rate * 5 / 1000 : (long)period;
        int32_t lastf[DSP_MAX_OUT];
        int ch;
        for (ch = 0; ch < (int)nch; ch++)
            lastf[ch] = mainb[((long)period - 1) * nch + ch];
        for (k = 0; k < (long)period; k++)
            for (ch = 0; ch < (int)nch; ch++)
                mainb[k * nch + ch] = k < n ? (int32_t)lrint(lastf[ch] * (1.0 - (double)(k + 1) / (double)(n + 1))) : 0;
        to_dac(mainb, dacbuf, period * nch, dac_fmt, &rng);
        if (snd_pcm_writei(dac, dacbuf, period) == (snd_pcm_sframes_t)period)
            snd_pcm_drain(dac);
    }
    for (i = 0; i < NXO; i++) {
        if (dac_lost)
            xo_close(&XO[i]);
        else
            xo_stop(&XO[i], rate, &rng);
    }
    snd_pcm_drop(dac);
    snd_pcm_close(dac);
    smp_end(&smr);
    dsp_free(&d);
    for (z = 0; z < NZ; z++) {                 /* tout est rendu : les essais sous AddressSanitizer voient les fuites */
        eq_free(&eqp[z]);
        free(zbuf[z]);
    }
    for (i = 0; i < NSRC; i++)
        free(srcbuf[i]);
    for (i = 0; i < NXO; i++) {
        free(XO[i].in);
        free(XO[i].res);
        free(XO[i].xf);
        free(XO[i].obuf);
    }
    if (mainb != outb)
        free(mainb);
    free(outb);
    free(din);
    free(mbuf[0]);
    free(mbuf[1]);
    free(tap);
    free(ins[0]);
    free(scratch);
    free(dacbuf);
    return dac_lost ? 1 : 0;   /* 1 : systemd relance le moteur */
}
