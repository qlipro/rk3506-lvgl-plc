/* duel_engine.c —— ocgcore 无头对局引擎（dlopen 绑定）
 * 引擎线程跑 process() 循环；人类(P0)的交互请求上抛 UI 线程，人机(P1)用启发式自动应答。
 */
#define _GNU_SOURCE
#include "duel_engine.h"
#include "duel_data.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <dlfcn.h>
#include <unistd.h>

/* ---------------- ocgcore ABI（与 ocgapi.h 一致） ---------------- */
typedef struct cdt {
    uint32_t code, alias;
    uint16_t setcode[16];
    uint32_t type, level, attribute, race;
    int32_t attack, defense;
    uint32_t lscale, rscale, link_marker, rule_code;
} cdt;

static uint8_t *(*p_set_script_reader)(uint8_t *(*)(const char *, int *));
static void (*p_set_card_reader)(uint32_t (*)(uint32_t, cdt *));
static void (*p_set_message_handler)(uint32_t (*)(intptr_t, uint32_t));
static intptr_t (*p_create_duel)(uint_fast32_t);
static void (*p_start_duel)(intptr_t, uint32_t);
static void (*p_end_duel)(intptr_t);
static void (*p_set_player_info)(intptr_t, int32_t, int32_t, int32_t, int32_t);
static int32_t (*p_get_message)(intptr_t, uint8_t *);
static uint32_t (*p_process)(intptr_t);
static void (*p_new_card)(intptr_t, uint32_t, uint8_t, uint8_t, uint8_t, uint8_t, uint8_t);
static void (*p_set_responsei)(intptr_t, int32_t);
static void (*p_set_responseb)(intptr_t, uint8_t *);
static int32_t (*p_query_field_count)(intptr_t, uint8_t, uint8_t);
static int32_t (*p_query_field_card)(intptr_t, uint8_t, uint8_t, uint32_t, uint8_t *, int32_t);

/* ---------------- 常量（与 common.h 一致） ---------------- */
#define LOC_DECK 0x01
#define LOC_HAND 0x02
#define LOC_MZONE 0x04
#define LOC_SZONE 0x08
#define LOC_GRAVE 0x10
#define LOC_REMOVED 0x20
#define LOC_EXTRA 0x40
#define POS_FACEUP_ATTACK 0x1
#define POS_FACEDOWN_DEFENSE 0x8
#define POS_FACEUP_DEFENSE 0x4

#define PF_END 0x20000000u
#define PF_FLAG 0xf0000000u
#define PF_LEN 0x0fffffffu

#define M_RETRY 1
#define M_HINT 2
#define M_WIN 5
#define M_BATTLE 10
#define M_IDLE 11
#define M_EFFECTYN 12
#define M_YESNO 13
#define M_OPTION 14
#define M_CARD 15
#define M_CHAIN 16
#define M_PLACE 18
#define M_POSITION 19
#define M_TRIBUTE 20
#define M_COUNTER 22
#define M_SUM 23
#define M_DISFIELD 24
#define M_SORT 25
#define M_UNSELECT 26
#define M_CONFIRM_DECKTOP 30
#define M_CONFIRM_CARDS 31
#define M_SHUFFLE_DECK 32
#define M_SHUFFLE_HAND 33
#define M_SWAP_GRAVE 35
#define M_SHUFFLE_SET 36
#define M_REVERSE 37
#define M_DECK_TOP 38
#define M_SHUFFLE_EXTRA 39
#define M_NEW_TURN 40
#define M_NEW_PHASE 41
#define M_CONFIRM_EXTRATOP 42
#define M_MOVE 50
#define M_POS_CHANGE 53
#define M_SET 54
#define M_SWAP 55
#define M_FIELD_DIS 56
#define M_SUMMONING 60
#define M_SUMMONED 61
#define M_SPSUMMONING 62
#define M_SPSUMMONED 63
#define M_FLIPSUMMONING 64
#define M_FLIPSUMMONED 65
#define M_CHAINING 70
#define M_CHAINED 71
#define M_CHAIN_SOLVING 72
#define M_CHAIN_SOLVED 73
#define M_CHAIN_END 74
#define M_CHAIN_NEG 75
#define M_CHAIN_DIS 76
#define M_SELECTED 80
#define M_RANDOM_SELECTED 81
#define M_BECOME_TARGET 83
#define M_DRAW 90
#define M_DAMAGE 91
#define M_RECOVER 92
#define M_EQUIP 93
#define M_LPUPDATE 94
#define M_UNEQUIP 95
#define M_CARD_TARGET 96
#define M_CANCEL_TARGET 97
#define M_PAY_LP 100
#define M_ADD_COUNTER 101
#define M_REMOVE_COUNTER 102
#define M_ATTACK 110
#define M_BATTLE_MSG 111
#define M_ATTACK_DIS 112
#define M_DS_START 113
#define M_DS_END 114
#define M_MISSED 120
#define M_TOSS_COIN 130
#define M_TOSS_DICE 131
#define M_RPS 132
#define M_HAND_RES 133
#define M_ANN_RACE 140
#define M_ANN_ATTR 141
#define M_ANN_CARD 142
#define M_ANN_NUM 143
#define M_CARD_HINT 160
#define M_TAG_SWAP 161
#define M_RELOAD 162
#define M_AI_NAME 163
#define M_SHOW_HINT 164
#define M_PLAYER_HINT 165
#define M_MATCH_KILL 170
#define M_CUSTOM 180

/* ---------------- 全局状态 ---------------- */
static void *g_lib;
static intptr_t g_pduel;
static pthread_t g_th;
static volatile int g_running;
static volatile int g_stop;

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_req_cv = PTHREAD_COND_INITIALIZER;   /* 引擎等 UI 应答 */
static pthread_cond_t g_ans_cv = PTHREAD_COND_INITIALIZER;   /* UI 等引擎取走应答 */

static duel_snapshot g_snap;
static duel_request g_req;
static int g_req_version;
static int g_req_pending;        /* 1=等待人类应答 */
static int g_ans_ready;          /* 1=UI 已填好应答 */
static int g_ans_choice;         /* 单选应答 */
static int g_ans_multi[DUEL_MAX_CHOICES];
static int g_ans_multi_n;
static int g_ans_mode;           /* 0=choice 1=multi 2=cancel */
static int g_ai_turn;
/* 被 core 判为非法而 RETRY 的请求：保留原文以便重新上抛给玩家 */
static int g_pending_kind, g_pending_min, g_pending_max, g_pending_can;
static char g_pending_prompt[DUEL_PROMPT_LEN];
static int g_has_pending;
/* 上游做法：保存上一条"需要选择"的消息原始字节，RETRY 时重新解析（重建选项）。
 * core 的 MSG_RETRY 不带任何 payload，只有重放原消息才能恢复 choices。 */
static uint8_t g_last_sel_msg[0x2000];
static int     g_last_sel_len;
static int     g_last_sel_id;
static int     g_last_who;
static int g_last_kind_dbg, g_last_nch_dbg, g_last_min_dbg, g_last_max_dbg;
static char g_script_dir[256];

/* 卡表查找 */
static const duel_card_row *card_row(uint32_t code);

const char *duel_card_name(uint32_t code)
{
    const duel_card_row *r = card_row(code);
    return r ? r->name : "?";
}

uint32_t duel_card_type(uint32_t code)
{
    const duel_card_row *r = card_row(code);
    return r ? r->type : 0;
}
int32_t duel_card_atk(uint32_t code)
{
    const duel_card_row *r = card_row(code);
    return r ? (int32_t)r->atk : 0;
}
int32_t duel_card_def(uint32_t code)
{
    const duel_card_row *r = card_row(code);
    return r ? (int32_t)r->def : 0;
}
/* 0=怪兽 1=魔法 2=陷阱 3=未知 */
int duel_card_class(uint32_t code)
{
    uint32_t t = duel_card_type(code);
    if (t & 0x1u) return 0;
    if (t & 0x2u) return 1;
    if (t & 0x4u) return 2;
    return 3;
}
int duel_pos_facedown(uint8_t pos)
{
    return (pos & 0x8u) != 0 || (pos & 0x2u) != 0;  /* 里侧守 0x8 / 里侧攻 0x2 */
}

const char *duel_attr_name(int attr)
{
    switch (attr) {
    case 0x01: return "EARTH";
    case 0x02: return "WATER";
    case 0x04: return "FIRE";
    case 0x08: return "WIND";
    case 0x10: return "LIGHT";
    case 0x20: return "DARK";
    case 0x40: return "DIVINE";
    default: return "-";
    }
}

const char *duel_race_name(int race)
{
    switch (race) {
    case 0x1: return "Warrior";
    case 0x2: return "Spellcaster";
    case 0x4: return "Fairy";
    case 0x8: return "Fiend";
    case 0x10: return "Zombie";
    case 0x20: return "Machine";
    case 0x40: return "Aqua";
    case 0x80: return "Pyro";
    case 0x100: return "Rock";
    case 0x200: return "Winged Beast";
    case 0x400: return "Plant";
    case 0x800: return "Insect";
    case 0x1000: return "Thunder";
    case 0x2000: return "Dragon";
    case 0x4000: return "Beast";
    case 0x8000: return "Beast-Warrior";
    case 0x10000: return "Dinosaur";
    case 0x20000: return "Fish";
    case 0x40000: return "Sea Serpent";
    case 0x80000: return "Reptile";
    case 0x100000: return "Psychic";
    case 0x200000: return "Divine-Beast";
    default: return "-";
    }
}

