/*
 * audiopirx-vban : source VBAN d'AudioPiRx (reçoit un émetteur AudioPiTx, Voicemeeter ou tout émetteur VBAN).
 *
 *   VBAN direct (flux à la fréquence du moteur, RX_RATE) : VBAN/UDP -> anneau partagé -> moteur audio
 *   sinon :          VBAN/UDP -> réserve anti-gigue -> pcm ALSA (Loopback, conversion) -> moteur
 *
 * - VBAN direct, la latence la plus courte : chaque paquet reçu est déposé aussitôt dans un anneau en mémoire
 *   partagée (/run/audiopirx-vban/audio, même format que le flux commun, audiobus.h) ; le moteur le lit lui-même,
 *   tient la réserve contre la gigue (VBAN_LATENCY, adaptative) et rattrape l'écart d'horloge. Pas de tampon ALSA,
 *   pas de sous-voie du Loopback.
 *
 * - Reçoit jusqu'à trois flux indépendants sur le même port, chacun avec son nom et son filtre d'émetteur. Les trois
 *   sont directs à RX_RATE ; à toute autre fréquence, chacun a sa propre réserve et son chemin ALSA de conversion.
 * - PCM 16, 24 ou 32 bits entiers, ou 32 bits flottants ; mono (copié sur les deux voies) ou stéréo (voies 1 et 2
 *   au-delà) ; toutes les fréquences VBAN (ALSA convertit à celle du moteur).
 * - Sinon (autre fréquence), réserve de VBAN_LATENCY ms contre la gigue du réseau. L'émetteur et le DAC n'ont pas la même
 *   horloge : la réserve est tenue en retirant ou en doublant de temps en temps une trame (au plus une toutes les
 *   10 ms, inaudible sur la musique ; un rééchantillonneur fin est prévu, voir la feuille de route).
 * - Le pcm n'est ouvert que pendant la réception : sans paquet depuis 1 s, il est fermé et le moteur sait que la
 *   source s'est tue (une autre source peut prendre la main).
 * - Publie son état dans /run/audiopirx-vban/status.json (émetteur, format, paquets, pertes, réserve).
 *
 * Compilation : gcc -O2 -Wall -pthread -o audiopirx-vban vban/audiopirx_vban.c -lasound -lm  (inclut engine/audiobus.h)
 */
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../engine/audiobus.h"
#include "../engine/sdnotify.h"

#define VERSION      "0.1.3"
#define VBAN_HEADER  28
#define RING         (1u << 16)                  /* trames : 1,4 s à 48 kHz, 0,7 s à 96 kHz */
#define STATUS_FILE  "/run/audiopirx-vban/status.json"
#define STATUS2_FILE "/run/audiopirx-vban/status2.json"
#define STATUS3_FILE "/run/audiopirx-vban/status3.json"
#define DIRECT_BUS   "/run/audiopirx-vban/audio"
#define DIRECT_BUS2  "/run/audiopirx-vban/audio2"
#define DIRECT_BUS3  "/run/audiopirx-vban/audio3"
#define VBAN_FLOWS   3
#define OUT_US       16000                       /* µs : tampon vers le Loopback, 4 pas de son horloge (4 ms, noyau à
                                                    250 Hz) ; mesuré : 60 manques par seconde à 7,5 ms, 26 à 12, 0 à 16 */

static const unsigned SR_LIST[21] = {
    6000, 12000, 24000, 48000, 96000, 192000, 384000,
    8000, 16000, 32000, 64000, 128000, 256000, 512000,
    11025, 22050, 44100, 88200, 176400, 352800, 705600
};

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

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Anneau à un écrivain (réseau) et un lecteur (ALSA), trames stéréo int32 */
static int32_t ring[RING * 2];
static atomic_uint r_head, r_tail;               /* head : écrit par le réseau ; tail : lu par la sortie */
static atomic_uint fmt_gen;                      /* change à chaque nouveau format (fréquence) */
static atomic_uint cur_rate;
static atomic_llong last_pkt_ms;
static atomic_ulong n_pk, n_lost, n_over, n_under, n_corr, n_bad;
static char sender[64] = "", stream_seen[17] = "", fmt_txt[16] = "";
static pthread_mutex_t info_lock = PTHREAD_MUTEX_INITIALIZER;
/* VBAN direct : anneau partagé écrit par le seul fil réseau (paquets et signes de vie) */
static bus_t dbus[VBAN_FLOWS];
static int dbus_ok[VBAN_FLOWS];
static unsigned rx_rate;                         /* fréquence du moteur (-r) ; 0 : jamais direct */
static atomic_int direct;                        /* le flux reçu est à rx_rate : il part par l'anneau */
typedef struct {
    atomic_uint rate;
    atomic_llong last_pkt_ms;
    atomic_uint head, tail;
    atomic_ulong pk, lost, bad, over, under, corrections;
    atomic_int alsa_active, alsa_error;
    int32_t ring[RING * 2];
    uint32_t last_nu;
    int have_nu;
    char sender[64], stream_seen[17], fmt_txt[16];
} extra_flow_t;
static extra_flow_t extra_flow[VBAN_FLOWS - 1];

