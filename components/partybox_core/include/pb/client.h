/*
 * PartyBox core - connection admission and eviction policy.
 *
 * The device can only hold a handful of sockets at once (lwip caps them and the
 * TCP buffers live in internal RAM, which PSRAM cannot help with). Every extra
 * browser tab costs one, so "who may keep a socket" is a policy question rather
 * than a game rule.
 *
 * The policy lives here, free of ESP-IDF, because getting it wrong is expensive
 * and hard to see on the device:
 *   - evicting a seated player drops a real game;
 *   - the built in esp_http_server LRU purge does exactly that, because a
 *     player whose phone is asleep looks "least recently used".
 *
 * The device layer keeps the table up to date and performs the close; this file
 * only decides which slot goes.
 */
#ifndef PB_CLIENT_H
#define PB_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PB_CLIENT_IP_MAX 16
#define PB_CLIENT_MAC_LEN 6
/* Mirrors PB_NAME_MAX in pb/lobby.h. Kept local so this file stays free of the
 * lobby header; the device layer copies the lobby's name in, clamped. */
#define PB_CLIENT_NAME_MAX 24

/* Table capacity. Matches PB_MAX_CONNS and WS_MAX_CLIENTS on the device; the
 * helpers below clamp a caller supplied count to this bound. */
#define PB_CLIENT_MAX 16

/* One entry of the device's connection table. Plain data: the device layer
 * fills it in from httpd/lwip/wifi events. */
typedef struct {
    bool used;
    bool ws_attached;      /* a WebSocket is open on this socket */
    bool seated;           /* the connection sits at a table: never evicted */
    bool robot;            /* a robot seat, listed but never kicked */
    /* Associated to our own AP but holding no socket at all: a phone that
     * joined the Wi-Fi and never opened the game. It costs no socket, only a
     * driver association, a DHCP lease and airtime - which is exactly the
     * squatting this table exists to stop. Only possible in AP mode. */
    bool ap_only;
    int sockfd;            /* -1 when the slot owns no socket anymore */
    uint8_t aid;           /* wifi AP association id, 0xFF when unknown */
    int8_t rssi;           /* dBm while associated to our AP, 0 when unknown */
    uint8_t mac[PB_CLIENT_MAC_LEN];
    char ip[PB_CLIENT_IP_MAX];
    char name[PB_CLIENT_NAME_MAX]; /* lobby nickname, empty before hello */
    uint32_t assoc_ms;         /* when the client joined the AP, 0 = unknown */
    uint32_t last_activity_ms; /* last HTTP request or WebSocket frame */
} pb_client_t;

/* Why a slot may be dropped. Ordered least harmful first. */
typedef enum {
    PB_EVICT_NONE = 0,  /* nothing may be dropped */
    PB_EVICT_NO_WS,     /* holds a socket but never opened /ws: a lurker */
    PB_EVICT_IDLE,      /* had /ws but went quiet beyond the idle timeout */
} pb_evict_kind_t;

typedef struct {
    int index;              /* -1 when nothing may be dropped */
    pb_evict_kind_t kind;
} pb_evict_pick_t;

/* Milliseconds of inactivity before an unseated connection may be released.
 * 0 disables automatic eviction entirely (manual kicks still work). */
uint32_t pb_client_idle_ms(uint8_t minutes);

/* True when the slot is a candidate for eviction: it owns a socket, is not
 * seated, and has been quiet for at least `idle_ms`.
 *
 * `now_ms` and the timestamps are milliseconds from a monotonic clock; the
 * comparison wraps safely. */
bool pb_client_is_evictable(const pb_client_t *c, uint32_t now_ms, uint32_t idle_ms);

/* Pick the single best slot to drop so a new connection fits.
 *
 * Returns {index, kind}. When every slot is seated (or too young) the result is
 * {-1, PB_EVICT_NONE}: the table is genuinely full and the new connection has
 * to be refused rather than paid for with somebody else's game. */
pb_evict_pick_t pb_client_pick_eviction(const pb_client_t *clients, int count,
                                        uint32_t now_ms, uint32_t idle_ms);

/* Collect every slot that may be released right now, newest-bookkeeping first:
 * lurkers (never opened /ws) before idle players, each group oldest first.
 * Writes at most `cap` indices and returns how many were written. */
int pb_client_collect_idle(const pb_client_t *clients, int count, uint32_t now_ms,
                           uint32_t idle_ms, int *out, int cap);

/* Count of slots holding a socket, and of those, how many are seated. */
int pb_client_count_live(const pb_client_t *clients, int count);
int pb_client_count_seated(const pb_client_t *clients, int count);

/* True when the slot is only associated to our own access point - no socket at
 * all - and has been quiet for at least `idle_ms`.
 *
 * This is the phone that joined the PartyBox Wi-Fi once, remembers it, and
 * reconnects by itself without ever opening the game. It costs no socket, so
 * pb_client_is_evictable() deliberately ignores it, but it does cost a driver
 * association, a DHCP lease and airtime, and on a board that has to keep eight
 * players' sockets alive that is worth reclaiming. Seated clients are never
 * considered, and a station whose association time is unknown (0) is given the
 * benefit of the doubt until the device layer has seen it once. */
bool pb_client_ap_idle(const pb_client_t *c, uint32_t now_ms, uint32_t idle_ms);

/* Collect every AP-only slot due for release. Same ordering contract as
 * pb_client_collect_idle(). */
int pb_client_collect_ap_idle(const pb_client_t *clients, int count, uint32_t now_ms,
                              uint32_t idle_ms, int *out, int cap);

/* Count of slots that are associated to our AP but hold no socket. */
int pb_client_count_ap_only(const pb_client_t *clients, int count);

#ifdef __cplusplus
}
#endif

#endif /* PB_CLIENT_H */