void duel_card_get_info(uint32_t code, duel_card_info *out)
{
    memset(out, 0, sizeof *out);
    out->atk = -1; out->def = -1; out->level = -1;
    const duel_card_row *r = card_row(code);
    if (!r) { out->cls = 3; out->subtype = 13; return; }
    out->code = r->code;
    out->name = r->name;
    out->desc = r->desc;
    out->cls = duel_card_class(code);
    out->level = (int)r->level;
    out->attr = (int)r->attr;
    out->race = (int)r->race;
    uint32_t t = r->type;
    if (out->cls == 0) {
        out->atk = (int)r->atk;
        out->def = (int)r->def;
        if (t & 0x40u)       out->subtype = 3;   /* 融合 */
        else if (t & 0x2000u)out->subtype = 4;   /* 同调 */
        else if (t & 0x800000u) out->subtype = 5;/* 超量 */
        else if (t & 0x4000000u) out->subtype = 6;/* 连接 */
        else if (t & 0x80u)  out->subtype = 2;   /* 仪式 */
        else if (t & 0x10u)  out->subtype = 0;   /* 通常 */
        else                 out->subtype = 1;   /* 效果 */
    } else if (out->cls == 1) {
        if (t & 0x10000u)     out->subtype = 8;  /* 速攻 */
        else if (t & 0x20000u)out->subtype = 9;  /* 永续 */
        else if (t & 0x40000u)out->subtype = 10; /* 装备 */
        else if (t & 0x80000u)out->subtype = 11; /* 场地 */
        else                  out->subtype = 7;  /* 普通魔法 */
    } else if (out->cls == 2) {
        out->subtype = (t & 0x100000u) ? 12 : 13; /* 反击陷阱 / 普通陷阱 */
    }
}

const char *duel_subtype_name(const duel_card_info *ci)
{
    if (!ci) return "-";
    if (ci->cls == 0) {
        static const char *m[] = {"Normal","Effect","Ritual","Fusion","Synchro","Xyz","Link"};
        return (ci->subtype >= 0 && ci->subtype <= 6) ? m[ci->subtype] : "Monster";
    }
    if (ci->cls == 1) {
        static const char *s[] = {"Normal Spell","Quick-Play","Continuous","Equip","Field"};
        int i = ci->subtype - 7;
        return (i >= 0 && i <= 4) ? s[i] : "Spell";
    }
    if (ci->cls == 2) return (ci->subtype == 12) ? "Counter Trap" : "Normal Trap";
    return "-";
}

static const duel_card_row *card_row(uint32_t code)
{
    for (int i = 0; i < DUEL_CARD_COUNT; ++i)
        if (k_duel_cards[i].code == code)
            return &k_duel_cards[i];
    return NULL;
}

/* 脚本读取器（按需：core 只在注册卡/调用时读） */
static uint8_t *script_reader(const char *name, int *len)
{
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    char path[512];
    snprintf(path, sizeof path, "%s/%s", g_script_dir[0] ? g_script_dir : "/userdata/duel/script", base);
    FILE *f = fopen(path, "rb");
    if (!f) { *len = 0; return NULL; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); *len = 0; return NULL; }
    uint8_t *buf = malloc((size_t)n);
    if (!buf) { fclose(f); *len = 0; return NULL; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); *len = 0; return NULL; }
    fclose(f);
    *len = (int)n;
    return buf;
}

static uint32_t card_reader(uint32_t code, cdt *d)
{
    memset(d, 0, sizeof *d);
    const duel_card_row *r = card_row(code);
    if (!r) return 0;
    d->code = r->code; d->alias = r->alias; d->type = r->type;
    d->level = r->level; d->attribute = r->attr; d->race = r->race;
    d->attack = (int32_t)r->atk; d->defense = (int32_t)r->def;
    return 0;
}

static uint32_t msg_handler(intptr_t p, uint32_t t)
{
    (void)p; (void)t;
    return 0;
}

/* ---------------- 快照刷新（引擎线程内调用，持锁写） ---------------- */
/* LOCATION_* 是位掩码（0x01..0x40），不能当索引用 */
static const char *loc_name(int loc)
{
    if (loc & 0x01) return "Deck";
    if (loc & 0x02) return "Hand";
    if (loc & 0x04) return "MZone";
    if (loc & 0x08) return "SZone";
    if (loc & 0x10) return "Grave";
    if (loc & 0x20) return "RFG";
    if (loc & 0x40) return "Extra";
    if (loc & 0x80) return "Overlay";
    if (loc == 0)   return "-";
    return "?";
}

/* 追加一条动作日志（引擎线程调用，调用方已持锁） */
static void log_action(const char *fmt, ...)
{
    va_list ap;
    int slot = g_snap.log_n % DUEL_LOG_LINES;
    va_start(ap, fmt);
    vsnprintf(g_snap.log[slot], DUEL_LOG_LEN, fmt, ap);
    va_end(ap);
    g_snap.log_n++;
}

static void set_event(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_snap.event, sizeof g_snap.event, fmt, ap);
    va_end(ap);
}

/* 用 query_field_card 抓某一区域的卡（返回卡号列表） */
/* 按“格子”填充：out[i] = 第 i 格卡号（0=空），pos[i] = 该格位置字节。
 * query_field_card 对 mzone/szone 会为每格输出一条（空格是 LEN_EMPTY=4），
 * 所以下标天然等于格子序号。 */
static int snap_zone(uint8_t player, uint8_t loc, uint32_t *out, uint8_t *pos, int maxn)
{
    uint8_t buf[2048];
    memset(buf, 0, sizeof buf);
    int32_t n = p_query_field_card(g_pduel, player, loc, 0x1 | 0x2, buf, 0);
    if (n <= 0) return 0;
    int slot = 0;
    uint8_t *p = buf, *end = buf + n;
    while (p + 4 <= end && slot < maxn) {
        int32_t rec_len;
        memcpy(&rec_len, p, 4);
        if (rec_len == 4) {          /* LEN_EMPTY：空格 */
            out[slot] = 0;
            if (pos) pos[slot] = 0;
            slot++;
            p += 4;
            continue;
        }
        if (rec_len < 8 || p + rec_len > end) break;
        uint32_t flag;
        memcpy(&flag, p + 4, 4);
        uint32_t code = 0, loc_word = 0;
        if (flag & 0x1u) memcpy(&code, p + 8, 4);
        if (flag & 0x2u) memcpy(&loc_word, p + 12, 4);
        out[slot] = code;
        if (pos) pos[slot] = (uint8_t)((loc_word >> 24) & 0xff);
        slot++;
        p += rec_len;
    }
    return slot;
}

/* 查怪兽区：CODE|POSITION|ATTACK|DEFENSE，额外产出实时攻防。
 * 记录格式（每条）：len(4) flag(4) [code(4) if QUERY_CODE] [loc(4) if POSITION]
 *                                       [atk(4) if QUERY_ATTACK] [def(4) if QUERY_DEFENSE]
 * 注意 core 按 flag 位顺序写字段，见 card.cpp get_infos 的顺序：
 *   CODE → POSITION → ALIAS → TYPE → LEVEL ... → ATTACK → DEFENSE */
static int snap_zone_stat(uint8_t player, uint8_t loc, uint32_t *out, uint8_t *pos,
                          int32_t *atk, int32_t *def, int maxn)
{
    uint8_t buf[2048];
    memset(buf, 0, sizeof buf);
    /* QUERY_CODE(0x1)|QUERY_POSITION(0x2)|QUERY_ATTACK(0x100)|QUERY_DEFENSE(0x200) */
    int32_t n = p_query_field_card(g_pduel, player, loc, 0x1|0x2|0x100|0x200, buf, 0);
    if (n <= 0) return 0;
    int slot = 0;
    uint8_t *p = buf, *end = buf + n;
    while (p + 4 <= end && slot < maxn) {
        int32_t rec_len;
        memcpy(&rec_len, p, 4);
        if (rec_len == 4) {          /* 空格 */
            out[slot] = 0; if (pos) pos[slot] = 0;
            if (atk) atk[slot] = -1; if (def) def[slot] = -1;
            slot++; p += 4; continue;
        }
        if (rec_len < 8 || p + rec_len > end) break;
        uint32_t flag; memcpy(&flag, p + 4, 4);
        uint8_t *q = p + 8;
        uint32_t code = 0, loc_word = 0;
        if (flag & 0x1u)  { memcpy(&code, q, 4); q += 4; }
        if (flag & 0x2u)  { memcpy(&loc_word, q, 4); q += 4; }
        int32_t a = -1, d = -1;
        if (flag & 0x100u) { memcpy(&a, q, 4); q += 4; }
        if (flag & 0x200u) { memcpy(&d, q, 4); q += 4; }
        out[slot] = code;
        if (pos) pos[slot] = (uint8_t)((loc_word >> 24) & 0xff);
        if (atk) atk[slot] = a;
        if (def) def[slot] = d;
        slot++; p += rec_len;
    }
    return slot;
}