static unsigned ring_fill(void) { return atomic_load(&r_head) - atomic_load(&r_tail); }

static int32_t sample(const uint8_t *p, int dt)
{
    switch (dt) {
    case 1: return (int32_t)((uint32_t)(p[0] | p[1] << 8) << 16);
    case 2: return (int32_t)((uint32_t)(p[0] << 8 | p[1] << 16 | (uint32_t)p[2] << 24));
    case 3: return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
    default: {
        float f;
        double v;
        uint32_t u = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        memcpy(&f, &u, 4);
        v = f * 2147483648.0;
        return v >= 2147483647.0 ? INT32_MAX : v <= -2147483648.0 ? INT32_MIN : (int32_t)lrint(v);
    }
    }
}

typedef struct {
    int port, enabled[VBAN_FLOWS];
    const char *stream[VBAN_FLOWS], *from[VBAN_FLOWS];
    unsigned latency_ms;
    const char *pcm, *bus;
} opts_t;

static void *net_thread(void *arg)
{
    const opts_t *o = arg;
    static const int BPS[5] = { 0, 2, 3, 4, 4 };         /* octets par échantillon selon le type VBAN */
    struct sockaddr_in a = { 0 }, from;
    struct in_addr want[VBAN_FLOWS];
    uint8_t pkt[2048];
    uint32_t last_nu[VBAN_FLOWS] = { 0 };
    int have_nu[VBAN_FLOWS] = { 0 }, filt[VBAN_FLOWS] = { 0 };
    unsigned rate_cur = 0;
    int sock, rb = 1 << 20;
    int64_t last_hb = 0;
    struct timeval tv = { 0, 100000 };
    int fi;

    for (fi = 0; fi < VBAN_FLOWS; fi++)
        if (o->from[fi] && *o->from[fi]) {
            if (inet_pton(AF_INET, o->from[fi], &want[fi]) == 1)
                filt[fi] = 1;
            else
                logmsg("VBAN%d_FROM « %s » : adresse IPv4 attendue, filtre ignoré", fi + 1, o->from[fi]);
        }
    if ((sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) < 0) {
        logmsg("socket : %s", strerror(errno));
        running = 0;
        return NULL;
    }
    setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &rb, sizeof rb);
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)o->port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&a, sizeof a) < 0) {
        logmsg("Port UDP %d : %s", o->port, strerror(errno));
        running = 0;
        close(sock);
        return NULL;
    }
    for (fi = 0; fi < VBAN_FLOWS; fi++)
        if (o->enabled[fi])
            logmsg("Écoute VBAN %d sur le port %d, flux « %s »%s%s", fi + 1, o->port,
                   *o->stream[fi] ? o->stream[fi] : "(le premier)",
                   filt[fi] ? " depuis " : "", filt[fi] ? o->from[fi] : "");

    while (running) {
        socklen_t fl = sizeof from;
        ssize_t n = recvfrom(sock, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &fl);
        char name[17];
        unsigned sr, nbs, nbc, dt, rate, i, need, room;
        uint32_t nu, head;
        fi = -1;
        int reserved = 0;
        int64_t tn = now_ms();

        if (tn - last_hb >= 200) {                      /* signe de vie : chaque moteur sait si son flux direct vit */
            for (i = 0; i < VBAN_FLOWS; i++)
                if (dbus_ok[i]) {
                    int live = i == 0 ? atomic_load(&direct) && tn - atomic_load(&last_pkt_ms) <= 1000
                                      : atomic_load(&extra_flow[i - 1].rate) == rx_rate
                                            && tn - atomic_load(&extra_flow[i - 1].last_pkt_ms) <= 1000;
                    bus_heartbeat(&dbus[i], live ? BUS_RUNNING : BUS_STALL);
                }
            last_hb = tn;
        }

        if (n < VBAN_HEADER || memcmp(pkt, "VBAN", 4) != 0)
            continue;
        if ((pkt[4] & 0xE0) != 0)                        /* pas de l'audio (texte, service…) */
            continue;
        memcpy(name, pkt + 8, 16);
        name[16] = 0;
        for (i = 1; i < VBAN_FLOWS; i++) {
            if (o->enabled[i] && *o->stream[i] && strcasecmp(name, o->stream[i]) == 0) {
                reserved = 1;
                if (!filt[i] || from.sin_addr.s_addr == want[i].s_addr)
                    fi = (int)i;
                break;
            }
        }
        if (fi < 0 && !reserved && o->enabled[0] && (!filt[0] || from.sin_addr.s_addr == want[0].s_addr)
                && (*o->stream[0] ? strcasecmp(name, o->stream[0]) == 0
                                  : (!*stream_seen || strcmp(name, stream_seen) == 0)))
            fi = 0;
        if (fi < 0)
            continue;
        sr = pkt[4] & 0x1F;
        nbs = pkt[5] + 1u;
        nbc = pkt[6] + 1u;
        dt = pkt[7] & 0x07;
        if (sr >= 21 || dt < 1 || dt > 4 || (pkt[7] & 0xF0) != 0
                || (size_t)n < VBAN_HEADER + (size_t)nbs * nbc * BPS[dt]) {
            if (fi == 0)
                atomic_fetch_add(&n_bad, 1);
            else
                atomic_fetch_add(&extra_flow[fi - 1].bad, 1);
            continue;
        }
        rate = SR_LIST[sr];
        nu = (uint32_t)pkt[24] | (uint32_t)pkt[25] << 8 | (uint32_t)pkt[26] << 16 | (uint32_t)pkt[27] << 24;
        if (fi == 0) {
            if (have_nu[fi] && nu != last_nu[fi] + 1) {
                uint32_t gap = nu - last_nu[fi] - 1;
                if (gap < 1000)
                    atomic_fetch_add(&n_lost, gap);
            }
        } else {
            extra_flow_t *f = &extra_flow[fi - 1];
            if (f->have_nu && nu != f->last_nu + 1) {
                uint32_t gap = nu - f->last_nu - 1;
                if (gap < 1000)
                    atomic_fetch_add(&f->lost, gap);
            }
        }
        last_nu[fi] = nu;
        have_nu[fi] = 1;
        if (fi > 0) {
            extra_flow[fi - 1].last_nu = nu;
            extra_flow[fi - 1].have_nu = 1;
        }

        pthread_mutex_lock(&info_lock);
        if (fi == 0) {
            inet_ntop(AF_INET, &from.sin_addr, sender, sizeof sender);
            snprintf(stream_seen, sizeof stream_seen, "%s", name);
            snprintf(fmt_txt, sizeof fmt_txt, "%s %u ch", dt == 1 ? "16I" : dt == 2 ? "24I" : dt == 3 ? "32I" : "32F", nbc);
        } else {
            extra_flow_t *f = &extra_flow[fi - 1];
            inet_ntop(AF_INET, &from.sin_addr, f->sender, sizeof f->sender);
            snprintf(f->stream_seen, sizeof f->stream_seen, "%s", name);
            snprintf(f->fmt_txt, sizeof f->fmt_txt, "%s %u ch", dt == 1 ? "16I" : dt == 2 ? "24I" : dt == 3 ? "32I" : "32F", nbc);
        }
        pthread_mutex_unlock(&info_lock);

        if (fi == 0) {
            if (rate != rate_cur) {                      /* nouveau format : la sortie rouvre le pcm */
                rate_cur = rate;
                atomic_store(&direct, dbus_ok[0] && rate == rx_rate);
                atomic_store(&cur_rate, rate);
                atomic_store(&r_head, atomic_load(&r_tail));
                atomic_fetch_add(&fmt_gen, 1);
                logmsg("Flux « %s » de %s : %u Hz, %s, %s", name, sender, rate, fmt_txt,
                       atomic_load(&direct) ? "direct vers le moteur" : "par le Loopback (conversion de fréquence)");
            }
        } else {
            atomic_store(&extra_flow[fi - 1].rate, rate);
            atomic_store(&extra_flow[fi - 1].last_pkt_ms, tn);
        }
        need = (unsigned)BPS[dt] * nbc;
        if (fi > 0) {
            extra_flow_t *f = &extra_flow[fi - 1];
            if (rate == rx_rate && dbus_ok[fi]) {        /* fréquence identique : chemin direct, sans ALSA */
                bus_t *b = &dbus[fi];
                uint32_t pos = b->h->wpos;
                for (i = 0; i < nbs; i++) {
                    const uint8_t *p = pkt + VBAN_HEADER + (size_t)i * need;
                    int32_t *dst = bus_slot(b, pos + i);
                    dst[0] = sample(p, (int)dt);
                    dst[1] = nbc > 1 ? sample(p + BPS[dt], (int)dt) : dst[0];
                }
                bus_publish(b, nbs, bus_now_ns(CLOCK_MONOTONIC));
            } else {                                     /* autre fréquence : anneau indépendant vers ALSA */
                head = atomic_load(&f->head);
                room = RING - (head - atomic_load(&f->tail));
                if (room < nbs) {
                    atomic_fetch_add(&f->over, 1);
                    continue;
                }
                for (i = 0; i < nbs; i++) {
                    const uint8_t *p = pkt + VBAN_HEADER + (size_t)i * need;
                    int32_t *dst = f->ring + 2 * ((head + i) & (RING - 1));
                    dst[0] = sample(p, (int)dt);
                    dst[1] = nbc > 1 ? sample(p + BPS[dt], (int)dt) : dst[0];
                }
                atomic_store(&f->head, head + nbs);
            }
            atomic_fetch_add(&f->pk, 1);
            continue;
        }
        if (atomic_load(&direct)) {                      /* aussitôt dans l'anneau partagé, sans réserve ici */
            uint32_t pos = dbus[0].h->wpos;
            for (i = 0; i < nbs; i++) {
                const uint8_t *p = pkt + VBAN_HEADER + (size_t)i * need;
                int32_t *dst = bus_slot(&dbus[0], pos + i);
                dst[0] = sample(p, (int)dt);
                dst[1] = nbc > 1 ? sample(p + BPS[dt], (int)dt) : dst[0];
            }
            atomic_store(&last_pkt_ms, tn);
            bus_publish(&dbus[0], nbs, bus_now_ns(CLOCK_MONOTONIC));
            last_hb = tn;
            atomic_fetch_add(&n_pk, 1);
            continue;
        }
        head = atomic_load(&r_head);
        room = RING - (head - atomic_load(&r_tail));
        if (room < nbs) {
            atomic_fetch_add(&n_over, 1);
            continue;
        }
        for (i = 0; i < nbs; i++) {
            const uint8_t *p = pkt + VBAN_HEADER + (size_t)i * need;
            int32_t *dst = ring + 2 * ((head + i) & (RING - 1));
            dst[0] = sample(p, (int)dt);
            dst[1] = nbc > 1 ? sample(p + BPS[dt], (int)dt) : dst[0];
        }
        atomic_store(&r_head, head + nbs);
        atomic_store(&last_pkt_ms, now_ms());
        atomic_fetch_add(&n_pk, 1);
    }
    close(sock);
    return NULL;
}

