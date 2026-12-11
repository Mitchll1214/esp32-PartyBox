#include "pb/lobby.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "pb/utf8.h"

/* --------------------------------------------------------------------------
 * Small helpers
 * -------------------------------------------------------------------------- */

static void room_recount(pb_room_t *r);
static void room_settle(pb_lobby_t *l, pb_room_t *r);
static void send_result(pb_lobby_t *l, uint8_t conn, pb_room_t *r);
static bool seat_autoplays(const pb_room_t *r, uint8_t seat);

static const char *room_state_name(pb_room_state_t s)
{
    switch (s) {
    case PB_ROOM_EMPTY:
        return "empty";
    case PB_ROOM_WAITING:
        return "waiting";
    case PB_ROOM_CONFIRM_ROBOTS:
        return "confirm_robots";
    case PB_ROOM_PLAYING:
        return "playing";
    case PB_ROOM_SETTLED:
        return "settled";
    default:
        return "unknown";
    }
}

/* A name that does not fit is shortened to its last whole character, never
 * cut in half: half a character is invalid UTF-8 everywhere it is echoed.
 * Control characters are dropped as well; see pb_utf8_copy_name(). */
static void copy_name(char *dst, size_t cap, const char *src)
{
    pb_utf8_copy_name(dst, cap, src);
}

static pb_room_t *room_of_conn(pb_lobby_t *l, uint8_t conn)
{
    if (conn >= PB_MAX_CONNS || !l->conns[conn].used) {
        return NULL;
    }
    uint8_t room = l->conns[conn].room;
    if (room >= PB_MAX_ROOMS || !l->rooms[room].used) {
        return NULL;
    }
    return &l->rooms[room];
}

static pb_json_t msg_begin(pb_lobby_t *l)
{
    pb_json_t j;
    pb_json_init(&j, l->scratch, l->scratch_cap);
    return j;
}

static void msg_send(pb_lobby_t *l, uint8_t conn, pb_json_t *j)
{
    if (!l->sink.send) {
        return;
    }
    if (j->overflow) {
        static const char err[] = "{\"t\":\"error\",\"message\":\"payload too large\"}";
        l->sink.send(l->sink.ctx, conn, err);
        return;
    }
    l->sink.send(l->sink.ctx, conn, pb_json_text(j));
}

static void msg_toast(pb_lobby_t *l, uint8_t conn, const char *message)
{
    pb_json_t j = msg_begin(l);
    pb_json_obj_open(&j);
    pb_json_key(&j, "t");
    pb_json_str(&j, "toast");
    pb_json_key(&j, "message");
    pb_json_str(&j, message ? message : "");
    pb_json_obj_close(&j);
    msg_send(l, conn, &j);
}

/* --------------------------------------------------------------------------
 * Error text
 * -------------------------------------------------------------------------- */

/* The game engines answer with short English reasons because they are also
 * read by the host tests and by anyone reading the rules code. The phone shows
 * the text verbatim, so the lobby -- the last layer before the wire -- is where
 * it becomes Chinese. Unknown strings are passed through: a new engine reason
 * must still reach the player, even if it is ugly. */
static const char *reason_zh(const char *reason)
{
    static const struct {
        const char *en;
        const char *zh;
    } table[] = {
        {"bad request", "请求不合法"},
        {"bad seat", "座位无效"},
        {"bad tile", "牌无效"},
        {"bad suit", "花色无效"},
        {"bad compare target", "比牌对象无效"},
        {"game not implemented", "该游戏尚未实现"},
        {"no round in progress", "当前没有进行中的牌局"},
        {"round over", "本手已结束"},
        {"turn limit", "本手操作次数超限，请重开一局"},
        {"not your turn", "还没轮到你"},
        {"not your turn to discard", "还没轮到你出牌"},
        {"not in the hand", "你不在这一手里"},
        {"not being asked", "现在不是在问你"},
        {"not picking a suit", "当前不是定缺阶段"},
        {"still picking a suit", "请先定缺"},
        {"already picked a suit", "已经定过缺了"},
        {"missing suit cannot be claimed", "不能声明缺门"},
        {"must discard the missing suit first", "必须先打出缺门"},
        {"unknown action", "不支持的操作"},
        {"unsupported action", "不支持的操作"},
        {"no legal play", "没有可以出的牌"},
        {"cards not in hand", "这些牌不在你手里"},
        {"tiles not in hand", "这些牌不在你手里"},
        {"not enough tiles", "牌不够"},
        {"illegal combo", "牌型不合法"},
        {"does not beat the table", "压不过桌上的牌"},
        {"must play when leading", "轮到你领出，必须出牌"},
        {"nothing to pass", "现在没有可过的牌"},
        {"nothing to peng", "没有可以碰的牌"},
        {"no room for another meld", "副露已满，无法再碰杠"},
        {"no tile to discard", "没有可打的牌"},
        {"discard exactly one tile in hand", "请选择一张手里的牌打出"},
        {"cannot hu now", "现在不能胡"},
        {"hand cannot hu", "这副牌不能胡"},
        {"cannot gang that tile", "这张牌不能杠"},
        {"cards are revealed together", "牛牛是统一亮牌，没有单独开牌"},
        {"the dealer does not bet", "庄家不下注"},
        {"already bet", "已经下过注了"},
        {"bet out of range", "下注额超出范围"},
        {"raise too small", "加注太小"},
        {"raise above the limit", "加注超过上限"},
        {"nobody to compare with", "没有可以比牌的对手"},
        {"already looked", "已经看过牌了"},
        {"paodekuai has no bidding", "跑得快没有叫分环节"},
        {"bid expected", "这一步应该叫分"},
        {"bid out of range", "叫分超出范围"},
        {"bid too low", "叫分必须高于当前最高分"},
        {"cannot show now", "现在不能明牌，只能在自己的叫分回合亮牌"},
    };
    if (!reason) {
        return "操作被拒绝";
    }
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (strcmp(table[i].en, reason) == 0) {
            return table[i].zh;
        }
    }
    return reason;
}

/* --------------------------------------------------------------------------
 * init
 * -------------------------------------------------------------------------- */

bool pb_lobby_init(pb_lobby_t *l, const pb_config_t *cfg, char *scratch, size_t cap,
                   const pb_lobby_sink_t *sink)
{
    if (!l || !scratch || cap < 512) {
        return false;
    }
    memset(l, 0, sizeof(*l));
    if (cfg) {
        l->cfg = *cfg;
    } else {
        pb_config_defaults(&l->cfg);
    }
    pb_config_validate(&l->cfg);
    if (l->cfg.max_rooms < 1) {
        l->cfg.max_rooms = 1;
    }
    for (int i = 0; i < PB_MAX_ROOMS; i++) {
        l->rooms[i].id = (uint8_t)i;
        l->rooms[i].host_seat = 0xFF;
    }
    for (int i = 0; i < PB_MAX_SEATS; i++) {
        /* nothing to do, zeroed */
        (void)i;
    }
    for (int c = 0; c < PB_MAX_CONNS; c++) {
        l->conns[c].room = 0xFF;
        l->conns[c].seat = 0xFF;
        l->conns[c].last_seen_room = 0xFF;
    }
    pb_records_init(&l->records);
    l->scratch = scratch;
    l->scratch_cap = cap;
    if (sink) {
        l->sink = *sink;
    }
    l->next_token = 0x50425258u; /* 'PBRX' */
    return true;
}

void pb_lobby_set_records(pb_lobby_t *l, const pb_records_t *records)
{
    if (l && records) {
        l->records = *records;
    }
}

/* --------------------------------------------------------------------------
 * Connections
 * -------------------------------------------------------------------------- */

