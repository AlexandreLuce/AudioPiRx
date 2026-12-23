/* AudioPiRx : messages à systemd (Type=notify, WatchdogSec), sans libsystemd.
 *
 * sdn_send("READY=1") au démarrage, puis sdn_watchdog(now_ms) à chaque tour de boucle : « WATCHDOG=1 » part au plus
 * toutes les sdn_every ms (le tiers du délai WatchdogSec, une seconde au plus). Si la boucle se bloque (DAC, réseau),
 * plus rien ne part et systemd relance le programme. Sans systemd (NOTIFY_SOCKET absente) : rien n'est envoyé.
 */
#ifndef AUDIOPIRX_SDNOTIFY_H
#define AUDIOPIRX_SDNOTIFY_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int sdn_fd = -1;
static struct sockaddr_un sdn_addr;
static socklen_t sdn_len;
static int64_t sdn_every, sdn_last;

/* À appeler une fois au démarrage ; renvoie 1 si systemd attend des messages */
static inline int sdn_init(void)
{
    const char *p = getenv("NOTIFY_SOCKET"), *w = getenv("WATCHDOG_USEC");
    size_t n;

    if (!p || !*p || (n = strlen(p)) >= sizeof sdn_addr.sun_path)
        return 0;
    memset(&sdn_addr, 0, sizeof sdn_addr);
    sdn_addr.sun_family = AF_UNIX;
    memcpy(sdn_addr.sun_path, p, n);
    if (p[0] == '@')                                    /* socket abstraite */
        sdn_addr.sun_path[0] = 0;
    sdn_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n);
    sdn_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (sdn_fd < 0)
        return 0;
    if (w && *w) {
        long long us = atoll(w);
        sdn_every = us > 0 ? us / 3000 : 0;
        if (sdn_every > 1000)
            sdn_every = 1000;
        if (us > 0 && sdn_every < 1)
            sdn_every = 1;
    }
    return 1;
}

static inline void sdn_send(const char *msg)
{
    if (sdn_fd >= 0)
        (void)sendto(sdn_fd, msg, strlen(msg), MSG_NOSIGNAL | MSG_DONTWAIT, (const struct sockaddr *)&sdn_addr, sdn_len);
}

static inline void sdn_watchdog(int64_t now_ms)
{
    if (sdn_every > 0 && now_ms - sdn_last >= sdn_every) {
        sdn_last = now_ms;
        sdn_send("WATCHDOG=1");
    }
}

#endif