static snd_pcm_t *out_open(const char *dev, unsigned rate, snd_pcm_uframes_t *period)
{
    snd_pcm_t *p;
    int e;
    if ((e = snd_pcm_open(&p, dev, SND_PCM_STREAM_PLAYBACK, 0)) < 0) {
        logmsg("pcm %s : %s", dev, snd_strerror(e));
        return NULL;
    }
    if ((e = snd_pcm_set_params(p, SND_PCM_FORMAT_S32_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, rate, 1, OUT_US)) < 0) {
        logmsg("pcm %s, %u Hz : %s", dev, rate, snd_strerror(e));
        snd_pcm_close(p);
        return NULL;
    }
    {
        snd_pcm_uframes_t buf, per;
        if (snd_pcm_get_params(p, &buf, &per) == 0)
            *period = per;
    }
    return p;
}

typedef struct {
    const opts_t *opts;
    int index;
} extra_worker_arg_t;

static void *extra_output_thread(void *arg)
{
    const extra_worker_arg_t *a = arg;
    const opts_t *o = a->opts;
    const int index = a->index;
    extra_flow_t *f = &extra_flow[index - 1];
    const char *dev = index == 1 ? "audiopirx_vban2" : "audiopirx_vban3";
    snd_pcm_t *pcm = NULL;
    snd_pcm_uframes_t period = 256;
    unsigned rate = 0, target = 0;
    int primed = 0;
    int64_t retry_at = 0, t_corr = 0;
    double avg = 0.0;
    int32_t buf[2 * 4096];

    while (running) {
        const int64_t t = now_ms();
        const unsigned stream_rate = atomic_load(&f->rate);
        const int64_t last = atomic_load(&f->last_pkt_ms);
        const int direct = dbus_ok[index] && stream_rate == rx_rate;

        if (!o->enabled[index] || !stream_rate || !last || t - last > 1000 || direct) {
            if (pcm) {
                snd_pcm_close(pcm);
                pcm = NULL;
            }
            atomic_store(&f->alsa_active, 0);
            atomic_store(&f->alsa_error, 0);
            atomic_store(&f->tail, atomic_load(&f->head));
            usleep(10000);
            continue;
        }
        if (!pcm || rate != stream_rate) {
            if (pcm) {
                snd_pcm_close(pcm);
                atomic_store(&f->tail, atomic_load(&f->head));
            }
            pcm = NULL;
            rate = stream_rate;
            if (t < retry_at) {
                usleep(10000);
                continue;
            }
            period = rate / 400 ? rate / 400 : 128;
            if (!(pcm = out_open(dev, rate, &period))) {
                atomic_store(&f->alsa_active, 0);
                atomic_store(&f->alsa_error, 1);
                retry_at = t + 1000;
                usleep(10000);
                continue;
            }
            if (period > 4096)
                period = 4096;
            target = o->latency_ms * rate / 1000;
            if (target >= RING)
                target = RING / 2;
            primed = 0;
            avg = target;
            atomic_store(&f->alsa_active, 1);
            atomic_store(&f->alsa_error, 0);
            logmsg("VBAN %d : %u Hz, conversion ALSA vers RX_RATE=%u", index + 1, rate, rx_rate);
        }
        {
            const unsigned fill = atomic_load(&f->head) - atomic_load(&f->tail);
            if (!primed) {
                if (fill < target) {
                    usleep(2000);
                    continue;
                }
                primed = 1;
            }
            {
                const unsigned tail = atomic_load(&f->tail);
                const unsigned want = (unsigned)period;
                unsigned take, i;
                snd_pcm_sframes_t w;
                int corr = 0;
                avg += (fill - avg) * 0.01;
                if (t - t_corr >= 10) {
                    if (avg > target * 1.25 && fill > want + 1) corr = 1;
                    else if (avg < target * 0.75) corr = -1;
                    if (corr) {
                        t_corr = t;
                        atomic_fetch_add(&f->corrections, 1);
                    }
                }
                take = want + (corr > 0) - (corr < 0);
                if (fill < take) {
                    memset(buf, 0, want * 2 * sizeof(int32_t));
                    atomic_fetch_add(&f->under, 1);
                    primed = 0;
                    take = 0;
                } else {
                    for (i = 0; i < want; i++) {
                        const unsigned src = corr >= 0 ? i + (corr > 0 && i >= want / 2)
                                                       : (i > want / 2 ? i - 1 : i);
                        const int32_t *s = f->ring + 2 * ((tail + src) & (RING - 1));
                        buf[2 * i] = s[0];
                        buf[2 * i + 1] = s[1];
                    }
                    atomic_store(&f->tail, tail + take);
                }
                w = snd_pcm_writei(pcm, buf, want);
                if (w == -EPIPE)
                    atomic_fetch_add(&f->under, 1);
                if (w < 0 && snd_pcm_recover(pcm, (int)w, 1) < 0) {
                    logmsg("pcm %s : %s", dev, snd_strerror((int)w));
                    snd_pcm_close(pcm);
                    pcm = NULL;
                    atomic_store(&f->alsa_active, 0);
                    atomic_store(&f->alsa_error, 1);
                    retry_at = t + 1000;
                }
            }
        }
    }
    if (pcm)
        snd_pcm_close(pcm);
    atomic_store(&f->alsa_active, 0);
    return NULL;
}