uint8_t pb_lobby_connect(pb_lobby_t *l, const char *name, const char *preferred_token)
{
    if (!l) {
        return 0xFF;
    }
    if (preferred_token && preferred_token[0]) {
        uint8_t existing = pb_lobby_reconnect(l, preferred_token, name);
        if (existing != 0xFF) {
            return existing;
        }
    }
    uint8_t slot = 0xFF;
    /* Prefer a free slot; otherwise reuse an offline one (its seat was expired
     * or the player never sat down). */
    for (uint8_t i = 0; i < PB_MAX_CONNS && slot == 0xFF; i++) {
        if (!l->conns[i].used) {
            slot = i;
        }
    }
    for (uint8_t i = 0; i < PB_MAX_CONNS && slot == 0xFF; i++) {
        if (l->conns[i].used && !l->conns[i].online && l->conns[i].room == 0xFF) {
            slot = i;
        }
    }
    if (slot == 0xFF) {
        return 0xFF;
    }
    pb_conn_t *c = &l->conns[slot];
    memset(c, 0, sizeof(*c));
    c->used = true;
    c->online = true;
    c->id = slot;
    c->room = 0xFF;
    c->seat = 0xFF;
    c->last_seen_room = 0xFF;
    l->next_token += 0x9E3779B9u;
    /* PRIx32 rather than %x: on newlib uint32_t is unsigned long, on glibc it
     * is unsigned int, and a bare %x trips -Wformat on the former only. */
    snprintf(c->token, sizeof(c->token), "pb%08" PRIx32 "%04x", l->next_token, (unsigned)slot);
    if (name && name[0]) {
        copy_name(c->name, sizeof(c->name), name);
    } else {
        snprintf(c->name, sizeof(c->name), "玩家%u", (unsigned)(slot + 1));
    }
    return slot;
}

uint8_t pb_lobby_reconnect(pb_lobby_t *l, const char *token, const char *name)
{
    if (!l || !token || !token[0]) {
        return 0xFF;
    }
    for (uint8_t i = 0; i < PB_MAX_CONNS; i++) {
        pb_conn_t *c = &l->conns[i];
        if (!c->used || strcmp(c->token, token) != 0) {
            continue;
        }
        c->online = true;
        if (name && name[0]) {
            copy_name(c->name, sizeof(c->name), name);
        }
        pb_room_t *room = room_of_conn(l, i);
        if (room) {
            pb_room_seat_t *seat = &room->seat[c->seat];
            seat->connected = true;
            seat->strikes = 0;
            seat->expire_ms = 0;
            copy_name(seat->name, sizeof(seat->name), c->name);
            /* `result_sent` is per room, so a player who comes back to a table
             * that settled while they were away gets the final scores from the
             * game view but never the result frame: their screen stays on the
             * table instead of showing who won. Remember whether the result had
             * already gone out before sync() (which pushes it once, for
             * everybody still seated) and resend it for this connection only. */
            bool result_already_sent = (room->state == PB_ROOM_SETTLED) && room->result_sent;
            pb_lobby_sync(l, room->id);
            if (result_already_sent) {
                send_result(l, i, room);
            }
        }
        return i;
    }
    return 0xFF;
}

bool pb_lobby_set_name(pb_lobby_t *l, uint8_t conn, const char *name)
{
    if (!l || conn >= PB_MAX_CONNS || !l->conns[conn].used || !name) {
        return false;
    }
    if (!name[0]) {
        return false;
    }
    copy_name(l->conns[conn].name, sizeof(l->conns[conn].name), name);
    pb_room_t *room = room_of_conn(l, conn);
    if (room && room->seat[l->conns[conn].seat].occupied) {
        copy_name(room->seat[l->conns[conn].seat].name,
                  sizeof(room->seat[l->conns[conn].seat].name), l->conns[conn].name);
    }
    return true;
}

void pb_lobby_disconnect(pb_lobby_t *l, uint8_t conn)
{
    if (!l || conn >= PB_MAX_CONNS || !l->conns[conn].used) {
        return;
    }
    pb_conn_t *c = &l->conns[conn];
    if (!c->online) {
        return; /* already handled */
    }
    c->online = false;
    c->last_seen_ms = (uint32_t)l->now_ms;

    pb_room_t *room = room_of_conn(l, conn);
    if (room) {
        pb_room_seat_t *seat = &room->seat[c->seat];
        seat->connected = false;
        seat->ready = false;
        room_recount(room);
        c->last_seen_room = c->room;
        if (room->state == PB_ROOM_CONFIRM_ROBOTS) {
            room->state = PB_ROOM_WAITING;
            room->confirm_deadline_ms = 0;
            room->confirm_armed = false;
        }
        if (room->state == PB_ROOM_WAITING) {
            /* No hand in progress: the seat is free immediately. */
            seat->occupied = false;
            memset(seat, 0, sizeof(*seat));
            c->room = 0xFF;
            c->seat = 0xFF;
            room_recount(room);
            if (room->human_count == 0) {
                pb_lobby_close_room(l, room->id, "房间已关闭：没有玩家在线");
                return;
            }
            pb_lobby_sync(l, room->id);
            return;
        }
        if (room->state == PB_ROOM_SETTLED) {
            /* Same as a live hand: keep the seat and its accumulated score for
             * the reconnect window so a dropped phone does not lose the table. */
            seat->expire_ms = l->now_ms + PB_RECONNECT_WINDOW_MS;
        }
        if (room->state == PB_ROOM_PLAYING) {
            /* Hold the seat so the player can come back; the tick loop lets the
             * robot play it in the meantime. */
            seat->expire_ms = l->now_ms + PB_RECONNECT_WINDOW_MS;
        }
    }
}

/* --------------------------------------------------------------------------
 * Room helpers
 * -------------------------------------------------------------------------- */

static void room_reset(pb_room_t *r)
{
    uint8_t id = r->id;
    memset(r, 0, sizeof(*r));
    r->id = id;
    r->host_seat = 0xFF;
    r->state = PB_ROOM_WAITING;
    r->game = PB_GAME_DOUDIZHU;
    r->seats = 3;
    r->stake = 10;
}

static void room_recount(pb_room_t *r)
{
    r->human_count = 0;
    r->robot_count = 0;
    r->ready_count = 0;
    for (uint8_t s = 0; s < PB_MAX_SEATS; s++) {
        pb_room_seat_t *seat = &r->seat[s];
        if (!seat->occupied) {
            continue;
        }
        if (seat->robot) {
            r->robot_count++;
        } else {
            r->human_count++;
            if (seat->ready) {
                r->ready_count++;
            }
        }
    }
    if (r->host_seat != 0xFF && (!r->seat[r->host_seat].occupied || r->seat[r->host_seat].robot)) {
        r->host_seat = 0xFF;
    }
    if (r->host_seat == 0xFF) {
        for (uint8_t s = 0; s < r->seats; s++) {
            if (r->seat[s].occupied && !r->seat[s].robot) {
                r->host_seat = s;
                break;
            }
        }
    }
}

static uint8_t room_free_seat(const pb_room_t *r)
{
    for (uint8_t s = 0; s < r->seats; s++) {
        if (!r->seat[s].occupied) {
            return s;
        }
    }
    return 0xFF;
}

static void room_add_robot(pb_room_t *r, uint8_t seat)
{
    pb_room_seat_t *s = &r->seat[seat];
    memset(s, 0, sizeof(*s));
    s->occupied = true;
    s->robot = true;
    s->ready = true;
    s->connected = true;
    s->conn = 0xFF;
    snprintf(s->name, sizeof(s->name), "电脑%u", (unsigned)(seat + 1));
    r->robot_count++;
}

/* A robot takes over a seat whose human left mid-hand. The accumulated score
 * and the name stay on the seat: the player was dealt in, the seat is still
 * shown as theirs, and the hand's result belongs to that name. Wiping them
 * (which a bare room_add_robot() does) reset the room total to zero and left
 * the record naming "电脑2" instead of the player.
 *
 * `departed` marks the seat so the record does not call the player a robot,
 * which would drop this hand's score from the leaderboard. */
static void room_seat_to_robot(pb_room_t *r, uint8_t seat)
{
    pb_room_seat_t *s = &r->seat[seat];
    int32_t keep_score = s->score;
    char keep_name[PB_NAME_MAX];
    copy_name(keep_name, sizeof(keep_name), s->name);
    room_add_robot(r, seat);
    s->score = keep_score;
    copy_name(s->name, sizeof(s->name), keep_name);
    s->departed = true;
}