static void refresh_snapshot(void)
{
    g_snap.hand_n = snap_zone(0, LOC_HAND, g_snap.hand, NULL, DUEL_MAX_HAND);
    /* 对手手牌只给数量（不泄露内容），牌堆两方都只给数量 */
    {
        int32_t oh = p_query_field_count(g_pduel, 1, LOC_HAND);
        int32_t od = p_query_field_count(g_pduel, 1, LOC_DECK);
        /* 对手手牌明细：按 position 判断是否被公开 */
        {
            uint32_t hc[DUEL_MAX_HAND]; uint8_t hp[DUEL_MAX_HAND];
            memset(hc, 0, sizeof hc); memset(hp, 0, sizeof hp);
            int hn = snap_zone(1, LOC_HAND, hc, hp, DUEL_MAX_HAND);
            g_snap.opp_hand_slots = hn;
            for (int i = 0; i < DUEL_MAX_HAND; ++i) {
                if (i < hn) {
                    /* POS_FACEUP = 0x5；(pos & 0x5)==0x1 或 0x4 视为表侧 */
                    int faceup = (hp[i] & 0x5) != 0 && !(hp[i] & 0x8);
                    g_snap.opp_hand_revealed[i] = faceup ? 1 : 0;
                    g_snap.opp_hand[i] = faceup ? hc[i] : 0;
                } else {
                    g_snap.opp_hand_revealed[i] = 0;
                    g_snap.opp_hand[i] = 0;
                }
            }
        }
        int32_t md = p_query_field_count(g_pduel, 0, LOC_DECK);
        g_snap.opp_hand_n = oh > 0 ? oh : 0;
        g_snap.opp_deck_n = od > 0 ? od : 0;
        g_snap.my_deck_n  = md > 0 ? md : 0;
    }
    g_snap.mz_n[0] = snap_zone_stat(0, LOC_MZONE, g_snap.mz[0], g_snap.mz_pos[0], g_snap.mz_atk[0], g_snap.mz_def[0], DUEL_MAX_MZONE);
    g_snap.mz_n[1] = snap_zone_stat(1, LOC_MZONE, g_snap.mz[1], g_snap.mz_pos[1], g_snap.mz_atk[1], g_snap.mz_def[1], DUEL_MAX_MZONE);
    g_snap.sz_n[0] = snap_zone(0, LOC_SZONE, g_snap.sz[0], g_snap.sz_pos[0], DUEL_MAX_SZONE);
    g_snap.sz_n[1] = snap_zone(1, LOC_SZONE, g_snap.sz[1], g_snap.sz_pos[1], DUEL_MAX_SZONE);

    /* 墓地 / 除外 / 额外 / 主卡组：数量 + 顶上那张（墓地与除外是公开区） */
    for (int p = 0; p < 2; ++p) {
        uint32_t tmp[2];
        int n;
        n = snap_zone(p, LOC_GRAVE, tmp, NULL, 1);
        /* snap_zone 从区首返回；墓地"最上面"是最后一张，改用整区扫描取末项 */
        n = p_query_field_count(g_pduel, p, LOC_GRAVE);
        g_snap.grave_n[p] = n > 0 ? n : 0;
        g_snap.grave_top[p] = 0;
        memset(g_snap.grave_list[p], 0, sizeof g_snap.grave_list[p]);
        if (n > 0) {
            uint32_t g[DUEL_PILE_MAX];
            int m = snap_zone(p, LOC_GRAVE, g, NULL, DUEL_PILE_MAX);
            if (m > 0) {
                g_snap.grave_top[p] = g[m - 1];
                memcpy(g_snap.grave_list[p], g, sizeof(uint32_t) * m);
            }
        }
        n = p_query_field_count(g_pduel, p, LOC_REMOVED);
        g_snap.removed_n[p] = n > 0 ? n : 0;
        g_snap.removed_top[p] = 0;
        memset(g_snap.removed_list[p], 0, sizeof g_snap.removed_list[p]);
        memset(g_snap.removed_list_pos[p], 0, sizeof g_snap.removed_list_pos[p]);
        if (n > 0) {
            uint32_t r[DUEL_PILE_MAX]; uint8_t rp[DUEL_PILE_MAX];
            int m = snap_zone(p, LOC_REMOVED, r, rp, DUEL_PILE_MAX);
            if (m > 0) {
                g_snap.removed_top[p] = r[m - 1];
                memcpy(g_snap.removed_list[p], r, sizeof(uint32_t) * m);
                memcpy(g_snap.removed_list_pos[p], rp, sizeof(uint8_t) * m);
            }
        }
        n = p_query_field_count(g_pduel, p, LOC_EXTRA);
        g_snap.extra_n[p] = n > 0 ? n : 0;
        n = p_query_field_count(g_pduel, p, LOC_DECK);
        g_snap.deck_n[p] = n > 0 ? n : 0;
    }
    g_snap.version++;
}

/* 从卡号生成显示名（"Card Name (ATK/DEF)" 之类留 UI 处理，这里只给名） */
static void label_card(char *out, size_t n, uint32_t code)
{
    const duel_card_row *r = card_row(code);
    if (r) snprintf(out, n, "%s", r->name);
    else snprintf(out, n, "#%u", code);
}

/* ---------------- 应答：UI -> 引擎 ---------------- */
static void wait_for_answer(void)
{
    pthread_mutex_lock(&g_mtx);
    while (!g_ans_ready && !g_stop) pthread_cond_wait(&g_req_cv, &g_mtx);
    pthread_mutex_unlock(&g_mtx);
}

/* AI 自动选择：按 kind 与 respi 语义挑一个 */
static int g_ai_variant;   /* 重试计数：AI 每次重试换一组选择 */

static void ai_autoselect(int kind)
{
    int pick = -1;
    if (kind == DUEL_REQ_IDLE) {
        /* 优先级: 发动(5) > 召唤(0) > 盖怪(3) > 盖魔陷(4) > 战阶(6) > 结束(7) */
        const int order[] = {5, 0, 3, 4, 6, 7};
        for (int oi = 0; oi < 6 && pick < 0; ++oi)
            for (int i = 0; i < g_req.nchoices; ++i)
                if ((g_req.choices[i].respi & 0xffff) == order[oi]) { pick = i; break; }
    } else if (kind == DUEL_REQ_BATTLE) {
        /* 攻击(1) > 发动(0) > M2(2) > 结束(3) */
        const int order[] = {1, 0, 2, 3};
        for (int oi = 0; oi < 4 && pick < 0; ++oi)
            for (int i = 0; i < g_req.nchoices; ++i)
                if ((g_req.choices[i].respi & 0xffff) == order[oi]) { pick = i; break; }
    } else if (kind == DUEL_REQ_CHAIN) {
        for (int i = 0; i < g_req.nchoices; ++i)
            if (g_req.choices[i].respi == -1) { pick = i; break; }
        if (pick < 0) pick = 0;
    } else if (kind == DUEL_REQ_YESNO) {
        pick = 0; /* Yes */
    } else if (kind == DUEL_REQ_OPTION || kind == DUEL_REQ_POSITION) {
        pick = 0;
    } else {
        pick = 0;
    }
    if (pick < 0) pick = 0;

    if (kind == DUEL_REQ_UNSELECT) {
        /* UNSELECT 逐张询问：每次提交 1 张（选第一个未选中的） */
        g_ans_mode = 1;
        g_ans_multi_n = 1;
        g_ans_multi[0] = 0;
        g_ans_ready = 1;
        return;
    }
    if (kind == DUEL_REQ_TRIBUTE) {
        /* 祭品：按 release_param 累加到 >= min（上游 CheckSelectTribute 语义） */
        int need = g_req.min > 0 ? g_req.min : 1;
        int base = g_req.nchoices > 0 ? (g_ai_variant % g_req.nchoices) : 0;
        int sum = 0, n = 0;
        for (int i = 0; i < g_req.nchoices && sum < need; ++i) {
            int ci = (base + i) % g_req.nchoices;
            int rp = g_req.choices[ci].release_param; if (rp <= 0) rp = 1;
            g_ans_multi[n++] = ci;
            sum += rp;
        }
        g_ans_mode = 1; g_ans_multi_n = n;
        g_ans_ready = 1;
        return;
    }
    if (kind == DUEL_REQ_CARD || kind == DUEL_REQ_TRIBUTE ||
        kind == DUEL_REQ_UNSELECT || kind == DUEL_REQ_PLACE) {
        int need = g_req.min > 0 ? g_req.min : 1;
        /* 重试多次仍不通过：改为尽可能选满（兜底，避免无限循环） */
        if (g_ai_variant > 3) {
            need = g_req.max > 0 ? g_req.max : g_req.nchoices;
            if (need > g_req.nchoices) need = g_req.nchoices;
        }
        if (need > g_req.nchoices) need = g_req.nchoices;
        g_ans_mode = 1;
        g_ans_multi_n = need;
        /* 以 variant 为起点轮转，避免重试时反复提交同一非法组合 */
        int base = g_req.nchoices > 0 ? (g_ai_variant % g_req.nchoices) : 0;
        for (int i = 0; i < need; ++i)
            g_ans_multi[i] = g_req.nchoices > 0 ? (base + i) % g_req.nchoices : 0;
    } else {
        g_ans_mode = 0;
        g_ans_choice = pick;
    }
    g_ans_ready = 1;
}

