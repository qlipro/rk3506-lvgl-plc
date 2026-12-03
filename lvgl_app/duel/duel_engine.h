#ifndef DUEL_ENGINE_H
#define DUEL_ENGINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 对局快照（引擎线程写，UI 线程读，需持锁） ---------- */

#define DUEL_MAX_HAND 16
#define DUEL_MAX_MZONE 7
#define DUEL_MAX_SZONE 8
#define DUEL_MAX_CHOICES 40
#define DUEL_LABEL_LEN 56
#define DUEL_PROMPT_LEN 128
#define DUEL_LOG_LINES 8
#define DUEL_LOG_LEN   64
#define DUEL_PILE_MAX  80   /* 墓地/除外堆叠上限（超出仅显示前 80 张） */

/* 单个可选项 */
typedef struct {
    char label[DUEL_LABEL_LEN];
    /* 单选类响应（responsei） */
    int32_t respi;
    /* 多选类响应（responseb）：card index + 位置信息由引擎在提交时组装 */
    int index;          /* 多选时的序号，0..n-1 */
    int is_multi;       /* 1=参与多选集合 */
    int release_param;  /* 祭品贡献值（TRIBUTE 用）：1=普通, 2=双祭品。其它类型为 1 */
} duel_choice;

/* 等待人类操作的请求 */
typedef struct {
    int active;
    int kind;           /* DUEL_REQ_* 见下 */
    char prompt[DUEL_PROMPT_LEN];
    int min, max;
    int cancelable;
    int nchoices;
    duel_choice choices[DUEL_MAX_CHOICES];
    int allow_ok;       /* 多选时是否显示 OK */
} duel_request;

enum {
    DUEL_REQ_NONE = 0,
    DUEL_REQ_IDLE,       /* responsei = (idx<<16)|type */
    DUEL_REQ_BATTLE,     /* responsei = (idx<<16)|type */
    DUEL_REQ_CHAIN,      /* responsei = idx or -1 */
    DUEL_REQ_POSITION,   /* responsei = pos */
    DUEL_REQ_OPTION,     /* responsei = opt idx */
    DUEL_REQ_YESNO,      /* responsei = 0/1 */
    DUEL_REQ_CARD,       /* responseb: card index list */
    DUEL_REQ_TRIBUTE,    /* responseb: card index list */
    DUEL_REQ_UNSELECT,   /* responseb: card index list */
    DUEL_REQ_PLACE,      /* responseb: {player,loc,seq} */
};

/* 快照 */
typedef struct {
    int version;                /* 每次更新自增，UI 据此刷新 */
    int running;
    int finished;
    int winner;                 /* 0/1, -1 平局, -2 未结束 */
    int turn;
    int phase;
    int32_t lp[2];
    int hand_n;                 /* 玩家0手牌 */
    uint32_t hand[DUEL_MAX_HAND];
    int mz_n[2];                /* 怪兽区格子数（固定 DUEL_MAX_MZONE） */
    uint32_t mz[2][DUEL_MAX_MZONE];   /* 按格子索引，0=空 */
    uint8_t  mz_pos[2][DUEL_MAX_MZONE]; /* 位置字节（0x1 表侧攻/0x4 表侧守/0x8 里侧） */
    int32_t  mz_atk[2][DUEL_MAX_MZONE]; /* 场上实时攻击力（-1=未知） */
    int32_t  mz_def[2][DUEL_MAX_MZONE]; /* 场上实时守备力（-1=未知） */
    int sz_n[2];                /* 魔法陷阱区格子数（含第6格=场地魔法） */
    uint32_t sz[2][DUEL_MAX_SZONE];
    uint8_t  sz_pos[2][DUEL_MAX_SZONE];
    /* 以下为"堆叠型"区域，只给最上面一张 + 总数（完整列表太长，屏上放不下） */
    int grave_n[2];             /* 墓地张数 */
    uint32_t grave_top[2];      /* 墓地最上面一张（通常是最新） */
    /* 墓地完整列表（供弹出层滚动查看；上限 DUEL_PILE_MAX） */
    uint32_t grave_list[2][DUEL_PILE_MAX];
    int removed_n[2];           /* 除外张数 */
    uint32_t removed_top[2];
    uint32_t removed_list[2][DUEL_PILE_MAX];
    uint8_t  removed_list_pos[2][DUEL_PILE_MAX];  /* 每张的 position（判断里侧除外） */
    int extra_n[2];             /* 额外卡组张数（内容不可见） */
    int deck_n[2];              /* 主卡组张数 */
    char event[DUEL_PROMPT_LEN]; /* 最近事件文本 */
    int opp_hand_n;              /* 对手(玩家1)手牌数量 */
    /* 对手手牌明细：只有被效果公开(EFFECT_PUBLIC → POS_FACEUP)的才给真实卡号，
     * 其余为 0（盖牌背）。数量固定 10 格展示。 */
    int opp_hand_slots;
    uint32_t opp_hand[DUEL_MAX_HAND];
    uint8_t  opp_hand_revealed[DUEL_MAX_HAND];  /* 1=公开可见 */
    int opp_deck_n;              /* 对手牌堆剩余 */
    int my_deck_n;               /* 我方牌堆剩余 */
    /* 当前连锁（chain）：chain_n=当前连锁数，chain_card[]=每层发动的卡 */
    int chain_n;
    uint32_t chain_card[8];
    /* 动作日志（最近若干条，最新的在尾部） */
    int log_n;
    char log[DUEL_LOG_LINES][DUEL_LOG_LEN];
} duel_snapshot;