static void room_remove_robots(pb_room_t *r)
{
    for (uint8_t s = 0; s < PB_MAX_SEATS; s++) {
        if (r->seat[s].occupied && r->seat[s].robot) {
            memset(&r->seat[s], 0, sizeof(r->seat[s]));
        }
    }
    room_recount(r);
}

/* Fill the empty seats with robots and start a hand. */
static bool room_begin_hand(pb_lobby_t *l, pb_room_t *r, const char **err)
{
    room_remove_robots(r);
    for (uint8_t s = 0; s < r->seats; s++) {
        if (!r->seat[s].occupied) {
            room_add_robot(r, s);
        }
    }
    room_recount(r);

    pb_round_rules_t rules;
    memset(&rules, 0, sizeof(rules));
    rules.game = r->game;
    rules.seats = r->seats;
    rules.stake = r->stake;
    rules.ddz_auto_bid = false; /* Dou Dizhu opens with the 叫地主 round; every
                                 * seat bids 0..3 and the top bid takes the
                                 * landlord and the three bottom cards. */
    rules.pdk_remove_twos = true;
    rules.pdk_remove_jokers = true;
    rules.pdk_spade3_leads = true;
    rules.gd_level_no = r->gd_level_no;

    r->seed = (r->seed ? r->seed * 6364136223846793005ULL + 1442695040888963407ULL
                       : 0x1234567890ABCDEFULL);
    /* Fold in the device entropy so the deal cannot be replayed from the source
     * code. Without a device layer (host tests) `entropy` stays 0 and the seed
     * sequence is fully deterministic. */
    uint64_t shuffle_seed = r->seed ^ l->entropy ^ ((uint64_t)r->id << 40) ^
                            ((uint64_t)r->hands_played << 16);
    r->hands_played++;
    if (!pb_game_start(&r->game_state, &rules, shuffle_seed)) {
        if (err) {
            *err = "游戏暂时不可用";
        }
        return false;
    }
    r->game_state.round_no = (uint16_t)r->hands_played;
    r->state = PB_ROOM_PLAYING;
    r->result_sent = false;
    r->turn_deadline_ms = 0;
    r->robot_deadline_ms = 0;
    for (uint8_t s = 0; s < PB_MAX_SEATS; s++) {
        r->seat[s].strikes = 0;
        r->seat[s].place = 0;
        r->seat[s].last_delta = 0;
    }
    return true;
}

/* --------------------------------------------------------------------------
 * JSON views
 * -------------------------------------------------------------------------- */

/* How long one turn may take before the robot plays it. The countdown shown to
 * the players and the timeout the tick loop enforces have to come from the same
 * number, or the bar would drain and nothing would happen. */
static uint32_t room_turn_total_ms(const pb_lobby_t *l)
{
    uint32_t secs = l->cfg.turn_seconds > 0 ? l->cfg.turn_seconds : 30u;
    return secs * 1000u + (uint32_t)PB_TURN_GRACE_MS;
}

static void emit_room_public(pb_lobby_t *l, pb_json_t *j, const pb_room_t *r)
{
    pb_json_obj_open(j);
    pb_json_key(j, "id");
    pb_json_int(j, r->id);
    pb_json_key(j, "state");
    pb_json_str(j, room_state_name(r->state));
    pb_json_key(j, "game");
    pb_json_str(j, pb_game_slug(r->game));
    pb_json_key(j, "gameName");
    pb_json_str(j, pb_game_name(r->game));
    pb_json_key(j, "seats");
    pb_json_int(j, r->seats);
    pb_json_key(j, "stake");
    pb_json_int(j, r->stake);
    pb_json_key(j, "host");
    if (r->host_seat == 0xFF) {
        pb_json_null(j);
    } else {
        pb_json_int(j, r->host_seat);
    }
    pb_json_key(j, "humans");
    pb_json_int(j, r->human_count);
    pb_json_key(j, "robots");
    pb_json_int(j, r->robot_count);
    pb_json_key(j, "handsPlayed");
    pb_json_int(j, r->hands_played);
    pb_json_key(j, "confirmLeftMs");
    if (r->state == PB_ROOM_CONFIRM_ROBOTS && r->confirm_deadline_ms != 0 &&
        r->confirm_deadline_ms > l->now_ms) {
        pb_json_int(j, (long long)(r->confirm_deadline_ms - l->now_ms));
    } else {
        pb_json_int(j, 0);
    }
    /* Turn countdown for the seat that has to act. A robot seat has no human
     * clock: the 900 ms robot delay is not something to put a bar on. */
    uint8_t cur = r->state == PB_ROOM_PLAYING ? pb_game_current_seat(&r->game_state) : 0xFF;
    pb_json_key(j, "turnSeat");
    if (cur == 0xFF || cur >= r->seats) {
        pb_json_null(j);
    } else {
        pb_json_int(j, cur);
    }
    pb_json_key(j, "turnLeftMs");
    if (cur == 0xFF || cur >= r->seats || seat_autoplays(r, cur)) {
        pb_json_int(j, 0);
    } else {
        long long total = (long long)room_turn_total_ms(l);
        /* The deadline is anchored on the first tick after the turn moved, so
         * between two frames it is exact; clamping keeps a stalled tick from
         * reporting a negative bar. */
        long long left = r->turn_deadline_ms > l->now_ms
                             ? (long long)(r->turn_deadline_ms - l->now_ms)
                             : total;
        pb_json_int(j, left);
    }
    pb_json_key(j, "turnTotalMs");
    if (cur == 0xFF || cur >= r->seats || seat_autoplays(r, cur)) {
        pb_json_int(j, 0);
    } else {
        pb_json_int(j, (long long)room_turn_total_ms(l));
    }
    pb_json_obj_close(j);
}

void pb_lobby_rooms_json(const pb_lobby_t *l, char *out, size_t cap)
{
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_arr_open(&j);
    for (int i = 0; i < PB_MAX_ROOMS; i++) {
        const pb_room_t *r = &l->rooms[i];
        if (!r->used) {
            continue;
        }
        pb_json_obj_open(&j);
        pb_json_key(&j, "id");
        pb_json_int(&j, r->id);
        pb_json_key(&j, "state");
        pb_json_str(&j, room_state_name(r->state));
        pb_json_key(&j, "game");
        pb_json_str(&j, pb_game_slug(r->game));
        pb_json_key(&j, "gameName");
        pb_json_str(&j, pb_game_name(r->game));
        pb_json_key(&j, "seats");
        pb_json_int(&j, r->seats);
        pb_json_key(&j, "stake");
        pb_json_int(&j, r->stake);
        pb_json_key(&j, "humans");
        pb_json_int(&j, r->human_count);
        pb_json_key(&j, "robots");
        pb_json_int(&j, r->robot_count);
        pb_json_key(&j, "handsPlayed");
        pb_json_int(&j, r->hands_played);
        pb_json_key(&j, "host");
        if (r->host_seat == 0xFF) {
            pb_json_null(&j);
        } else {
            pb_json_int(&j, r->host_seat);
        }
        pb_json_obj_close(&j);
    }
    pb_json_arr_close(&j);
}