/* 请求操作：AI 自动应答；人类则唤醒 UI 并等待 */
static void post_request(int kind, int min, int max, int cancelable, const char *prompt)
{
    pthread_mutex_lock(&g_mtx);
    g_req.kind = kind;
    g_req.min = min;
    g_req.max = max;
    g_req.cancelable = cancelable;
    g_req.allow_ok = 1;
    snprintf(g_req.prompt, sizeof g_req.prompt, "%s", prompt);
    g_req.active = 1;
    g_req_version++;
    g_last_kind_dbg = kind; g_last_nch_dbg = g_req.nchoices; g_last_min_dbg = min; g_last_max_dbg = max;
    g_pending_kind = kind; g_pending_min = min; g_pending_max = max; g_pending_can = cancelable;
    if (getenv("DUEL_REQLOG")) fprintf(stderr, "[POST] kind=%d min=%d max=%d can=%d nch=%d ai=%d '%s'\n", kind, min, max, cancelable, g_req.nchoices, g_ai_turn, prompt);
    g_ans_ready = 0;
    if (g_ai_turn) {
        ai_autoselect(kind);
        g_req.active = 0;
        pthread_mutex_unlock(&g_mtx);
        return;
    }
    g_req_pending = 1;
    pthread_cond_broadcast(&g_req_cv);
    while (!g_ans_ready && !g_stop) pthread_cond_wait(&g_ans_cv, &g_mtx);
    g_req_pending = 0;
    g_req.active = 0;
    pthread_mutex_unlock(&g_mtx);
}

static void add_choice(const char *label, int32_t respi, int index, int is_multi)
{
    if (g_req.nchoices >= DUEL_MAX_CHOICES) return;
    duel_choice *c = &g_req.choices[g_req.nchoices++];
    memset(c, 0, sizeof *c);
    snprintf(c->label, sizeof c->label, "%s", label);
    c->respi = respi;
    c->index = index;
    c->is_multi = is_multi;
    c->release_param = 1;
}

static void add_choice_rp(const char *label, int32_t respi, int index, int is_multi, int rp)
{
    if (g_req.nchoices >= DUEL_MAX_CHOICES) return;
    duel_choice *c = &g_req.choices[g_req.nchoices++];
    memset(c, 0, sizeof *c);
    snprintf(c->label, sizeof c->label, "%s", label);
    c->respi = respi;
    c->index = index;
    c->is_multi = is_multi;
    c->release_param = rp > 0 ? rp : 1;
}

/* ---------------- 消息读取辅助 ---------------- */
static uint8_t rd8(uint8_t **p) { return *(*p)++; }
static int32_t rd32(uint8_t **p) { int32_t v; memcpy(&v, *p, 4); *p += 4; return v; }

/* 响应封装 */
static void send_i(int32_t v) { p_set_responsei(g_pduel, v); }
static void send_multi(const int *idx, int n)
{
    uint8_t resp[256];
    memset(resp, 0, sizeof resp);
    resp[0] = (uint8_t)n;
    for (int i = 0; i < n && i < 255; ++i) resp[1 + i] = (uint8_t)idx[i];
    p_set_responseb(g_pduel, resp);
}
#ifndef SIZE_RETURN_VALUE
#define SIZE_RETURN_VALUE 256u
#endif
/* select_place 的响应：bvalue 依次为 {player, location, sequence}，
 * 每格 3 字节，从下标 0 开始，没有 count 前缀（见 playerop.cpp select_place
 * 的 step!=0 校验，pt 从 0 开始取 bvalue[pt]/[pt+1]/[pt+2]，len=max(1,count)）。
 * set_responseb 会 memcpy SIZE_RETURN_VALUE(256) 字节，缓冲区必须够大且清零。 */
static void send_place_multi(const int32_t *packed, int n)
{
    uint8_t resp[SIZE_RETURN_VALUE];
    memset(resp, 0, sizeof resp);
    if (n > (int)(sizeof resp / 3)) n = (int)(sizeof resp / 3);
    for (int i = 0; i < n; ++i) {
        resp[i*3]     = (uint8_t)((packed[i] >> 16) & 0xff);
        resp[i*3 + 1] = (uint8_t)((packed[i] >> 8) & 0xff);
        resp[i*3 + 2] = (uint8_t)(packed[i] & 0xff);
    }
    p_set_responseb(g_pduel, resp);
}
static void send_place(uint8_t player, uint8_t loc, uint8_t seq)
{
    int32_t p = ((int32_t)player << 16) | ((int32_t)loc << 8) | seq;
    send_place_multi(&p, 1);
}

/* 人类请求：把 g_ans_* 翻译成 core 响应 */
static void apply_answer(int kind, int nselect_bytes_player)
{
    (void)nselect_bytes_player;
    if (g_ans_mode == 2) { send_i(-1); return; }
    if (g_ans_mode == 0) {
        /* 单选：找到该 choice 的 respi */
        if (g_ans_choice >= 0 && g_ans_choice < g_req.nchoices)
            send_i(g_req.choices[g_ans_choice].respi);
        else
            send_i(-1);
    } else {
        /* 多选：把 choice 的 index 收起来 */
        int idx[DUEL_MAX_CHOICES], k = 0;
        for (int i = 0; i < g_ans_multi_n; ++i) {
            int ci = g_ans_multi[i];
            if (ci >= 0 && ci < g_req.nchoices) idx[k++] = g_req.choices[ci].index;
        }
        if (kind == DUEL_REQ_PLACE) {
            /* place/disfield：choice.respi 里是打包位置 (player<<16)|(loc<<8)|seq，
             * 全部选中项都要发（count 可能 >1）。 */
            int32_t packed[DUEL_MAX_CHOICES]; int pn = 0;
            for (int i = 0; i < g_ans_multi_n; ++i) {
                int ci = g_ans_multi[i];
                if (ci >= 0 && ci < g_req.nchoices) packed[pn++] = g_req.choices[ci].respi;
            }
            if (pn > 0) send_place_multi(packed, pn);
            else send_place_multi(packed, 0);
        } else if (kind == DUEL_REQ_UNSELECT) {
            /* SELECT_UNSELECT_CARD：core 逐张询问，每次只能提交 1 个 index。
             * （core 校验 check_response(...,1,1)，发多个会一直 RETRY） */
            if (k > 0) send_multi(idx, 1);
            else send_i(-1);
        } else {
            send_multi(idx, k);
        }
    }
}

/* ---------------- 人类各消息处理 ---------------- */
#define CAP 24
static void handle_idle(uint8_t **pp)
{
    uint8_t *p = *pp;
    p++;
    uint32_t cSummon[CAP], cSp[CAP], cPos[CAP], cMset[CAP], cSset[CAP], cAct[CAP];
    int nSummon = rd8(&p); if (nSummon > CAP) nSummon = CAP;
    for (int i = 0; i < nSummon; ++i) { cSummon[i] = (uint32_t)rd32(&p); p += 3; }
    int nSp = rd8(&p); if (nSp > CAP) nSp = CAP;
    for (int i = 0; i < nSp; ++i) { cSp[i] = (uint32_t)rd32(&p); p += 3; }
    int nPos = rd8(&p); if (nPos > CAP) nPos = CAP;
    for (int i = 0; i < nPos; ++i) { cPos[i] = (uint32_t)rd32(&p); p += 3; }
    int nMset = rd8(&p); if (nMset > CAP) nMset = CAP;
    for (int i = 0; i < nMset; ++i) { cMset[i] = (uint32_t)rd32(&p); p += 3; }
    int nSset = rd8(&p); if (nSset > CAP) nSset = CAP;
    for (int i = 0; i < nSset; ++i) { cSset[i] = (uint32_t)rd32(&p); p += 3; }
    int nAct = rd8(&p); if (nAct > CAP) nAct = CAP;
    for (int i = 0; i < nAct; ++i) { cAct[i] = (uint32_t)rd32(&p) & 0x7fffffff; p += 3; rd32(&p); }
    int toBP = rd8(&p), toEP = rd8(&p), canShuf = rd8(&p); (void)canShuf;
    *pp = p;

    pthread_mutex_lock(&g_mtx);
    g_req.nchoices = 0;
    pthread_mutex_unlock(&g_mtx);

    int idx = 0; char lb[DUEL_LABEL_LEN];
    for (int i = 0; i < nSummon; ++i) { snprintf(lb, sizeof lb, "Summon: %s", duel_card_name(cSummon[i])); add_choice(lb, (i << 16) | 0, idx++, 0); }
    for (int i = 0; i < nSp; ++i)     { snprintf(lb, sizeof lb, "Spsummon: %s", duel_card_name(cSp[i])); add_choice(lb, (i << 16) | 1, idx++, 0); }
    for (int i = 0; i < nPos; ++i)    { snprintf(lb, sizeof lb, "Reposition: %s", duel_card_name(cPos[i])); add_choice(lb, (i << 16) | 2, idx++, 0); }
    for (int i = 0; i < nMset; ++i)   { snprintf(lb, sizeof lb, "Set: %s", duel_card_name(cMset[i])); add_choice(lb, (i << 16) | 3, idx++, 0); }
    for (int i = 0; i < nSset; ++i)   { snprintf(lb, sizeof lb, "Set S/T: %s", duel_card_name(cSset[i])); add_choice(lb, (i << 16) | 4, idx++, 0); }
    for (int i = 0; i < nAct; ++i)    { snprintf(lb, sizeof lb, "Activate: %s", duel_card_name(cAct[i])); add_choice(lb, (i << 16) | 5, idx++, 0); }
    if (toBP) add_choice(">> Battle Phase", 6, idx++, 0);
    add_choice(">> End Phase", 7, idx++, 0);

    post_request(DUEL_REQ_IDLE, 1, 1, 0, "Your move");
    apply_answer(DUEL_REQ_IDLE, 0);
}