static int write_atomic(const char *path, const char *txt, size_t len)
{
    char tmp[300];
    FILE *f;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (!(f = fopen(tmp, "w")))
        return -1;
    fwrite(txt, 1, len, f);
    if (fclose(f) != 0)
        return -1;
    return rename(tmp, path);
}

/* Nom de flux dans du JSON : guillemet, barre oblique inverse et caractère de contrôle remplacés ; reçu du réseau (net),
 * tout ce qui n'est pas ASCII aussi (codage inconnu : un « é » de Windows rendait tout l'état illisible). */
static const char *json_name(char *o, size_t len, const char *s, int net)
{
    size_t i;
    for (i = 0; s[i] && i + 1 < len; i++) {
        const unsigned char c = (unsigned char)s[i];
        o[i] = c < 0x20 || c == '"' || c == '\\' || c == 0x7F || (net && c > 0x7F) ? '?' : s[i];
    }
    o[i] = 0;
    return o;
}

static void write_status(const opts_t *o, const char *state, unsigned latency_frames)
{
    char buf[1024], want[17], seen[17];
    struct timespec ts;
    unsigned rate = atomic_load(&cur_rate);
    int n;
    clock_gettime(CLOCK_REALTIME, &ts);
    pthread_mutex_lock(&info_lock);
    n = snprintf(buf, sizeof buf,
        "{\"t\":%.3f,\"pid\":%d,\"version\":\"" VERSION "\",\"state\":\"%s\",\"port\":%d,\"stream\":\"%s\","
        "\"sender\":\"%s\",\"seen\":\"%s\",\"format\":\"%s\",\"rate\":%u,\"fill_ms\":%.1f,\"target_ms\":%u,"
        "\"pk\":%lu,\"lost\":%lu,\"over\":%lu,\"under\":%lu,\"corrections\":%lu,\"bad\":%lu,\"mode\":\"%s\"}\n",
        ts.tv_sec + ts.tv_nsec / 1e9, (int)getpid(), state, o->port, json_name(want, sizeof want, o->stream[0], 0), sender,
        json_name(seen, sizeof seen, stream_seen, 1), fmt_txt, rate,
        rate ? 1000.0 * ring_fill() / rate : 0.0, o->latency_ms, atomic_load(&n_pk), atomic_load(&n_lost),
        atomic_load(&n_over), atomic_load(&n_under), atomic_load(&n_corr), atomic_load(&n_bad),
        atomic_load(&direct) ? "direct" : "alsa");
    pthread_mutex_unlock(&info_lock);
    (void)latency_frames;
    if (n > 0 && n < (int)sizeof buf)
        write_atomic(STATUS_FILE, buf, n);
}