static void send_room_state(pb_lobby_t *l, uint8_t conn, pb_room_t *r, uint8_t seat)
{
    pb_json_t j = msg_begin(l);
    pb_json_obj_open(&j);
    pb_json_key(&j, "t");
    pb_json_str(&j, "room");
    pb_json_key(&j, "room");
    emit_room_public(l, &j, r);
    pb_json_key(&j, "players");
    pb_json_arr_open(&j);
    for (uint8_t s = 0; s < r->seats; s++) {
        const pb_room_seat_t *p = &r->seat[s];
        pb_json_obj_open(&j);
        pb_json_key(&j, "seat");
        pb_json_int(&j, s);
        pb_json_key(&j, "name");
        pb_json_str(&j, p->occupied ? p->name : "");
        pb_json_key(&j, "occupied");
        pb_json_bool(&j, p->occupied);
        pb_json_key(&j, "robot");
        pb_json_bool(&j, p->robot);
        pb_json_key(&j, "ready");
        pb_json_bool(&j, p->ready);
        pb_json_key(&j, "connected");
        pb_json_bool(&j, p->connected);
        pb_json_key(&j, "score");
        pb_json_int(&j, p->score);
        pb_json_key(&j, "cards");
        pb_json_int(&j, p->occupied ? (long long)pb_game_cards_left(&r->game_state, s) : -1);
        pb_json_obj_close(&j);
    }
    pb_json_arr_close(&j);
    pb_json_key(&j, "you");
    pb_json_obj_open(&j);
    pb_json_key(&j, "seat");
    pb_json_int(&j, seat);
    pb_json_key(&j, "host");
    pb_json_bool(&j, seat == r->host_seat);
    pb_json_key(&j, "canStart");
    pb_json_bool(&j, r->state == PB_ROOM_WAITING || r->state == PB_ROOM_SETTLED);
    pb_json_key(&j, "autoplay");
    pb_json_bool(&j, seat < PB_MAX_SEATS && r->seat[seat].strikes >= PB_AUTOPLAY_STRIKES);
    pb_json_obj_close(&j);
    pb_json_obj_close(&j);
    msg_send(l, conn, &j);
}

static void send_game_view(pb_lobby_t *l, uint8_t conn, pb_room_t *r, uint8_t seat)
{
    if (!r->game_state.started) {
        return;
    }
    pb_json_t j = msg_begin(l);
    pb_json_obj_open(&j);
    pb_json_key(&j, "t");
    pb_json_str(&j, "game");
    pb_json_key(&j, "view");
    pb_cards_t hand = 0;
    pb_game_view(&r->game_state, seat, &j, &hand);
    pb_json_obj_close(&j);
    msg_send(l, conn, &j);
}

static void send_result(pb_lobby_t *l, uint8_t conn, pb_room_t *r)
{
    pb_json_t j = msg_begin(l);
    pb_json_obj_open(&j);
    pb_json_key(&j, "t");
    pb_json_str(&j, "result");
    pb_json_key(&j, "winner");
    pb_json_int(&j, pb_game_winner(&r->game_state));
    pb_json_key(&j, "players");
    pb_json_arr_open(&j);
    for (uint8_t s = 0; s < r->seats; s++) {
        pb_json_obj_open(&j);
        pb_json_key(&j, "seat");
        pb_json_int(&j, s);
        pb_json_key(&j, "name");
        pb_json_str(&j, r->seat[s].name);
        pb_json_key(&j, "delta");
        pb_json_int(&j, pb_game_score(&r->game_state, s));
        pb_json_key(&j, "total");
        pb_json_int(&j, r->seat[s].score);
        pb_json_key(&j, "place");
        pb_json_int(&j, r->seat[s].place);
        pb_json_obj_close(&j);
    }
    pb_json_arr_close(&j);
    pb_json_obj_close(&j);
    msg_send(l, conn, &j);
}

/* --------------------------------------------------------------------------
 * Let everyone know the state
 * -------------------------------------------------------------------------- */

void pb_lobby_sync(pb_lobby_t *l, uint8_t room_id)
{
    if (!l || room_id >= PB_MAX_ROOMS || !l->rooms[room_id].used) {
        return;
    }
    pb_room_t *r = &l->rooms[room_id];
    for (uint8_t s = 0; s < r->seats; s++) {
        pb_room_seat_t *p = &r->seat[s];
        if (!p->occupied || p->robot || p->conn >= PB_MAX_CONNS) {
            continue;
        }
        if (!l->conns[p->conn].used) {
            continue;
        }
        send_room_state(l, p->conn, r, s);
        if (r->state == PB_ROOM_PLAYING) {
            send_game_view(l, p->conn, r, s);
        }
        if (r->state == PB_ROOM_SETTLED) {
            send_game_view(l, p->conn, r, s);
            if (!r->result_sent) {
                send_result(l, p->conn, r);
            }
        }
    }
    if (r->state == PB_ROOM_SETTLED) {
        r->result_sent = true;
    }
}

static void sync_all(pb_lobby_t *l)
{
    for (int i = 0; i < PB_MAX_ROOMS; i++) {
        if (l->rooms[i].used) {
            pb_lobby_sync(l, (uint8_t)i);
        }
    }
    /* Connections outside a room only need the lobby list. */
    for (uint8_t c = 0; c < PB_MAX_CONNS; c++) {
        if (!l->conns[c].used || l->conns[c].room != 0xFF) {
            continue;
        }
        pb_json_t j = msg_begin(l);
        pb_json_obj_open(&j);
        pb_json_key(&j, "t");
        pb_json_str(&j, "lobby");
        pb_json_key(&j, "rooms");
        pb_json_arr_open(&j);
        for (int i = 0; i < PB_MAX_ROOMS; i++) {
            if (!l->rooms[i].used) {
                continue;
            }
            pb_json_obj_open(&j);
            pb_json_key(&j, "id");
            pb_json_int(&j, l->rooms[i].id);
            pb_json_key(&j, "state");
            pb_json_str(&j, room_state_name(l->rooms[i].state));
            pb_json_key(&j, "game");
            pb_json_str(&j, pb_game_slug(l->rooms[i].game));
            pb_json_key(&j, "gameName");
            pb_json_str(&j, pb_game_name(l->rooms[i].game));
            pb_json_key(&j, "seats");
            pb_json_int(&j, l->rooms[i].seats);
            pb_json_key(&j, "humans");
            pb_json_int(&j, l->rooms[i].human_count);
            pb_json_key(&j, "robots");
            pb_json_int(&j, l->rooms[i].robot_count);
            pb_json_key(&j, "stake");
            pb_json_int(&j, l->rooms[i].stake);
            pb_json_key(&j, "handsPlayed");
            pb_json_int(&j, l->rooms[i].hands_played);
            pb_json_obj_close(&j);
        }
        pb_json_arr_close(&j);
        pb_json_obj_close(&j);
        msg_send(l, c, &j);
    }
}

/* --------------------------------------------------------------------------
 * Lobby operations
 * -------------------------------------------------------------------------- */

uint8_t pb_lobby_room_count(const pb_lobby_t *l)
{
    uint8_t n = 0;
    for (int i = 0; i < PB_MAX_ROOMS; i++) {
        if (l->rooms[i].used) {
            n++;
        }
    }
    return n;
}

uint8_t pb_lobby_seat_of(const pb_lobby_t *l, uint8_t conn)
{
    if (!l || conn >= PB_MAX_CONNS || !l->conns[conn].used) {
        return 0xFF;
    }
    uint8_t room = l->conns[conn].room;
    uint8_t seat = l->conns[conn].seat;
    if (room >= PB_MAX_ROOMS || !l->rooms[room].used) {
        return 0xFF;
    }
    if (seat >= l->rooms[room].seats) {
        return 0xFF;
    }
    const pb_room_seat_t *s = &l->rooms[room].seat[seat];
    if (!s->occupied || s->robot || s->conn != conn) {
        return 0xFF;
    }
    return seat;
}

void pb_lobby_set_wall_clock(pb_lobby_t *l, uint32_t unix_seconds)
{
    if (l) {
        l->wall_clock = unix_seconds;
    }
}

void pb_lobby_set_entropy(pb_lobby_t *l, uint64_t entropy)
{
    if (l) {
        l->entropy = entropy;
    }
}

/* Stake levels are a menu, not a free number: the client is offered the four
 * configured levels for that game, and each ruleset gives the number a
 * different meaning. A hand-written client used to slip any value in (65535
 * was accepted and then multiplied into the settlement), so anything that is
 * not one of the four levels is rounded down to the closest level below it,
 * and below the lowest level the lowest one wins. */
static uint16_t stake_snap(const pb_config_t *cfg, pb_game_id_t game, uint16_t stake)
{
    uint16_t lowest = pb_config_stake(cfg, game, 0);
    if (stake == 0) {
        return lowest; /* omitted means "this game's cheapest table" */
    }
    uint16_t pick = lowest;
    for (uint8_t i = 0; i < PB_STAKE_LEVELS; i++) {
        uint16_t level = pb_config_stake(cfg, game, i);
        if (level == stake) {
            return stake;
        }
        if (level <= stake && level > pick) {
            pick = level;
        }
    }
    return pick;
}