static void handle_battle(uint8_t **pp)
{
    uint8_t *p = *pp;
    p++;
    uint32_t cAct[CAP]; int nAct = rd8(&p); if (nAct > CAP) nAct = CAP;
    for (int i = 0; i < nAct; ++i) { cAct[i] = (uint32_t)rd32(&p) & 0x7fffffff; p += 3; rd32(&p); }
    uint32_t cAtk[CAP]; int nAtk = rd8(&p); if (nAtk > CAP) nAtk = CAP;
    for (int i = 0; i < nAtk; ++i) { cAtk[i] = (uint32_t)rd32(&p); p += 4; } /* code,con,loc,seq,dir */
    int toM2 = rd8(&p), toEP = rd8(&p);
    *pp = p;

    pthread_mutex_lock(&g_mtx); g_req.nchoices = 0; pthread_mutex_unlock(&g_mtx);
    int idx = 0; char lb[DUEL_LABEL_LEN];
    for (int i = 0; i < nAct; ++i) { snprintf(lb, sizeof lb, "Activate: %s", duel_card_name(cAct[i])); add_choice(lb, (i << 16) | 0, idx++, 0); }
    for (int i = 0; i < nAtk; ++i) { snprintf(lb, sizeof lb, "Attack: %s", duel_card_name(cAtk[i])); add_choice(lb, (i << 16) | 1, idx++, 0); }
    if (toM2) add_choice(">> Main Phase 2", 2, idx++, 0);
    if (toEP) add_choice(">> End Phase", 3, idx++, 0);
    if (idx == 0) { send_i(3); return; }

    post_request(DUEL_REQ_BATTLE, 1, 1, 0, "Battle Phase");
    apply_answer(DUEL_REQ_BATTLE, 0);
}

static void handle_chain(uint8_t **pp)
{
    uint8_t *p = *pp;
    p++;
    int cnt = rd8(&p); int spe = rd8(&p);
    int hint0 = 0, hint1 = 0;
    hint0 = (int)rd32(&p); hint1 = (int)rd32(&p);
    uint32_t cCode[CAP]; int n = cnt > CAP ? CAP : cnt;
    for (int i = 0; i < cnt; ++i) {
        int flag = rd8(&p); rd8(&p);        /* desc-flag, forced */
        uint32_t code = (uint32_t)rd32(&p);
        rd32(&p);                           /* info_location */
        rd32(&p);                           /* description */
        if (i < n) cCode[i] = code;
        (void)flag;
    }
    *pp = p;

    /* ---- 按上游 duelclient.cpp:110 的语义决定"要不要打扰玩家" ----
     * select_trigger = (specount == 0x7f)：这是"从多张诱发效果里选一张"（必须选）。
     * spe_count > 0：本时点存在"可选诱发/快速效果"（也就是玩家常说的"时点到了"）。
     * cnt == 0 且 spe == 0：纯空转，直接过，不打扰。
     * 人类若没有可开的东西（spe==0 且 cnt==0），core 会反复空转，
     * 静默跳过是正确的（上游同样如此），否则每个动作都会弹窗。 */
    int select_trigger = (spe == 0x7f);

    /* cnt==0 => select_chains 为空 => spe 必为 0（core 里 spe 只在 push_back 后自增）。
     * 因此 cnt==0 就是"本时点无事可做"，静默跳过即可（与上游行为一致，
     * 否则每次抽卡/每次移动都会弹窗烦人）。 */
    if (cnt == 0) { send_i(-1); return; }

    /* 有可选链：列出所有可发动的卡（这正是"每个动作后的时点询问"） */
    pthread_mutex_lock(&g_mtx); g_req.nchoices = 0; pthread_mutex_unlock(&g_mtx);
    int idx = 0; char lb[DUEL_LABEL_LEN];
    for (int i = 0; i < n; ++i) {
        snprintf(lb, sizeof lb, "Activate: %s", duel_card_name(cCode[i]));
        add_choice(lb, i, idx++, 0);
    }
    if (!select_trigger) add_choice("Pass", -1, idx++, 0);   /* 选诱发效果时不可跳过 */

    post_request(DUEL_REQ_CHAIN, 1, 1, !select_trigger, select_trigger ? "Choose trigger effect" : "Chain?");
    apply_answer(DUEL_REQ_CHAIN, 0);
}

static void handle_position(uint8_t **pp)
{
    uint8_t *p = *pp;
    p++; rd32(&p); uint8_t positions = rd8(&p);
    *pp = p;
    pthread_mutex_lock(&g_mtx); g_req.nchoices = 0; pthread_mutex_unlock(&g_mtx);
    int idx = 0;
    if (positions & 0x1) add_choice("Attack (up)", POS_FACEUP_ATTACK, idx++, 0);
    if (positions & 0x2) add_choice("Attack (down)", 0x2, idx++, 0);
    if (positions & 0x4) add_choice("Defense (up)", POS_FACEUP_DEFENSE, idx++, 0);
    if (positions & 0x8) add_choice("Defense (down)", 0x8, idx++, 0);
    if (idx == 0) { send_i(0x4); return; }
    post_request(DUEL_REQ_POSITION, 1, 1, 0, "Choose position");
    apply_answer(DUEL_REQ_POSITION, 0);
}

static void handle_option(uint8_t **pp)
{
    uint8_t *p = *pp;
    p++;
    int cnt = rd8(&p); if (cnt > CAP) cnt = CAP;
    *pp = p + cnt * 4;
    pthread_mutex_lock(&g_mtx); g_req.nchoices = 0; pthread_mutex_unlock(&g_mtx);
    int idx = 0; char lb[DUEL_LABEL_LEN];
    for (int i = 0; i < cnt; ++i) { snprintf(lb, sizeof lb, "Option %d", i + 1); add_choice(lb, i, idx++, 0); }
    post_request(DUEL_REQ_OPTION, 1, 1, 0, "Choose option");
    apply_answer(DUEL_REQ_OPTION, 0);
}

static void handle_yesno(uint8_t **pp, int is_effect)
{
    uint8_t *p = *pp;
    p++;
    if (is_effect) { rd32(&p); p += 4; rd32(&p); }   /* code, info, desc */
    else { rd32(&p); }
    *pp = p;
    pthread_mutex_lock(&g_mtx); g_req.nchoices = 0; pthread_mutex_unlock(&g_mtx);
    add_choice("Yes", 1, 0, 0);
    add_choice("No", 0, 1, 0);
    post_request(DUEL_REQ_YESNO, 1, 1, 0, is_effect ? "Activate effect?" : "Yes / No?");
    apply_answer(DUEL_REQ_YESNO, 0);
}

/* 多选类：SELECT_CARD / TRIBUTE / UNSELECT / PLACE
 * 记录每个可选项对应的 core 响应 index；人类选择通过 multi 提交。 */
static void handle_card(uint8_t **pp, int kind)
{
    uint8_t *p = *pp;
    p++;
    int cancelable;
    if (kind == M_UNSELECT) {
        rd8(&p);              /* finishable */
        cancelable = rd8(&p);
    } else {
        cancelable = rd8(&p);
    }
    int min = rd8(&p);
    int max = rd8(&p);
    int cntRaw = rd8(&p);
    uint32_t cCode[CAP];
    int cRp[CAP];
    int cnt = cntRaw;
    for (int i = 0; i < cntRaw; ++i) {
        uint32_t code = (uint32_t)rd32(&p);
        if (kind == M_TRIBUTE) {
            /* TRIBUTE 每项: code(4) ctrl(1) loc(1) seq(1) release_param(1) = 8 字节 */
            rd8(&p); rd8(&p); rd8(&p);
            int rp = rd8(&p);
            if (i < CAP) cRp[i] = rp > 0 ? rp : 1;
        } else {
            rd32(&p);                   /* get_select_info_location */
            if (i < CAP) cRp[i] = 1;
        }
        if (i < CAP) cCode[i] = code;
    }
    if (cnt > CAP) cnt = CAP;           /* 显示最多 CAP 个，但指针已按全量推进 */
    int cnt2Raw = 0, cnt2 = 0;
    if (kind == M_UNSELECT) {
        cnt2Raw = rd8(&p);
        for (int i = 0; i < cnt2Raw; ++i) { rd32(&p); rd32(&p); }
        cnt2 = cnt2Raw > CAP ? CAP : cnt2Raw;
    }
    *pp = p;

    pthread_mutex_lock(&g_mtx); g_req.nchoices = 0; pthread_mutex_unlock(&g_mtx);
    int idx = 0; char lb[DUEL_LABEL_LEN];
    for (int i = 0; i < cnt; ++i) {
        if (kind == M_TRIBUTE && cRp[i] > 1)
            snprintf(lb, sizeof lb, "%s (%dtrib)", duel_card_name(cCode[i]), cRp[i]);
        else
            snprintf(lb, sizeof lb, "%s", duel_card_name(cCode[i]));
        add_choice_rp(lb, i, idx++, 1, cRp[i]);
    }
    for (int i = 0; i < cnt2; ++i) { snprintf(lb, sizeof lb, "[sel] ?"); add_choice(lb, cnt + i, idx++, 1); }

    int reqkind = (kind == M_TRIBUTE) ? DUEL_REQ_TRIBUTE : (kind == M_UNSELECT) ? DUEL_REQ_UNSELECT : DUEL_REQ_CARD;
    post_request(reqkind, min, max, cancelable, "Select card(s)");
    apply_answer(reqkind, 0);
}