static void write_extra_status(const opts_t *o, int i)
{
    const char *path = i == 1 ? STATUS2_FILE : STATUS3_FILE;
    extra_flow_t *f = &extra_flow[i - 1];
    char buf[512], want[17], seen[17], sender_copy[64], fmt_copy[16];
    struct timespec ts;
    const int64_t last = atomic_load(&f->last_pkt_ms);
    const unsigned rate = atomic_load(&f->rate);
    const int compatible = dbus_ok[i] && rate == rx_rate;
    const int alsa_active = atomic_load(&f->alsa_active);
    const int alsa_error = atomic_load(&f->alsa_error);
    const char *mode = compatible ? "direct" : rate ? "alsa" : "";
    const char *state = !o->enabled[i] ? "arrêtée" : last && now_ms() - last <= 1000
                            ? compatible ? "direct" : alsa_active ? "conversion" : alsa_error ? "erreur" : "attente"
                            : "attente";
    int n;
    clock_gettime(CLOCK_REALTIME, &ts);
    pthread_mutex_lock(&info_lock);
    snprintf(sender_copy, sizeof sender_copy, "%s", f->sender);
    snprintf(fmt_copy, sizeof fmt_copy, "%s", f->fmt_txt);
    n = snprintf(buf, sizeof buf,
        "{\"t\":%.3f,\"pid\":%d,\"version\":\"" VERSION "\",\"enabled\":%d,\"state\":\"%s\",\"port\":%d,"
        "\"stream\":\"%s\",\"sender\":\"%s\",\"seen\":\"%s\",\"format\":\"%s\",\"rate\":%u,"
        "\"pk\":%lu,\"lost\":%lu,\"bad\":%lu,\"over\":%lu,\"under\":%lu,"
        "\"corrections\":%lu,\"mode\":\"%s\"}\n",
        ts.tv_sec + ts.tv_nsec / 1e9, (int)getpid(), o->enabled[i], state, o->port,
        json_name(want, sizeof want, o->stream[i], 0), sender_copy,
        json_name(seen, sizeof seen, f->stream_seen, 1), fmt_copy, rate,
        atomic_load(&f->pk), atomic_load(&f->lost), atomic_load(&f->bad), atomic_load(&f->over),
        atomic_load(&f->under), atomic_load(&f->corrections), mode);
    pthread_mutex_unlock(&info_lock);
    if (n > 0 && n < (int)sizeof buf)
        write_atomic(path, buf, (size_t)n);
}