uint8_t pb_lobby_create_room(pb_lobby_t *l, uint8_t conn, pb_game_id_t game, uint8_t seats,
                             uint16_t stake)
{
    if (!l || conn >= PB_MAX_CONNS || !l->conns[conn].used) {
        return 0xFF;
    }
    if (l->conns[conn].room != 0xFF) {
        return 0xFF;
    }
    if (!pb_game_available(game) || game >= PB_GAME_COUNT || !l->cfg.game_enabled[game]) {
        return 0xFF;
    }
    uint8_t mn, mx;
    pb_game_seat_range(game, &mn, &mx);
    if (seats < mn || seats > mx) {
        seats = pb_game_default_seats(game);
    }
    uint8_t limit = l->cfg.max_rooms < 1 ? 1 : l->cfg.max_rooms;
    if (limit > PB_MAX_ROOMS) {
        limit = PB_MAX_ROOMS;
    }
    uint8_t used = pb_lobby_room_count(l);
    if (used >= limit) {
        return 0xFF;
    }
    for (uint8_t i = 0; i < PB_MAX_ROOMS; i++) {
        pb_room_t *r = &l->rooms[i];
        if (r->used) {
            continue;
        }
        room_reset(r);
        r->used = true;
        r->game = game;
        r->seats = seats;
        r->stake = stake_snap(&l->cfg, game, stake);
        r->state = PB_ROOM_WAITING;
        r->host_seat = 0;
        pb_room_seat_t *host = &r->seat[0];
        memset(host, 0, sizeof(*host));
        host->occupied = true;
        host->connected = true;
        host->conn = conn;
        host->ready = true;
        copy_name(host->name, sizeof(host->name), l->conns[conn].name);
        l->conns[conn].room = r->id;
        l->conns[conn].seat = 0;
        room_recount(r);
        return r->id;
    }
    return 0xFF;
}

bool pb_lobby_join_room(pb_lobby_t *l, uint8_t conn, uint8_t room_id, const char **err)
{
    if (err) {
        *err = NULL;
    }
    if (!l || conn >= PB_MAX_CONNS || !l->conns[conn].used) {
        if (err) {
            *err = "连接无效";
        }
        return false;
    }
    if (room_id >= PB_MAX_ROOMS || !l->rooms[room_id].used) {
        if (err) {
            *err = "房间不存在";
        }
        return false;
    }
    pb_room_t *r = &l->rooms[room_id];
    if (l->conns[conn].room == room_id) {
        return true; /* already seated */
    }
    if (l->conns[conn].room != 0xFF) {
        /* Switching tables is allowed while the current room is not in a hand;
         * a running hand must be left explicitly so nobody loses a seat by
         * accident. */
        pb_room_t *cur = room_of_conn(l, conn);
        if (cur && cur->state == PB_ROOM_PLAYING) {
            if (err) {
                *err = "游戏进行中，请先离开当前房间";
            }
            return false;
        }
        uint8_t old_room = l->conns[conn].room;
        uint8_t old_seat = l->conns[conn].seat;
        l->conns[conn].room = 0xFF;
        l->conns[conn].seat = 0xFF;
        if (cur) {
            memset(&cur->seat[old_seat], 0, sizeof(cur->seat[old_seat]));
            if (cur->state == PB_ROOM_CONFIRM_ROBOTS) {
                cur->state = PB_ROOM_WAITING;
                cur->confirm_deadline_ms = 0;
                cur->confirm_armed = false;
            }
            room_recount(cur);
            /* The vacated room stays open (even with no humans left) so the
             * player can come back to it; it is reused by the next create. */
            pb_lobby_sync(l, old_room);
        }
    }
    if (r->state != PB_ROOM_WAITING) {
        if (err) {
            *err = r->state == PB_ROOM_SETTLED ? "本局已结束，等待房主再开一局" : "房间已开局";
        }
        return false;
    }
    uint8_t seat = room_free_seat(r);
    if (seat == 0xFF) {
        if (err) {
            *err = "房间已满";
        }
        return false;
    }
    pb_room_seat_t *p = &r->seat[seat];
    memset(p, 0, sizeof(*p));
    p->occupied = true;
    p->connected = true;
    p->conn = conn;
    copy_name(p->name, sizeof(p->name), l->conns[conn].name);
    l->conns[conn].room = room_id;
    l->conns[conn].seat = seat;
    room_recount(r);
    pb_lobby_sync(l, room_id);
    sync_all(l);
    return true;
}

void pb_lobby_close_room(pb_lobby_t *l, uint8_t room_id, const char *reason)
{
    if (!l || room_id >= PB_MAX_ROOMS || !l->rooms[room_id].used) {
        return;
    }
    pb_room_t *r = &l->rooms[room_id];
    for (uint8_t s = 0; s < PB_MAX_SEATS; s++) {
        pb_room_seat_t *p = &r->seat[s];
        if (!p->occupied || p->robot) {
            continue;
        }
        if (p->conn == 0xFF || p->conn >= PB_MAX_CONNS) {
            continue;
        }
        pb_json_t j = msg_begin(l);
        pb_json_obj_open(&j);
        pb_json_key(&j, "t");
        pb_json_str(&j, "roomClosed");
        pb_json_key(&j, "message");
        pb_json_str(&j, reason ? reason : "房间已关闭");
        pb_json_obj_close(&j);
        if (l->conns[p->conn].used) {
            msg_send(l, p->conn, &j);
            l->conns[p->conn].room = 0xFF;
            l->conns[p->conn].seat = 0xFF;
        }
    }
    r->used = false;
    r->state = PB_ROOM_EMPTY;
    r->host_seat = 0xFF;
    sync_all(l);
}

void pb_lobby_leave_room(pb_lobby_t *l, uint8_t conn)
{
    if (!l || conn >= PB_MAX_CONNS || !l->conns[conn].used) {
        return;
    }
    pb_room_t *r = room_of_conn(l, conn);
    if (!r) {
        l->conns[conn].room = 0xFF;
        l->conns[conn].seat = 0xFF;
        return;
    }
    uint8_t room_id = l->conns[conn].room;
    uint8_t seat = l->conns[conn].seat;
    l->conns[conn].room = 0xFF;
    l->conns[conn].seat = 0xFF;

    if (r->state == PB_ROOM_PLAYING) {
        /* Leaving mid-hand: a robot takes over the seat so the others can
         * finish the hand; the score and the name stay with the seat. */
        room_seat_to_robot(r, seat);
    } else {
        memset(&r->seat[seat], 0, sizeof(r->seat[seat]));
    }
    room_recount(r);
    if (r->human_count == 0) {
        if (r->state == PB_ROOM_PLAYING) {
            /* The hand keeps running with robots only; it is settled and the
             * record stored before the room is recycled by the tick loop. */
            pb_lobby_sync(l, room_id);
            return;
        }
        pb_lobby_close_room(l, room_id, "房间已关闭：所有玩家已离开");
        return;
    }
    pb_lobby_sync(l, room_id);
    sync_all(l);
}

bool pb_lobby_set_ready(pb_lobby_t *l, uint8_t conn, bool ready, const char **err)
{
    if (err) {
        *err = NULL;
    }
    pb_room_t *r = room_of_conn(l, conn);
    if (!r) {
        if (err) {
            *err = "你不在房间中";
        }
        return false;
    }
    if (r->state != PB_ROOM_WAITING) {
        if (err) {
            *err = "当前不能改变准备状态";
        }
        return false;
    }
    uint8_t seat = l->conns[conn].seat;
    r->seat[seat].ready = ready;
    room_recount(r);
    pb_lobby_sync(l, r->id);
    return true;
}

static uint8_t room_needed_robots(const pb_room_t *r)
{
    uint8_t empty = 0;
    for (uint8_t s = 0; s < r->seats; s++) {
        if (!r->seat[s].occupied) {
            empty++;
        }
    }
    return empty;
}