/* SELECT_PLACE：把可选格做成 choice，respi 打包 (player<<16|loc<<8|seq) */

/* SELECT_COUNTER / SELECT_SUM / SORT_CARD：core 的 DUEL_SIMPLE_AI 不覆盖这三类，
 * 必须由本文件应答，否则任一方遇到就会卡住。 */
static void handle_counter(uint8_t **pp)
{
    uint8_t *p = *pp;
    p++;                          /* player */
    p += 2;                       /* countertype u16 */
    p += 2;                       /* count u16 */
    int n = rd8(&p);              /* 可选卡数 */
    for (int i = 0; i < n; ++i) { rd32(&p); p += 3; p += 2; }  /* code,ctrl,loc,seq,counter u16 */
    *pp = p;
    uint8_t resp[256]; memset(resp, 0, sizeof resp);
    if (n > 0) { resp[0] = 1; resp[1] = 0; }   /* 选第 0 张，数量 1 */
    p_set_responseb(g_pduel, resp);
}

static void handle_sum(uint8_t **pp)
{
    uint8_t *p = *pp;
    p++;                          /* player */
    rd32(&p);                     /* acc */
    rd8(&p);                      /* min */
    rd8(&p);                      /* max */
    int c1 = rd8(&p);
    for (int i = 0; i < c1; ++i) { rd32(&p); p += 3; rd32(&p); }
    int c2 = rd8(&p);
    for (int i = 0; i < c2; ++i) { rd32(&p); p += 3; rd32(&p); }
    *pp = p;
    uint8_t resp[256]; memset(resp, 0, sizeof resp);
    resp[0] = 0;                  /* 空集，core 若要求最小集合会 RETRY，暴露在日志 */
    p_set_responseb(g_pduel, resp);
}

static void handle_sort(uint8_t **pp)
{
    uint8_t *p = *pp;
    p++;                          /* player */
    int n = rd8(&p);
    p += n * 7;                   /* code(4)+ctrl(1)+loc(1)+seq(1) */
    *pp = p;
    uint8_t resp[256]; memset(resp, 0, sizeof resp);
    resp[0] = (uint8_t)n;
    for (int i = 0; i < n; ++i) resp[1 + i] = (uint8_t)i;   /* 原序返回 */
    p_set_responseb(g_pduel, resp);
}

static void handle_place(uint8_t **pp)
{
    uint8_t *p = *pp;
    int player = rd8(&p);
    int count = rd8(&p);
    int32_t flag = rd32(&p);   /* 被禁用的格子位图；可用 = ~flag */
    *pp = p;

    pthread_mutex_lock(&g_mtx); g_req.nchoices = 0; pthread_mutex_unlock(&g_mtx);
    uint32_t avail = ~(uint32_t)flag;
    int idx = 0; char lb[DUEL_LABEL_LEN];
    /* 我方怪兽区 0..6 */
    for (int i = 0; i < 7; ++i)
        if (avail & (1u << i)) { snprintf(lb, sizeof lb, "MZone %d", i + 1); add_choice(lb, ((player & 0xff) << 16) | (LOC_MZONE << 8) | i, idx++, 1); }
    /* 我方魔法区 8..13 */
    for (int i = 0; i < 6; ++i)
        if (avail & (1u << (8 + i))) { snprintf(lb, sizeof lb, "SZone %d", i + 1); add_choice(lb, ((player & 0xff) << 16) | (LOC_SZONE << 8) | i, idx++, 1); }
    int need = count > 0 ? count : 1;
    post_request(DUEL_REQ_PLACE, need, need, count == 0, "Place on field");
    apply_answer(DUEL_REQ_PLACE, 0);
}

/* ---------------- AI(P1) 启发式应答：core 已对多数子选择自动应；这里兜底 ---------------- */


/* 通用跳过一个"纯事件"消息；调用者已消费消息 id */
static void skip_event(int m, uint8_t **pp)
{
    uint8_t *p = *pp;
    switch (m) {
    case M_HINT: p += 6; break;
    case M_NEW_TURN: p += 1; break;
    case M_NEW_PHASE: p += 2; break;
    case M_DRAW: { p++; int c = rd8(&p); p += c * 4; break; }
    case M_DAMAGE: case M_RECOVER: case M_PAY_LP: case M_LPUPDATE: p += 5; break;
    case M_SUMMONING: case M_SPSUMMONING: case M_FLIPSUMMONING: p += 8; break;
    case M_SUMMONED: case M_SPSUMMONED: case M_FLIPSUMMONED: break;
    case M_ATTACK: p += 8; break;
    case M_BATTLE_MSG: p += 26; break;
    case M_ATTACK_DIS: case M_DS_START: case M_DS_END: break;
    case M_MOVE: p += 16; break;
    case M_POS_CHANGE: p += 9; break;
    case M_SET: p += 8; break;
    case M_SWAP: p += 16; break;
    case M_FIELD_DIS: p += 4; break;
    case M_CHAINING: p += 16; break;
    case M_CHAINED: case M_CHAIN_SOLVING: case M_CHAIN_SOLVED: p += 1; break;
    case M_CHAIN_END: break;
    case M_SHUFFLE_DECK: p += 1; break;
    case M_SHUFFLE_HAND: case M_SHUFFLE_EXTRA: { p++; int c = rd8(&p); p += c * 4; break; }
    case M_SHUFFLE_SET: { p++; int c = rd8(&p); p += c * 8; break; }
    case M_SWAP_GRAVE: p += 1; break;
    case M_REVERSE: break;
    case M_DECK_TOP: p += 6; break;
    case M_SELECTED: case M_RANDOM_SELECTED: { p++; int c = rd8(&p); p += c * 4; break; }
    case M_BECOME_TARGET: { int c = rd8(&p); p += c * 4; break; }
    case M_CONFIRM_DECKTOP: case M_CONFIRM_EXTRATOP: case M_CONFIRM_CARDS: { p++; int c = rd8(&p); p += c * 7; break; }
    case M_EQUIP: case M_CARD_TARGET: case M_CANCEL_TARGET: p += 8; break;
    case M_UNEQUIP: p += 4; break;
    case M_ADD_COUNTER: case M_REMOVE_COUNTER: p += 7; break;
    case M_MISSED: p += 8; break;
    case M_CARD_HINT: p += 9; break;
    case M_PLAYER_HINT: p += 6; break;
    case M_TOSS_COIN: case M_TOSS_DICE: { p++; int c = rd8(&p); p += c; break; }
    case M_HAND_RES: p += 1; break;
    case M_AI_NAME: case M_SHOW_HINT: { int len = rd8(&p); len |= rd8(&p) << 8; p += len + 1; break; }
    case M_CUSTOM: p += 1; break;
    case M_MATCH_KILL: p += 4; break;
    default: fprintf(stderr, "duel: UNHANDLED msg id=%d (skip 0)\n", m); break;
    }
    *pp = p;
}


/* 处理一条"需要玩家选择"的 select 消息（p 指向消息体，m 为消息 id）。
 * who=0 人类（上抛 UI 等待），who=1 AI（启发式自动答）。 */
static void dispatch_select(int m, uint8_t **pp, int who)
{
    g_ai_turn = (who != 0);
    switch (m) {
    case M_IDLE:     handle_idle(pp);          break;
    case M_BATTLE:   handle_battle(pp);        break;
    case M_CHAIN:    handle_chain(pp);         break;
    case M_CARD:     handle_card(pp, M_CARD);  break;
    case M_TRIBUTE:  handle_card(pp, M_TRIBUTE); break;
    case M_UNSELECT: handle_card(pp, M_UNSELECT); break;
    case M_PLACE:    handle_place(pp);         break;
    case M_POSITION: handle_position(pp);      break;
    case M_OPTION:   handle_option(pp);        break;
    case M_YESNO:    handle_yesno(pp, 0);      break;
    case M_EFFECTYN: handle_yesno(pp, 1);      break;
    case M_COUNTER:  handle_counter(pp);       break;
    case M_SUM:      handle_sum(pp);           break;
    case M_SORT:     handle_sort(pp);          break;
    default: break;
    }
}
static int is_select_msg(int m)
{
    switch (m) {
    case M_IDLE: case M_BATTLE: case M_CHAIN: case M_CARD: case M_TRIBUTE:
    case M_UNSELECT: case M_PLACE: case M_POSITION: case M_OPTION:
    case M_YESNO: case M_EFFECTYN: case M_COUNTER: case M_SUM: case M_SORT:
        return 1;
    default: return 0;
    }
}