static void usage(void)
{
    printf("audiopirx-vban " VERSION " : source VBAN d'AudioPiRx\n\n"
           "  -p PORT    port UDP (6980)\n"
           "  -s NOM     nom du flux 1, 16 caractères max (vide : le premier reçu)\n"
           "  -s NOM     répéter pour configurer les flux 2 et 3\n"
           "  -f IP      filtre IPv4 du flux 1 ; répéter pour les flux 2 et 3\n"
           "  -e 0|1     flux 1 en marche ; -E et -g pour les flux 2 et 3\n"
           "  -l MS      réserve contre la gigue du réseau, flux passant par le Loopback (10)\n"
           "  -r HZ      fréquence du moteur (RX_RATE) : flux à cette fréquence direct, autres via ALSA (0 : jamais direct)\n"
           "  -B FICHIER anneau partagé de VBAN direct (" DIRECT_BUS ")\n"
           "  -D PCM     sortie ALSA (audiopirx_vban)\n");
}

int main(int argc, char **argv)
{
    opts_t o = { .port = 6980, .enabled = { 1, 0, 0 }, .stream = { "", "", "" }, .from = { "", "", "" },
                 .latency_ms = 10, .pcm = "audiopirx_vban", .bus = DIRECT_BUS };
    pthread_t th, extra_th[VBAN_FLOWS - 1];
    extra_worker_arg_t extra_args[VBAN_FLOWS - 1];
    snd_pcm_t *pcm = NULL;
    snd_pcm_uframes_t period = 256;
    unsigned gen = 0, rate = 0, target = 0;
    int opt, primed = 0, stream_arg = 0, from_arg = 0, i, extra_started = 0;
    int64_t t_status = 0, t_corr = 0;
    double avg = 0.0;
    static int32_t buf[2 * 4096];

    while ((opt = getopt(argc, argv, "p:s:f:l:r:B:D:e:E:g:h")) != -1) {
        switch (opt) {
        case 'p': o.port = atoi(optarg); break;
        case 's':
            if (stream_arg >= VBAN_FLOWS) { usage(); return 2; }
            o.stream[stream_arg++] = optarg;
            break;
        case 'f':
            if (from_arg >= VBAN_FLOWS) { usage(); return 2; }
            o.from[from_arg++] = optarg;
            break;
        case 'l': o.latency_ms = (unsigned)atoi(optarg); break;
        case 'r': rx_rate = (unsigned)atoi(optarg); break;
        case 'B': o.bus = optarg; break;
        case 'D': o.pcm = optarg; break;
        case 'e': o.enabled[0] = atoi(optarg) != 0; break;
        case 'E': o.enabled[1] = atoi(optarg) != 0; break;
        case 'g': o.enabled[2] = atoi(optarg) != 0; break;
        default: usage(); return opt == 'h' ? 0 : 2;
        }
    }
    if (o.port < 1 || o.port > 65535 || o.latency_ms < 2 || o.latency_ms > 500 || rx_rate > 384000) {
        usage();
        return 2;
    }
    for (i = 0; i < VBAN_FLOWS; i++) {
        int j;
        if (strlen(o.stream[i]) > 16 || (o.enabled[i] && i > 0 && !*o.stream[i])) {
            usage();
            return 2;
        }
        for (j = 0; o.enabled[i] && j < i; j++)
            if (o.enabled[j] && strcasecmp(o.stream[i], o.stream[j]) == 0) {
                logmsg("Noms de flux VBAN identiques : « %s »", o.stream[i]);
                return 2;
            }
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    {
        char extra_bus[2][300];
        const char *paths[VBAN_FLOWS] = { o.bus, DIRECT_BUS2, DIRECT_BUS3 };
        if (strcmp(o.bus, DIRECT_BUS) != 0) {
            snprintf(extra_bus[0], sizeof extra_bus[0], "%s2", o.bus);
            snprintf(extra_bus[1], sizeof extra_bus[1], "%s3", o.bus);
            paths[1] = extra_bus[0];
            paths[2] = extra_bus[1];
        }
    if (rx_rate) {
            for (i = 0; i < VBAN_FLOWS; i++) {
                dbus_ok[i] = bus_create(&dbus[i], paths[i], rx_rate, 2) == 0;
                if (!dbus_ok[i] && i == 0)
                    logmsg("Anneau %s non créé (%s) : VBAN passe par le Loopback", paths[i], strerror(errno));
                else if (!dbus_ok[i] && o.enabled[i])
                    logmsg("Anneau %s non créé (%s) : VBAN %d indisponible", paths[i], strerror(errno), i + 1);
            }
        }
    }
    if (pthread_create(&th, NULL, net_thread, &o) != 0)
        return 1;
    for (i = 1; i < VBAN_FLOWS; i++) {
        extra_args[i - 1] = (extra_worker_arg_t){ .opts = &o, .index = i };
        if (pthread_create(&extra_th[i - 1], NULL, extra_output_thread, &extra_args[i - 1]) != 0) {
            logmsg("Création du fil de sortie VBAN %d impossible", i + 1);
            running = 0;
            pthread_join(th, NULL);
            while (extra_started)
                pthread_join(extra_th[--extra_started], NULL);
            for (i = 0; i < VBAN_FLOWS; i++)
                if (dbus_ok[i])
                    bus_close(&dbus[i]);
            return 1;
        }
        extra_started++;
    }
    sdn_init();
    sdn_send("READY=1");

    while (running) {
        int64_t t = now_ms();
        const char *state = atomic_load(&direct) ? (t - atomic_load(&last_pkt_ms) <= 1000 ? "direct" : "attente")
                            : pcm ? (primed ? "lecture" : "remplissage") : "attente";
        unsigned fill;

        sdn_watchdog(t);
        if (t - t_status >= 500) {
            t_status = t;
            write_status(&o, state, target);
            write_extra_status(&o, 1);
            write_extra_status(&o, 2);
        }
        if (t - atomic_load(&last_pkt_ms) > 1000) {      /* plus rien : la source se tait, le pcm est fermé */
            if (pcm) {
                logmsg("Plus de paquet depuis 1 s : sortie fermée");
                snd_pcm_close(pcm);
                pcm = NULL;
            }
            atomic_store(&r_tail, atomic_load(&r_head));
            usleep(20000);
            continue;
        }
        if (atomic_load(&direct)) {                      /* le moteur lit l'anneau : pas de pcm ici */
            if (pcm) {
                snd_pcm_close(pcm);
                pcm = NULL;
            }
            atomic_store(&r_tail, atomic_load(&r_head));
            usleep(20000);
            continue;
        }
        if (!pcm || gen != atomic_load(&fmt_gen)) {
            if (pcm)
                snd_pcm_close(pcm);
            gen = atomic_load(&fmt_gen);
            rate = atomic_load(&cur_rate);
            period = rate / 400 ? rate / 400 : 128;                /* 2,5 ms */
            if (!(pcm = out_open(o.pcm, rate, &period))) {
                usleep(1000000);
                continue;
            }
            if (period > 4096)
                period = 4096;
            target = o.latency_ms * rate / 1000;
            primed = 0;
            avg = target;
        }
        fill = ring_fill();
        if (!primed) {
            if (fill < target) {
                usleep(2000);
                continue;
            }
            primed = 1;
        }
        {
            unsigned tail = atomic_load(&r_tail), want = (unsigned)period, take, i;
            snd_pcm_sframes_t w;
            int corr = 0;
            avg += (fill - avg) * 0.01;
            if (t - t_corr >= 10) {                               /* tenue de la réserve : une trame de plus ou de moins */
                if (avg > target * 1.25 && fill > want + 1) corr = 1;
                else if (avg < target * 0.75) corr = -1;
                if (corr) {
                    t_corr = t;
                    atomic_fetch_add(&n_corr, 1);
                }
            }
            take = want + (corr > 0) - (corr < 0);
            if (fill < take) {                                    /* réserve vide : silence, puis on la refait */
                memset(buf, 0, want * 2 * sizeof(int32_t));
                atomic_fetch_add(&n_under, 1);
                primed = 0;
                take = 0;
            } else {
                for (i = 0; i < want; i++) {
                    unsigned src = corr >= 0 ? i + (corr > 0 && i >= want / 2) : (i > want / 2 ? i - 1 : i);
                    const int32_t *s = ring + 2 * ((tail + src) & (RING - 1));
                    buf[2 * i] = s[0];
                    buf[2 * i + 1] = s[1];
                }
                atomic_store(&r_tail, tail + take);
            }
            w = snd_pcm_writei(pcm, buf, want);
            if (w == -EPIPE)
                atomic_fetch_add(&n_under, 1);
            if (w < 0 && snd_pcm_recover(pcm, (int)w, 1) < 0) {
                logmsg("pcm %s : %s", o.pcm, snd_strerror((int)w));
                snd_pcm_close(pcm);
                pcm = NULL;
            }
        }
    }
    pthread_join(th, NULL);
    for (i = 0; i < extra_started; i++)
        pthread_join(extra_th[i], NULL);
    for (i = 0; i < VBAN_FLOWS; i++)
        if (dbus_ok[i])
            bus_close(&dbus[i]);
    if (pcm)
        snd_pcm_close(pcm);
    unlink(STATUS_FILE);
    unlink(STATUS2_FILE);
    unlink(STATUS3_FILE);
    return 0;
}
