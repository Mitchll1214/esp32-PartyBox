#include "pb/client.h"

/* All comparisons are done in modular arithmetic on uint32_t millisecond
 * timestamps: "elapsed" is (now - then), which stays correct across the 49 day
 * wrap of a 32-bit millisecond clock. */
static bool elapsed_at_least(uint32_t now_ms, uint32_t then_ms, uint32_t span_ms)
{
    return (uint32_t)(now_ms - then_ms) >= span_ms;
}

uint32_t pb_client_idle_ms(uint8_t minutes)
{
    if (minutes == 0) {
        return 0; /* disabled */
    }
    return (uint32_t)minutes * 60u * 1000u;
}

static bool owns_socket(const pb_client_t *c)
{
    return c->used && c->sockfd >= 0;
}

bool pb_client_is_evictable(const pb_client_t *c, uint32_t now_ms, uint32_t idle_ms)
{
    if (!c || !owns_socket(c)) {
        return false;
    }
    /* A seated human is never dropped automatically, however quiet the phone is.
     * A robot seat is not a socket at all, so it never reaches here. */
    if (c->seated) {
        return false;
    }
    if (idle_ms == 0) {
        return false;
    }
    /* Never opened /ws: a lurker holding a socket it does not use. Eligible as
     * soon as it has been quiet for the idle window, which is what the window
     * is for. */
    return elapsed_at_least(now_ms, c->last_activity_ms, idle_ms);
}

pb_evict_pick_t pb_client_pick_eviction(const pb_client_t *clients, int count,
                                        uint32_t now_ms, uint32_t idle_ms)
{
    pb_evict_pick_t pick = {-1, PB_EVICT_NONE};
    if (!clients || count <= 0 || idle_ms == 0) {
        return pick;
    }
    if (count > PB_CLIENT_MAX) {
        count = PB_CLIENT_MAX;
    }

    /* Two passes so a lurker always loses to an idle player, whatever their
     * ages: a socket that never opened /ws is cheaper to lose than a socket
     * whose owner may just have switched apps. Within a pass, the oldest
     * activity goes first. */
    for (int pass = 0; pass < 2; pass++) {
        int best = -1;
        uint32_t best_age = 0;
        for (int i = 0; i < count; i++) {
            const pb_client_t *c = &clients[i];
            if (!pb_client_is_evictable(c, now_ms, idle_ms)) {
                continue;
            }
            bool lurker = !c->ws_attached;
            if ((pass == 0) != lurker) {
                continue;
            }
            uint32_t age = (uint32_t)(now_ms - c->last_activity_ms);
            if (best < 0 || age > best_age) {
                best = i;
                best_age = age;
            }
        }
        if (best >= 0) {
            pick.index = best;
            pick.kind = clients[best].ws_attached ? PB_EVICT_IDLE : PB_EVICT_NO_WS;
            return pick;
        }
    }
    return pick;
}

int pb_client_collect_idle(const pb_client_t *clients, int count, uint32_t now_ms,
                           uint32_t idle_ms, int *out, int cap)
{
    if (!clients || !out || count <= 0 || cap <= 0 || idle_ms == 0) {
        return 0;
    }
    if (count > PB_CLIENT_MAX) {
        count = PB_CLIENT_MAX;
    }

    int n = 0;
    /* Same ordering as pick_eviction: lurkers first, then idle players, each
     * group oldest first. Written as two small insertion loops over a 16 entry
     * table, so no allocation and no sorting library is needed. */
    for (int pass = 0; pass < 2 && n < cap; pass++) {
        for (;;) {
            if (n >= cap) {
                break;
            }
            int best = -1;
            uint32_t best_age = 0;
            for (int i = 0; i < count; i++) {
                const pb_client_t *c = &clients[i];
                if (!pb_client_is_evictable(c, now_ms, idle_ms)) {
                    continue;
                }
                bool lurker = !c->ws_attached;
                if ((pass == 0) != lurker) {
                    continue;
                }
                bool already = false;
                for (int k = 0; k < n; k++) {
                    if (out[k] == i) {
                        already = true;
                        break;
                    }
                }
                if (already) {
                    continue;
                }
                uint32_t age = (uint32_t)(now_ms - c->last_activity_ms);
                if (best < 0 || age > best_age) {
                    best = i;
                    best_age = age;
                }
            }
            if (best < 0) {
                break;
            }
            out[n++] = best;
        }
    }
    return n;
}