/* ---------------- 引擎线程 ---------------- */
static int load_lib(void)
{
    const char *cands[6];
    int nc = 0;
    const char *env = getenv("DUEL_CORE_PATH");
    if (env && env[0]) cands[nc++] = env;
    cands[nc++] = "./libocgcore.so";
    cands[nc++] = "/userdata/duel/libocgcore.so";
    cands[nc++] = "/usr/lib/libocgcore.so";
    for (int i = 0; i < nc; ++i) {
        g_lib = dlopen(cands[i], RTLD_NOW);
        if (g_lib) break;
    }
    if (!g_lib) {
        const char *e = dlerror();
        fprintf(stderr, "duel: dlopen libocgcore.so failed: %s\n", e ? e : "unknown");
        return -1;
    }
#define SYM(v, n) do { *(void**)&(v) = dlsym(g_lib, n); if (!(v)) { fprintf(stderr,"duel: missing %s\n", n); return -2; } } while(0)
    SYM(p_set_script_reader, "set_script_reader");
    SYM(p_set_card_reader, "set_card_reader");
    SYM(p_set_message_handler, "set_message_handler");
    SYM(p_create_duel, "create_duel");
    SYM(p_start_duel, "start_duel");
    SYM(p_end_duel, "end_duel");
    SYM(p_set_player_info, "set_player_info");
    SYM(p_get_message, "get_message");
    SYM(p_process, "process");
    SYM(p_new_card, "new_card");
    SYM(p_set_responsei, "set_responsei");
    SYM(p_set_responseb, "set_responseb");
    SYM(p_query_field_count, "query_field_count");
    SYM(p_query_field_card, "query_field_card");
#undef SYM
    return 0;
}

/* 洗牌：参考 single_duel.cpp —— 客户端先把牌堆数组打乱，再逆序装载。
 * 必须先洗牌，否则 start_duel 只按装载顺序发牌，换 seed 手牌也完全一致。
 * 用 xorshift32，seed 由 duel_start 传入，保证可复现。 */
static uint32_t g_rng_state;
static uint32_t rng_next(void)
{
    uint32_t x = g_rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_rng_state = x;
    return x;
}
static void rng_shuffle(int *arr, int n)
{
    for (int i = n - 1; i > 0; --i) {
        int j = (int)(rng_next() % (uint32_t)(i + 1));
        int t = arr[i]; arr[i] = arr[j]; arr[j] = t;
    }
}

/* 把卡组展开成 40 张卡号数组 -> 洗牌 -> 逆序装载到牌堆顶
 * （逆序原因同 single_duel.cpp：list_main 尾部是牌堆顶，逆序装载使洗牌结果对应抽牌顺序） */
/* 额外卡组：融合/同调/超量/连接怪，装进 LOCATION_EXTRA（不洗牌） */
static void build_extra(int player, const duel_deck_entry *deck, int n)
{
    for (int i = 0; i < n; ++i)
        for (uint32_t k = 0; k < deck[i].count; ++k)
            p_new_card(g_pduel, deck[i].code, player, player, LOC_EXTRA, 0, POS_FACEDOWN_DEFENSE);
}

static void build_deck(int player, const duel_deck_entry *deck, int n)
{
    uint32_t cards[64];
    int total = 0;
    for (int i = 0; i < n && total < (int)(sizeof cards / sizeof cards[0]); ++i)
        for (uint32_t k = 0; k < deck[i].count && total < (int)(sizeof cards / sizeof cards[0]); ++k)
            cards[total++] = deck[i].code;

    rng_shuffle((int *)cards, total);

    for (int i = total - 1; i >= 0; --i)
        p_new_card(g_pduel, cards[i], player, player, LOC_DECK, 0, POS_FACEDOWN_DEFENSE);
}

static void *engine_main(void *arg)
{
    uint32_t seed = (uint32_t)(uintptr_t)arg;
    g_rng_state = seed ? seed : 1u;
    g_pduel = p_create_duel(seed);
    if (!g_pduel) { g_running = 0; return NULL; }
    p_set_player_info(g_pduel, 0, 8000, 5, 1);
    p_set_player_info(g_pduel, 1, 8000, 5, 1);
    build_deck(0, k_duel_deck_human, k_duel_deck_human_N);
    build_deck(1, k_duel_deck_ai, k_duel_deck_ai_N);
    build_extra(0, k_duel_extra_human, k_duel_extra_human_N);
    build_extra(1, k_duel_extra_ai, k_duel_extra_ai_N);

    pthread_mutex_lock(&g_mtx);
    g_snap.running = 1; g_snap.finished = 0; g_snap.winner = -2;
    g_snap.lp[0] = 8000; g_snap.lp[1] = 8000;
    pthread_mutex_unlock(&g_mtx);

    /* MR3 + DUEL_SIMPLE_AI(0x40)：启用 core 内置人机。
     * core 会替 player1 自动处理 select_card / chain / place / position /
     * yesno / effectyn / option / unselect / sort_card 这 9 类子选择
     * （见 playerop.cpp 里各函数对 DUEL_SIMPLE_AI 的判断），
     * 只剩 idle / battle 两层战略选择需要本文件用启发式决策。
     * 洗牌已在 build_deck 里完成，因此不再使用 DUEL_PSEUDO_SHUFFLE。 */
    unsigned opt = ((unsigned)3 << 16) | 0x40u;
    p_start_duel(g_pduel, opt);


    uint8_t buf[0x2000];
    int steps = 0;
    while (g_running && !g_stop && steps < 5000000) {
        steps++;
        uint32_t r = p_process(g_pduel);
        if ((r & PF_FLAG) == PF_END) break;
        uint32_t len = r & PF_LEN;
        if (len == 0) { usleep(200); continue; }
        int n = p_get_message(g_pduel, buf);
        if (n <= 0) continue;
        uint8_t *p = buf, *end = buf + n;
        while (p < end && g_running && !g_stop) {
            int m = rd8(&p);
            /* 人类/机器 的玩家号从消息体判定 */
            uint8_t *body = p;   /* 消息体起点（player 字段） */
            int who = (m == M_IDLE || m == M_BATTLE || m == M_CHAIN || m == M_CARD ||
                       m == M_TRIBUTE || m == M_UNSELECT || m == M_PLACE || m == M_POSITION ||
                       m == M_OPTION || m == M_YESNO || m == M_EFFECTYN) ? *body : 0;

            switch (m) {
            case M_WIN: {
                int w = rd8(&p); int reason = rd8(&p); (void)reason;
                pthread_mutex_lock(&g_mtx);
                g_snap.finished = 1; g_snap.winner = w;
                snprintf(g_snap.event, sizeof g_snap.event, "Duel over: player %d wins", w);
                pthread_mutex_unlock(&g_mtx);
                g_running = 0;
                break;
            }
            case M_IDLE:
            case M_BATTLE:
            case M_CHAIN:
            case M_CARD:
            case M_TRIBUTE:
            case M_UNSELECT:
            case M_PLACE:
            case M_POSITION:
            case M_OPTION:
            case M_YESNO:
            case M_EFFECTYN:
            case M_COUNTER:
            case M_SUM:
            case M_SORT: {
                /* 记录本条消息原始字节（含 id），供 RETRY 重放 */
                int off = (int)(p - buf) - 1;
                if (off >= 0 && (end - (buf + off)) <= (long)sizeof g_last_sel_msg) {
                    memcpy(g_last_sel_msg, buf + off, (size_t)(end - (buf + off)));
                    g_last_sel_len = (int)(end - (buf + off));
                    g_last_sel_id = m;
                    g_last_who = who;
                }
                dispatch_select(m, &p, who);
                if (m == M_IDLE || m == M_BATTLE) {
                    pthread_mutex_lock(&g_mtx); refresh_snapshot(); pthread_mutex_unlock(&g_mtx);
                }
                break;
            }
            case M_LPUPDATE: {
                int pl = rd8(&p); int32_t v = rd32(&p);
                pthread_mutex_lock(&g_mtx);
                if (pl == 0 || pl == 1) g_snap.lp[pl] = v;
                pthread_mutex_unlock(&g_mtx);
                break;
            }
            case M_DAMAGE: {
                int pl = rd8(&p); int32_t v = rd32(&p);
                pthread_mutex_lock(&g_mtx);
                if (pl == 0 || pl == 1) { g_snap.lp[pl] -= v;
                    log_action("%s takes %d damage", pl == 0 ? "You" : "AI", (int)v); }
                pthread_mutex_unlock(&g_mtx);
                break;
            }
            case M_RECOVER: {
                int pl = rd8(&p); int32_t v = rd32(&p);
                pthread_mutex_lock(&g_mtx);
                if (pl == 0 || pl == 1) g_snap.lp[pl] += v;
                pthread_mutex_unlock(&g_mtx);
                break;
            }
            case M_NEW_PHASE: { uint16_t ph; memcpy(&ph,p,2); p += 2;
                pthread_mutex_lock(&g_mtx); g_snap.phase = ph; pthread_mutex_unlock(&g_mtx); break; }
            case M_NEW_TURN: { rd8(&p);
                pthread_mutex_lock(&g_mtx); g_snap.turn++; pthread_mutex_unlock(&g_mtx); break; }
            case M_DRAW: { int who = *p; p++; int c = rd8(&p); p += c * 4;
                pthread_mutex_lock(&g_mtx);
                log_action("%s draws %d", who == 0 ? "You" : "AI", c);
                refresh_snapshot(); pthread_mutex_unlock(&g_mtx); break; }
            case M_SUMMONING:
            case M_SPSUMMONING:
            case M_FLIPSUMMONING: {
                uint32_t code; memcpy(&code, p, 4);
                uint32_t info; memcpy(&info, p + 4, 4);
                int ctl = info & 0xff, loc = (info >> 8) & 0xff;
                pthread_mutex_lock(&g_mtx);
                log_action("%s %s %s", ctl == 0 ? "You" : "AI",
                           m == M_SPSUMMONING ? "special summon" : (m == M_FLIPSUMMONING ? "flip summon" : "summon"),
                           duel_card_name(code));
                pthread_mutex_unlock(&g_mtx);
                skip_event(m, &p);
                break;
            }
            case M_MOVE: {
                uint32_t code; memcpy(&code, p, 4);
                uint32_t from, to;
                memcpy(&from, p + 4, 4);
                memcpy(&to, p + 8, 4);
                int fc = from & 0xff, fl = (from >> 8) & 0xff;
                int tc = to & 0xff, tl = (to >> 8) & 0xff;
                const char *fls = loc_name(fl);
                const char *tls = loc_name(tl);
                pthread_mutex_lock(&g_mtx);
                /* 只记录有意义的区域转移，太频繁的同区移动忽略 */
                if (fl != tl && code)
                    log_action("%s: %s %s->%s", fc == 0 ? "You" : "AI",
                               duel_card_name(code), fls, tls);
                pthread_mutex_unlock(&g_mtx);
                skip_event(m, &p);
                pthread_mutex_lock(&g_mtx); refresh_snapshot(); pthread_mutex_unlock(&g_mtx);
                break;
            }
            case M_POS_CHANGE: {
                uint32_t code; memcpy(&code, p, 4);
                int ctl = p[4];
                int npos = p[8];
                pthread_mutex_lock(&g_mtx);
                log_action("%s: %s %s", ctl == 0 ? "You" : "AI", duel_card_name(code),
                           (npos & 0x8) ? "set" : ((npos & 0x4) ? "defense" : "attack"));
                pthread_mutex_unlock(&g_mtx);
                skip_event(m, &p);
                break;
            }
            case M_SET: {
                uint32_t code; memcpy(&code, p, 4);
                uint32_t info; memcpy(&info, p + 4, 4);
                int ctl = info & 0xff;
                pthread_mutex_lock(&g_mtx);
                log_action("%s sets 1 card", ctl == 0 ? "You" : "AI");
                pthread_mutex_unlock(&g_mtx);
                skip_event(m, &p);
                break;
            }
            case M_CHAINING: {
                uint32_t code; memcpy(&code, p, 4);
                /* MSG_CHAINING 体共 16 字节：
                 * code(4) pcc(1) pcl(1) pcs(1) subs(1) cc(1) cl(1) cs(1) desc(4) ct(1)
                 * 之前误写 15 会少推进 1 字节，导致后续消息错位、把下一个字节
                 * 误读成 MSG_RETRY，进而重放 PLACE 造成"重复提交"。 */
                int cc = p[8];
                pthread_mutex_lock(&g_mtx);
                int c = g_snap.chain_n;
                if (c >= 0 && c < 8) g_snap.chain_card[c] = code;
                g_snap.chain_n = c + 1;
                log_action("Chain %d: %s (%s)", c + 1, duel_card_name(code), cc == 0 ? "You" : "AI");
                pthread_mutex_unlock(&g_mtx);
                p += 16;
                break;
            }
            case M_CHAIN_END: {
                pthread_mutex_lock(&g_mtx);
                g_snap.chain_n = 0;
                pthread_mutex_unlock(&g_mtx);
                p += 0;
                break;
            }
            case M_SUMMONED: case M_SPSUMMONED: case M_FLIPSUMMONED:
                skip_event(m, &p);
                pthread_mutex_lock(&g_mtx); refresh_snapshot(); pthread_mutex_unlock(&g_mtx);
                break;
            case M_ATTACK: {
                uint32_t ainfo, tinfo;
                memcpy(&ainfo, p, 4); memcpy(&tinfo, p + 4, 4);
                (void)ainfo; (void)tinfo;
                pthread_mutex_lock(&g_mtx);
                log_action("Battle!");
                pthread_mutex_unlock(&g_mtx);
                skip_event(m, &p);
                break;
            }
            case M_RETRY: {
                /* core 拒绝上次应答。MSG_RETRY 无 payload，必须重放上一条 select 消息
                 * （官方客户端同样用 last_successful_msg 重新 ClientAnalyze）。 */
                if (getenv("DUEL_REQLOG"))
                    fprintf(stderr, "[RETRY] replay last_sel id=%d len=%d\n", g_last_sel_id, g_last_sel_len);
                if (g_last_sel_len > 0 && is_select_msg(g_last_sel_id)) {
                    g_ai_variant++;
                    uint8_t *rp = g_last_sel_msg;   /* 指向消息 id */
                    rd8(&rp);                        /* 跳过 id，rp 指向消息体 */
                    dispatch_select(g_last_sel_id, &rp, g_last_who);
                }
                break;
            }
            default:
                skip_event(m, &p);
                break;
            }
        }
    }
    if (g_pduel) { p_end_duel(g_pduel); g_pduel = 0; }
    pthread_mutex_lock(&g_mtx);
    g_snap.running = 0;
    if (!g_snap.finished) g_snap.finished = 1;
    pthread_mutex_unlock(&g_mtx);
    return NULL;
}