bool pb_lobby_start(pb_lobby_t *l, uint8_t conn, const char **err)
{
    if (err) {
        *err = NULL;
    }
    pb_room_t *r = room_of_conn(l, conn);
    if (!r) {
        if (err) {
            *err = "你不在房间中";
        }
        return false;
    }
    if (r->host_seat != l->conns[conn].seat) {
        if (err) {
            *err = "只有房主可以开始游戏";
        }
        return false;
    }
    if (r->state == PB_ROOM_PLAYING) {
        if (err) {
            *err = "游戏正在进行";
        }
        return false;
    }
    if (r->state == PB_ROOM_CONFIRM_ROBOTS) {
        if (err) {
            *err = "正在等待其他玩家确认机器人加入";
        }
        return false;
    }
    if (r->state == PB_ROOM_SETTLED) {
        /* Rematch: the same table continues. Robots were already on the table
         * for this room, so the confirmation dialog is not repeated; everybody
         * stays seated and ready. */
        room_remove_robots(r);
        for (uint8_t s = 0; s < PB_MAX_SEATS; s++) {
            r->seat[s].ready = r->seat[s].occupied;
            r->seat[s].strikes = 0;
        }
        r->state = PB_ROOM_WAITING;
        room_recount(r);
        if (r->human_count == 0) {
            if (err) {
                *err = "没有玩家";
            }
            return false;
        }
        const char *e = NULL;
        if (!room_begin_hand(l, r, &e)) {
            if (err) {
                *err = e;
            }
            return false;
        }
        pb_lobby_sync(l, r->id);
        return true;
    }
    if (r->human_count == 0) {
        if (err) {
            *err = "没有玩家";
        }
        return false;
    }
    /* Pressing start is an implicit ready for the host: a solo host must be
     * able to open the robot confirmation dialog without a second tap. */
    if (r->host_seat < r->seats && r->seat[r->host_seat].occupied &&
        !r->seat[r->host_seat].robot) {
        r->seat[r->host_seat].ready = true;
        room_recount(r);
    }
    if (r->ready_count < r->human_count) {
        if (err) {
            *err = "还有玩家未准备";
        }
        return false;
    }
    uint8_t need_robots = room_needed_robots(r);
    if (need_robots == 0) {
        const char *e = NULL;
        if (!room_begin_hand(l, r, &e)) {
            if (err) {
                *err = e;
            }
            return false;
        }
        pb_lobby_sync(l, r->id);
        return true;
    }
    if (!l->cfg.robots_enabled) {
        if (err) {
            *err = "人数不足，且服务器未启用机器人";
        }
        return false;
    }
    if (!l->cfg.robot_confirm_required) {
        const char *e = NULL;
        if (!room_begin_hand(l, r, &e)) {
            if (err) {
                *err = e;
            }
            return false;
        }
        pb_lobby_sync(l, r->id);
        return true;
    }
    /* Ask every human. */
    r->state = PB_ROOM_CONFIRM_ROBOTS;
    r->confirm_yes = 0;
    r->confirm_no = 0;
    r->confirm_mask = 0;
    /* Start the window now so the first "room" frame already carries a useful
     * countdown. The absolute deadline is re-anchored at the first tick because
     * before that `now_ms` is only the caller's staging clock, not the device
     * clock the tick loop will use. */
    r->confirm_deadline_ms = l->now_ms + PB_CONFIRM_WINDOW_MS;
    r->confirm_armed = true;
    for (uint8_t s = 0; s < r->seats; s++) {
        if (r->seat[s].occupied && !r->seat[s].robot && r->seat[s].conn < PB_MAX_CONNS) {
            char text[96];
            snprintf(text, sizeof(text), "人数不足，房主请求加入 %u 个机器人，请确认",
                     (unsigned)need_robots);
            msg_toast(l, r->seat[s].conn, text);
        }
    }
    pb_lobby_sync(l, r->id);
    return true;
}

bool pb_lobby_vote_robots(pb_lobby_t *l, uint8_t conn, bool accept, const char **err)
{
    if (err) {
        *err = NULL;
    }
    pb_room_t *r = room_of_conn(l, conn);
    if (!r || r->state != PB_ROOM_CONFIRM_ROBOTS) {
        if (err) {
            *err = "没有待确认的机器人请求";
        }
        return false;
    }
    uint8_t seat = l->conns[conn].seat;
    if (seat >= r->seats) {
        if (err) {
            *err = "座位无效";
        }
        return false;
    }
    /* One vote per seat. Counting presses instead let a single player fill the
     * quota on their own and start the hand while the others never answered. */
    uint8_t bit = (uint8_t)(1u << seat);
    if (r->confirm_mask & bit) {
        return true; /* already counted; the repeat changes nothing */
    }
    r->confirm_mask |= bit;
    if (accept) {
        r->confirm_yes++;
    } else {
        r->confirm_no++;
        /* A single refusal cancels the request, no silent robot fill. */
        r->state = PB_ROOM_WAITING;
        r->confirm_deadline_ms = 0;
        r->confirm_armed = false;
        for (uint8_t s = 0; s < r->seats; s++) {
            if (r->seat[s].occupied && !r->seat[s].robot && r->seat[s].conn < PB_MAX_CONNS) {
                msg_toast(l, r->seat[s].conn, "有玩家不同意，已取消机器人加入");
            }
        }
        pb_lobby_sync(l, r->id);
        return true;
    }
    uint8_t humans = r->human_count;
    if (r->confirm_yes >= humans) {
        const char *e = NULL;
        if (!room_begin_hand(l, r, &e)) {
            if (err) {
                *err = e;
            }
            return false;
        }
        r->confirm_deadline_ms = 0;
        r->confirm_armed = false;
        pb_lobby_sync(l, r->id);
    }
    return true;
}

bool pb_lobby_rematch(pb_lobby_t *l, uint8_t conn, const char **err)
{
    return pb_lobby_start(l, conn, err);
}

bool pb_lobby_action(pb_lobby_t *l, uint8_t conn, const char *type, pb_cards_t cards,
                     const pb_tiles_t *tiles, uint8_t value, const char **err)
{
    if (err) {
        *err = NULL;
    }
    pb_room_t *r = room_of_conn(l, conn);
    if (!r) {
        if (err) {
            *err = "你不在房间中";
        }
        return false;
    }
    if (r->state != PB_ROOM_PLAYING) {
        if (err) {
            *err = "当前不在游戏中";
        }
        return false;
    }
    uint8_t seat = l->conns[conn].seat;
    /* The engine writes an English reason into `err`; hand the player the
     * Chinese one instead of leaking the rule code's wording to the phone. */
    const char *why = NULL;
    if (!pb_game_action(&r->game_state, seat, type, cards, tiles, value, &why)) {
        if (err) {
            *err = reason_zh(why);
        }
        return false;
    }
    r->seat[seat].strikes = 0;
    r->turn_deadline_ms = 0;
    r->robot_deadline_ms = 0;
    if (pb_game_over(&r->game_state)) {
        room_settle(l, r);
        return true;
    }
    pb_lobby_sync(l, r->id);
    return true;
}

/* --------------------------------------------------------------------------
 * Settlement
 * -------------------------------------------------------------------------- */