int pb_client_count_live(const pb_client_t *clients, int count)
{
    int live = 0;
    if (!clients || count <= 0) {
        return 0;
    }
    if (count > PB_CLIENT_MAX) {
        count = PB_CLIENT_MAX;
    }
    for (int i = 0; i < count; i++) {
        if (owns_socket(&clients[i])) {
            live++;
        }
    }
    return live;
}

int pb_client_count_seated(const pb_client_t *clients, int count)
{
    int seated = 0;
    if (!clients || count <= 0) {
        return 0;
    }
    if (count > PB_CLIENT_MAX) {
        count = PB_CLIENT_MAX;
    }
    for (int i = 0; i < count; i++) {
        if (owns_socket(&clients[i]) && clients[i].seated) {
            seated++;
        }
    }
    return seated;
}

/* An AP-only slot owns no socket, so `owns_socket()` is false and the socket
 * oriented helpers above skip it by design. These three are its counterpart. */
static bool is_ap_only(const pb_client_t *c)
{
    return c && c->used && c->ap_only && c->sockfd < 0;
}

bool pb_client_ap_idle(const pb_client_t *c, uint32_t now_ms, uint32_t idle_ms)
{
    if (!is_ap_only(c)) {
        return false;
    }
    /* A device that is seated (reconnecting, socket not yet back) is held. */
    if (c->seated) {
        return false;
    }
    if (idle_ms == 0) {
        return false;
    }
    /* Association time unknown: the device layer has not identified this
     * station yet, so it has not had a fair window. Wait for the next poll. */
    if (c->assoc_ms == 0) {
        return false;
    }
    return elapsed_at_least(now_ms, c->last_activity_ms, idle_ms);
}

int pb_client_collect_ap_idle(const pb_client_t *clients, int count, uint32_t now_ms,
                              uint32_t idle_ms, int *out, int cap)
{
    if (!clients || !out || count <= 0 || cap <= 0 || idle_ms == 0) {
        return 0;
    }
    if (count > PB_CLIENT_MAX) {
        count = PB_CLIENT_MAX;
    }

    int n = 0;
    /* Oldest association goes first: the device that has been squatting the
     * longest is the one least likely to be walking in right now. */
    while (n < cap) {
        int best = -1;
        uint32_t best_age = 0;
        for (int i = 0; i < count; i++) {
            const pb_client_t *c = &clients[i];
            if (!pb_client_ap_idle(c, now_ms, idle_ms)) {
                continue;
            }
            bool already = false;
            for (int k = 0; k < n; k++) {
                if (out[k] == i) {
                    already = true;
                    break;
                }
            }
            if (already) {
                continue;
            }
            uint32_t age = (uint32_t)(now_ms - c->assoc_ms);
            if (best < 0 || age > best_age) {
                best = i;
                best_age = age;
            }
        }
        if (best < 0) {
            break;
        }
        out[n++] = best;
    }
    return n;
}

int pb_client_count_ap_only(const pb_client_t *clients, int count)
{
    int ap_only = 0;
    if (!clients || count <= 0) {
        return 0;
    }
    if (count > PB_CLIENT_MAX) {
        count = PB_CLIENT_MAX;
    }
    for (int i = 0; i < count; i++) {
        if (is_ap_only(&clients[i])) {
            ap_only++;
        }
    }
    return ap_only;
}