/* ---------------- 对外 API ---------------- */
int duel_start(uint32_t seed)
{
    /* 已经在跑就先干净地停掉，允许"再来一局" */
    if (g_running || g_lib) duel_stop();
    memset(&g_snap, 0, sizeof g_snap);
    memset(&g_req, 0, sizeof g_req);
    g_snap.winner = -2;
    g_ans_ready = 0; g_req_pending = 0; g_req_version = 0; g_stop = 0;

    const char *sd = getenv("DUEL_SCRIPT_DIR");
    snprintf(g_script_dir, sizeof g_script_dir, "%s", sd ? sd : "/userdata/duel/script");

    if (load_lib() != 0) return -1;
    p_set_script_reader(script_reader);
    p_set_card_reader(card_reader);
    p_set_message_handler(msg_handler);

    g_running = 1;
    if (pthread_create(&g_th, NULL, engine_main, (void *)(uintptr_t)seed) != 0) {
        g_running = 0;
        return -2;
    }
    return 0;
}

void duel_stop(void)
{
    int was = g_running;
    g_running = 0; g_stop = 1;
    pthread_mutex_lock(&g_mtx);
    /* 关键：引擎可能正卡在 post_request 等应答，给它一个"取消"应答把它唤醒，
     * 否则 pthread_join 会一直阻塞（用户点 Back 时就是这样卡住的）。 */
    g_ans_mode = 2;           /* cancel */
    g_ans_ready = 1;
    g_req_pending = 0;
    g_req.active = 0;
    pthread_cond_broadcast(&g_req_cv);
    pthread_cond_broadcast(&g_ans_cv);
    pthread_mutex_unlock(&g_mtx);
    if (was) pthread_join(g_th, NULL);
    g_stop = 0;
    g_running = 0;
    /* 清掉请求态，保证下次 duel_start 干净 */
    pthread_mutex_lock(&g_mtx);
    memset(&g_req, 0, sizeof g_req);
    g_req_pending = 0;
    g_ans_ready = 0;
    pthread_mutex_unlock(&g_mtx);
    if (g_lib) { dlclose(g_lib); g_lib = NULL; }
}

void duel_get_snapshot(duel_snapshot *out)
{
    pthread_mutex_lock(&g_mtx);
    *out = g_snap;
    pthread_mutex_unlock(&g_mtx);
}

int duel_get_request(duel_request *out, int *version)
{
    int ret = 0;
    pthread_mutex_lock(&g_mtx);
    if (g_req_pending) {
        *out = g_req;
        if (version) *version = g_req_version;
        ret = 1;
    }
    pthread_mutex_unlock(&g_mtx);
    return ret;
}

/* UI 调用：填入单选应答并唤醒引擎 */
void duel_answer_choice(int choice_idx)
{
    pthread_mutex_lock(&g_mtx);
    g_ans_mode = 0;
    g_ans_choice = choice_idx;
    g_ans_ready = 1;
    pthread_cond_broadcast(&g_ans_cv);
    pthread_mutex_unlock(&g_mtx);
}

void duel_answer_multi(const int *selected, int n)
{
    pthread_mutex_lock(&g_mtx);
    g_ans_mode = 1;
    g_ans_multi_n = n < DUEL_MAX_CHOICES ? n : DUEL_MAX_CHOICES;
    for (int i = 0; i < g_ans_multi_n; ++i) g_ans_multi[i] = selected[i];
    g_ans_ready = 1;
    pthread_cond_broadcast(&g_ans_cv);
    pthread_mutex_unlock(&g_mtx);
}

void duel_answer_end_phase(void)
{
    /* 在 idle 请求里找 "End Phase" 选项并提交 */
    pthread_mutex_lock(&g_mtx);
    int idx = -1;
    for (int i = 0; i < g_req.nchoices; ++i)
        if (strstr(g_req.choices[i].label, "End Phase")) { idx = i; break; }
    g_ans_mode = 0;
    g_ans_choice = idx;
    g_ans_ready = 1;
    pthread_cond_broadcast(&g_ans_cv);
    pthread_mutex_unlock(&g_mtx);
}

void duel_answer_cancel(void)
{
    pthread_mutex_lock(&g_mtx);
    g_ans_mode = 2;
    g_ans_ready = 1;
    pthread_cond_broadcast(&g_ans_cv);
    pthread_mutex_unlock(&g_mtx);
}