static void room_settle(pb_lobby_t *l, pb_room_t *r)
{
    if (r->state != PB_ROOM_PLAYING) {
        return;
    }
    r->state = PB_ROOM_SETTLED;

    int32_t deltas[PB_MAX_SEATS];
    uint8_t order[PB_MAX_SEATS];
    uint8_t places[PB_MAX_SEATS];
    for (uint8_t s = 0; s < r->seats; s++) {
        deltas[s] = pb_game_score(&r->game_state, s);
        r->seat[s].last_delta = deltas[s];
        r->seat[s].score += deltas[s];
        order[s] = s;
    }
    /* The game's own finish order decides the places whenever it has one: in
     * Guandan the winning pair scores the same as its opponents and the first
     * player out is not always the top scorer, so ranking by delta handed the
     * win to the wrong seat (and split a winning team). Zhajinhua and Niu Niu
     * have no ranking of their own and fall back to the score. */
    if (pb_game_places(&r->game_state, places)) {
        /* All zero means the round produced no result at all (a Mahjong draw):
         * keep place 0 so nobody is shown a rank and the leaderboard credits no
         * victory. Turning it into "last place" would still name a winner. */
        bool ranked = false;
        for (uint8_t s = 0; s < r->seats; s++) {
            if (places[s] != 0) {
                ranked = true;
                break;
            }
        }
        for (uint8_t s = 0; s < r->seats; s++) {
            if (!ranked) {
                r->seat[s].place = 0;
            } else {
                r->seat[s].place = places[s] == 0 ? (uint8_t)(r->seats) : places[s];
            }
        }
    } else {
        /* Rank by this hand's delta, highest first (stable insertion sort). */
        for (int i = 1; i < r->seats; i++) {
            uint8_t key = order[i];
            int j = i - 1;
            while (j >= 0 && deltas[order[j]] < deltas[key]) {
                order[j + 1] = order[j];
                j--;
            }
            order[j + 1] = key;
        }
        for (int i = 0; i < r->seats; i++) {
            r->seat[order[i]].place = (uint8_t)(i + 1);
        }
    }

    /* Guandan carries the level the winning team reached into the next hand;
     * the match is over once a team passes A. */
    if (r->game == PB_GAME_GUANDAN && r->game_state.started) {
        r->gd_level_no = r->game_state.u.gd.level_no;
    }

    pb_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.game = (uint8_t)r->game;
    rec.player_count = r->seats;
    rec.winner_seat = pb_game_winner(&r->game_state);
    rec.rounds = (uint16_t)r->hands_played;
    /* Wall clock when the device has one; otherwise the monotonic clock keeps
     * the newest-first ordering intact and the UI shows a relative time. */
    rec.ended_at = l->wall_clock ? l->wall_clock : (uint32_t)(l->now_ms / 1000u);
    for (uint8_t s = 0; s < r->seats; s++) {
        copy_name(rec.players[s].name, PB_RECORD_NAME, r->seat[s].name);
        rec.players[s].score = deltas[s];
        /* A seat a human left mid-hand is played by a robot but is not a robot
         * seat: recording it as one made the leaderboard skip this hand's score
         * for a player who was dealt in and whose name is still on the seat. */
        rec.players[s].robot = r->seat[s].robot && !r->seat[s].departed;
        rec.players[s].place = r->seat[s].place;
    }
    pb_record_t *stored = pb_records_add(&l->records, &rec);
    if (stored && l->sink.recorded) {
        l->sink.recorded(l->sink.ctx, r->id, stored);
    }
    pb_lobby_sync(l, r->id);
}

/* --------------------------------------------------------------------------
 * Timers and robots
 * -------------------------------------------------------------------------- */

/* A seat is played by the robot when it is a robot, the player is offline, or
 * the player keeps missing turns (three strikes). */
static bool seat_autoplays(const pb_room_t *r, uint8_t seat)
{
    const pb_room_seat_t *s = &r->seat[seat];
    return s->robot || !s->connected || s->strikes >= PB_AUTOPLAY_STRIKES;
}

/* Play one seat on the lobby's behalf. A real robot may take the optional
 * reveals (欢乐斗地主 明牌); a seat the lobby covers for a human -- disconnected,
 * timed out, or left mid-hand (`departed`) -- may not, because a reveal would
 * put that player's private hand on the table without them asking for it. */
static bool room_play_for(pb_room_t *r, uint8_t seat, const char **reason)
{
    const pb_room_seat_t *s = &r->seat[seat];
    if (s->robot && !s->departed) {
        return pb_game_bot_action(&r->game_state, seat, reason);
    }
    return pb_game_bot_action_auto(&r->game_state, seat, reason);
}

static void room_step_bots(pb_lobby_t *l, pb_room_t *r)
{
    uint8_t guard = 0;
    while (r->state == PB_ROOM_PLAYING && guard++ < 12) {
        uint8_t cur = pb_game_current_seat(&r->game_state);
        if (cur == 0xFF || cur >= r->seats) {
            break;
        }
        if (!seat_autoplays(r, cur)) {
            break;
        }
        const char *reason = NULL;
        if (!room_play_for(r, cur, &reason)) {
            break;
        }
        if (pb_game_over(&r->game_state)) {
            room_settle(l, r);
            return;
        }
    }
    r->turn_deadline_ms = 0;
    r->robot_deadline_ms = 0;
    pb_lobby_sync(l, r->id);
}

void pb_lobby_tick(pb_lobby_t *l, uint64_t now_ms)
{
    if (!l) {
        return;
    }
    l->now_ms = now_ms;
    for (int i = 0; i < PB_MAX_ROOMS; i++) {
        pb_room_t *r = &l->rooms[i];
        if (!r->used) {
            continue;
        }
        /* Release reconnection reservations that have expired. */
        for (uint8_t s = 0; s < r->seats; s++) {
            pb_room_seat_t *seat = &r->seat[s];
            if (!seat->occupied || seat->robot || seat->expire_ms == 0) {
                continue;
            }
            if (seat->connected) {
                seat->expire_ms = 0;
                continue;
            }
            if (now_ms < seat->expire_ms) {
                continue;
            }
            seat->expire_ms = 0;
            if (r->state == PB_ROOM_PLAYING) {
                /* The hand continues with a robot in that seat. The score and
                 * the name stay: the player was dealt in, and a bare
                 * room_add_robot() here used to wipe the room total to zero. */
                room_seat_to_robot(r, s);
            } else {
                memset(seat, 0, sizeof(*seat));
            }
            room_recount(r);
            if (r->state != PB_ROOM_PLAYING && r->human_count == 0) {
                /* Every human is gone: recycle the room instead of leaving an
                 * empty table behind. */
                pb_lobby_close_room(l, r->id, "房间已关闭：没有玩家在线");
                break;
            }
            pb_lobby_sync(l, r->id);
        }
        if (!r->used) {
            continue; /* releasing an expired seat closed the room */
        }
        /* Empty-room sweep. A table nobody is online at cannot be played, and
         * a table nobody returns to keeps one of the two room slots forever.
         * The timer only runs while no human is connected; a player who comes
         * back through the reconnect window resets it. */
        uint8_t online = 0;
        for (uint8_t s = 0; s < r->seats; s++) {
            const pb_room_seat_t *seat = &r->seat[s];
            if (seat->occupied && !seat->robot && seat->connected) {
                online++;
            }
        }
        if (online == 0 && r->state != PB_ROOM_PLAYING) {
            if (r->empty_since_ms == 0) {
                r->empty_since_ms = now_ms;
            } else if (now_ms - r->empty_since_ms >= PB_EMPTY_ROOM_TTL_MS) {
                pb_lobby_close_room(l, r->id, "房间已关闭：长时间没有玩家");
                continue;
            }
        } else {
            r->empty_since_ms = 0;
        }
        if (r->state == PB_ROOM_PLAYING) {
            if (pb_game_over(&r->game_state)) {
                room_settle(l, r);
                continue;
            }
            uint8_t cur = pb_game_current_seat(&r->game_state);
            if (cur == 0xFF || cur >= r->seats) {
                room_settle(l, r);
                continue;
            }
            const bool robot_turn = r->seat[cur].robot || !r->seat[cur].connected ||
                                    r->seat[cur].strikes >= PB_AUTOPLAY_STRIKES;
            if (robot_turn) {
                if (r->robot_deadline_ms == 0) {
                    r->robot_deadline_ms = now_ms + PB_ROBOT_DELAY_MS;
                } else if (now_ms >= r->robot_deadline_ms) {
                    room_step_bots(l, r);
                }
                continue;
            }
            uint64_t limit = room_turn_total_ms(l);
            if (r->turn_deadline_ms == 0) {
                r->turn_deadline_ms = now_ms + limit;
            } else if (now_ms >= r->turn_deadline_ms) {
                /* Timeout: the robot plays for the absent player. */
                r->seat[cur].strikes++;
                const char *reason = NULL;
                room_play_for(r, cur, &reason);
                r->turn_deadline_ms = 0;
                r->robot_deadline_ms = 0;
                if (pb_game_over(&r->game_state)) {
                    room_settle(l, r);
                } else {
                    pb_lobby_sync(l, r->id);
                }
            }
            continue;
        }
        if (r->state == PB_ROOM_CONFIRM_ROBOTS) {
            if (r->confirm_armed) {
                /* First tick since the request: switch from the staging clock
                 * to `now_ms` so the countdown matches the real device clock. */
                r->confirm_deadline_ms = now_ms + PB_CONFIRM_WINDOW_MS;
                r->confirm_armed = false;
            } else if (now_ms >= r->confirm_deadline_ms) {
                r->state = PB_ROOM_WAITING;
                r->confirm_deadline_ms = 0;
                r->confirm_armed = false;
                for (uint8_t s = 0; s < r->seats; s++) {
                    if (r->seat[s].occupied && !r->seat[s].robot &&
                        r->seat[s].conn < PB_MAX_CONNS) {
                        msg_toast(l, r->seat[s].conn, "机器人确认超时，已取消");
                    }
                }
                pb_lobby_sync(l, r->id);
            }
        }
    }
}