/* ---------- 生命周期 ---------- */

/* 加载 ocgcore（dlopen）、建两套卡组、起线程。成功返回 0。 */
int  duel_start(uint32_t seed);
void duel_stop(void);

/* 供 UI 线程调用：取快照与请求的副本（内部加锁） */
void duel_get_snapshot(duel_snapshot *out);
/* 是否正在等待人类响应；返回 1 时 *req 填好 */
int  duel_get_request(duel_request *out, int *version);

/* UI 应答接口 -------------------------------------------------- */
/* 单选：直接给 choice 下标 */
void duel_answer_choice(int choice_idx);
/* 多选：selected[] 中是各 choice 的下标集合 */
void duel_answer_multi(const int *selected, int n);
/* 结束阶段 / 取消（取消时发 -1，或按语义结束） */
void duel_answer_end_phase(void);
void duel_answer_cancel(void);

/* 卡名查询（从 duel_data.h 的卡表） */
const char *duel_card_name(uint32_t code);
/* 卡类型/攻防查询；返回 0 表示未知卡 */
uint32_t duel_card_type(uint32_t code);
int32_t  duel_card_atk(uint32_t code);
int32_t  duel_card_def(uint32_t code);
/* 类型大类，便于 UI 分色：0=怪兽 1=魔法 2=陷阱 3=未知 */
int      duel_card_class(uint32_t code);
/* 位置字节是否里侧（盖放） */
int      duel_pos_facedown(uint8_t pos);
/* 卡片完整信息（供"卡片详情区"显示）。任意字段未知则填 0/-1。 */
typedef struct {
    uint32_t code;
    const char *name;
    int cls;          /* 0=怪兽 1=魔法 2=陷阱 3=未知 */
    int subtype;      /* 细分：0通常/1效果/2仪式/3融合/4同调/5超量/6连接/7普通魔法/8速攻/9永续/10装备/11场地/12反击/13其他 */
    int level;        /* 等级/阶级/连接数（无则 -1） */
    int atk, def;     /* 无则 -1 */
    int attr, race;   /* 属性/种族位掩码 */
    int facedown;     /* 1=里侧，详情应隐藏 */
    const char *desc; /* 效果文本（英文） */
} duel_card_info;

void duel_card_get_info(uint32_t code, duel_card_info *out);
/* 位置/属性/种族的中文文本（英文，因板上无中文字库） */
const char *duel_attr_name(int attr);
const char *duel_race_name(int race);
const char *duel_subtype_name(const duel_card_info *ci);

#ifdef __cplusplus
}
#endif
#endif