/* --------------------------------------------------------------------------
 * Hints, stats, leaderboard
 * -------------------------------------------------------------------------- */

void pb_lobby_hint(pb_lobby_t *l, uint8_t conn, char *out, size_t cap)
{
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_arr_open(&j);
    pb_room_t *r = room_of_conn(l, conn);
    if (r && r->state == PB_ROOM_PLAYING) {
        uint8_t seat = l->conns[conn].seat;
        pb_hint_t plays[24];
        int n = pb_game_hint(&r->game_state, seat, plays, 24);
        for (int i = 0; i < n; i++) {
            pb_json_obj_open(&j);
            pb_json_key(&j, "type");
            pb_json_str(&j, plays[i].type);
            pb_json_key(&j, "cards");
            pb_json_arr_open(&j);
            for (int c = 0; c < plays[i].count; c++) {
                pb_json_int(&j, plays[i].ids[c]);
            }
            pb_json_arr_close(&j);
            pb_json_obj_close(&j);
        }
    }
    pb_json_arr_close(&j);
}

void pb_lobby_stats_json(const pb_lobby_t *l, char *out, size_t cap)
{
    int clients = 0;
    for (int c = 0; c < PB_MAX_CONNS; c++) {
        if (l->conns[c].used) {
            clients++;
        }
    }
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_obj_open(&j);
    pb_json_key(&j, "rooms");
    pb_json_arr_open(&j);
    for (int i = 0; i < PB_MAX_ROOMS; i++) {
        if (!l->rooms[i].used) {
            continue;
        }
        pb_json_obj_open(&j);
        pb_json_key(&j, "id");
        pb_json_int(&j, l->rooms[i].id);
        pb_json_key(&j, "state");
        pb_json_str(&j, room_state_name(l->rooms[i].state));
        pb_json_key(&j, "game");
        pb_json_str(&j, pb_game_slug(l->rooms[i].game));
        pb_json_key(&j, "humans");
        pb_json_int(&j, l->rooms[i].human_count);
        pb_json_key(&j, "robots");
        pb_json_int(&j, l->rooms[i].robot_count);
        pb_json_key(&j, "handsPlayed");
        pb_json_int(&j, l->rooms[i].hands_played);
        pb_json_obj_close(&j);
    }
    pb_json_arr_close(&j);
    pb_json_key(&j, "clients");
    pb_json_int(&j, clients);
    pb_json_key(&j, "records");
    pb_json_int(&j, pb_records_count(&l->records));
    pb_json_key(&j, "roomsUsed");
    pb_json_int(&j, pb_lobby_room_count(l));
    pb_json_obj_close(&j);
}

void pb_lobby_leaderboard_json(const pb_lobby_t *l, char *out, size_t cap, int max, int window)
{
    if (max <= 0 || max > 32) {
        max = 10;
    }
    if (window <= 0) {
        window = 50;
    }
    pb_leaderboard_entry_t entries[32];
    int n = pb_leaderboard_build(&l->records, entries, max, window);
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_arr_open(&j);
    for (int i = 0; i < n; i++) {
        pb_json_mark_t mark;
        pb_json_save(&j, &mark);
        pb_json_obj_open(&j);
        pb_json_key(&j, "name");
        pb_json_str(&j, entries[i].name);
        pb_json_key(&j, "score");
        pb_json_int(&j, entries[i].total_score);
        pb_json_key(&j, "matches");
        pb_json_int(&j, entries[i].matches);
        pb_json_key(&j, "wins");
        pb_json_int(&j, entries[i].wins);
        pb_json_obj_close(&j);
        if (j.overflow) {
            /* Keep the array valid: a half-written entry is worse than a
             * shorter leaderboard. */
            pb_json_restore(&j, &mark);
            break;
        }
    }
    pb_json_arr_close(&j);
}

/* --------------------------------------------------------------------------
 * Record maintenance
 * -------------------------------------------------------------------------- */

int pb_lobby_clear_player_records(pb_lobby_t *l, const char *name)
{
    if (!l) {
        return 0;
    }
    return pb_records_clear_player(&l->records, name);
}

void pb_lobby_record_names_json(const pb_lobby_t *l, char *out, size_t cap, int max)
{
    /* A party box never sees many distinct players; a small stack array keeps
     * the seen-set without an allocation. */
    enum { NAMES_MAX = 24 };
    if (!out || cap < 3) {
        /* Too small even for "[]": report nothing rather than half an array. */
        if (out && cap) {
            out[0] = '\0';
        }
        return;
    }
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_arr_open(&j);
    if (l && max > 0) {
        if (max > NAMES_MAX) {
            max = NAMES_MAX;
        }
        char seen[NAMES_MAX][PB_RECORD_NAME];
        int n = 0;
        /* Newest first, so a name that recently left the table comes first. */
        for (int i = l->records.count - 1; i >= 0 && n < max; i--) {
            const pb_record_t *rec =
                &l->records.items[(l->records.head + i) % PB_RECORD_CAPACITY];
            for (int p = 0; p < rec->player_count && n < max; p++) {
                const char *name = rec->players[p].name;
                if (rec->players[p].robot || name[0] == '\0') {
                    continue;
                }
                bool dup = false;
                for (int k = 0; k < n; k++) {
                    if (strcmp(seen[k], name) == 0) {
                        dup = true;
                        break;
                    }
                }
                if (dup) {
                    continue;
                }
                snprintf(seen[n], sizeof(seen[n]), "%s", name);
                pb_json_mark_t mark;
                pb_json_save(&j, &mark);
                pb_json_str(&j, name);
                if (j.overflow) {
                    /* This name did not fit: drop it whole so the array keeps
                     * its closing bracket and stays parseable. */
                    pb_json_restore(&j, &mark);
                    pb_json_arr_close(&j);
                    return;
                }
                n++;
            }
        }
    }
    pb_json_arr_close(&j);
}

void pb_lobby_apply_config(pb_lobby_t *l, const pb_config_t *cfg)
{
    if (!l || !cfg) {
        return;
    }
    pb_config_t next = *cfg;
    pb_config_validate(&next);
    l->cfg = next;
    /* Close rooms beyond the new limit, keeping the lowest ids. */
    uint8_t limit = l->cfg.max_rooms < 1 ? 1 : l->cfg.max_rooms;
    if (limit > PB_MAX_ROOMS) {
        limit = PB_MAX_ROOMS;
    }
    uint8_t kept = 0;
    for (int i = 0; i < PB_MAX_ROOMS; i++) {
        if (!l->rooms[i].used) {
            continue;
        }
        if (kept < limit) {
            kept++;
            continue;
        }
        pb_lobby_close_room(l, (uint8_t)i, "服务器配置已更改，房间被关闭");
    }
}
