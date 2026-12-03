/* duel_ui.c —— 触屏对战界面：手牌/场面/LP + 请求按钮列表 */
#include "duel_ui.h"
#include "duel_engine.h"
#include "duel_data.h"

#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>

#define SCR_W 1024
#define SCR_H 600

#define C_BG      0x14171C
#define C_PANEL   0x1E232B
#define C_BORDER  0x333A44
#define C_TEXT    0xE6E8EB
#define C_MUTED   0x8A939F
#define C_ACCENT  0x4A9EFF
#define C_SEL     0x2E6B4F
#define C_BTN     0x2A303A
#define C_WARN    0xE05A5A
/* 卡片类型配色 —— 参照游戏王实体卡框颜色 */
#define C_NORMAL    0xB8A06A  /* 通常怪兽：土黄 */
#define C_NORMAL_B  0xE0CC96
#define C_EFFECT    0xB06A32  /* 效果怪兽：橙棕 */
#define C_EFFECT_B  0xE09050
#define C_RITUAL    0x3A5A9E  /* 仪式：蓝 */
#define C_RITUAL_B  0x5A82C8
#define C_FUSION    0x8A4A9E  /* 融合：紫 */
#define C_FUSION_B  0xB878C8
#define C_SYNCHRO   0xC8C8D2  /* 同调：银白 */
#define C_SYNCHRO_B 0xFFFFFF
#define C_XYZ       0x2A2A32  /* 超量：黑 */
#define C_XYZ_B     0x8A8A9A
#define C_LINK      0x25407A  /* 连接：深蓝 */
#define C_LINK_B    0x4A6FB8
#define C_MON       0x6A6A6A  /* 其他怪兽兜底 */
#define C_MON_B     0x9A9A9A
#define C_SPELL     0x2E7A6A  /* 魔法：青绿 */
#define C_SPELL_B   0x50B49E
#define C_TRAP      0x9E3A6A  /* 陷阱：玫红 */
#define C_TRAP_B    0xD06A9A
#define C_SET       0x3A3A3A  /* 里侧盖放：灰 */
#define C_SET_B     0x6A6A6A
#define C_FZONE_B   0xC8A050   /* 场地魔法区：金边 */
#define C_PZONE_B   0x50A0C8   /* 灵摆区：青边 */

static lv_obj_t *g_screen;
static lv_obj_t *g_back_cb_obj;
static void (*g_back_cb)(void);

/* 顶部信息 */
static lv_obj_t *lbl_turn, *lbl_lp0, *lbl_lp1, *lbl_event, *lbl_prompt;
/* 场面：怪兽区 7 格 + 魔法陷阱区 8 格（双方） */
static lv_obj_t *mz0[7], *mz1[7];
static lv_obj_t *mz0lbl[7], *mz1lbl[7];
static lv_obj_t *sz0[8], *sz1[8];
/* 额外怪兽区：2 个物理格，双方共用；ring[0]=我方圈(青), ring[1]=对手圈(橙) */
static lv_obj_t *emz_cell[2];
static lv_obj_t *emz_lbl[2];
static lv_obj_t *emz_ring[2][2];
uint32_t g_emz_code[2];   /* 每个额外怪物格当前占用的卡号（0=空） */
uint8_t  g_emz_owner[2];  /* 0=我方 1=对手 */
static lv_obj_t *sz0lbl[8], *sz1lbl[8];
/* 手牌 */
#define HAND_SLOTS 16
static lv_obj_t *hand_row;          /* 手牌横向滚动容器 */
static lv_obj_t *hand_btn[HAND_SLOTS];
static lv_obj_t *hand_lbl[HAND_SLOTS];
/* 选项区 */
/* 选项区改为可滚动动态列表（不再限制 10 个），并按类别分组可折叠 */
#define OPT_GROUP_MAX 8
static lv_obj_t *opt_container;      /* 总容器 */
static lv_obj_t *opt_btn_row;        /* 分支按钮横向行 */
static lv_obj_t *opt_body_area;      /* 展开的条目区（纵向滚动） */
static lv_obj_t *opt_grp_title[OPT_GROUP_MAX];
static lv_obj_t *opt_grp_body[OPT_GROUP_MAX];
static int       opt_grp_open[OPT_GROUP_MAX];
static int       opt_grp_kind[OPT_GROUP_MAX];
static int       opt_grp_count[OPT_GROUP_MAX];
static duel_request g_cur_req;      /* 当前请求副本，切换分支时重建条目用 */
static int g_cur_open = -1;         /* 当前展开的分支序号(-1=无) */
static lv_obj_t *btn_ok, *btn_cancel;
static lv_obj_t *btn_restart;
/* 右侧信息栏 */
static lv_obj_t *lbl_oppinfo;      /* 对手手牌/牌堆 */
static lv_obj_t *lbl_ai_zones;     /* AI 的 卡组/额外/墓地/除外 数量提示 */
static lv_obj_t *lbl_my_zones;
/* 独立区域格子：每方 卡组/额外/墓地/除外 各一格 */
static lv_obj_t *slot_deck[2], *slot_extra[2], *slot_grave[2], *slot_rfg[2];
static lv_obj_t *slot_deck_l[2], *slot_extra_l[2], *slot_grave_l[2], *slot_rfg_l[2];
static lv_obj_t *lbl_log;          /* 动作日志 */
static lv_obj_t *cardinfo_panel;   /* 卡片详情面板 */
static lv_obj_t *lbl_cardinfo;     /* 卡片详情文本 */
/* 对手手牌展示区（被效果公开时才显示内容，否则显示盖牌背） */
#define OPP_HAND_SLOTS 10
static lv_obj_t *opp_hand_btn[OPP_HAND_SLOTS];
static lv_obj_t *opp_hand_lbl[OPP_HAND_SLOTS];
/* 墓地/除外 弹出列表层（点墓地弹出，点别处收起） */
static lv_obj_t *pile_popup;
static lv_obj_t *pile_title;
static lv_obj_t *pile_list;      /* 滚动容器 */
static int g_pile_open_owner;    /* -1=关闭, 0=我方, 1=对手 */
static int g_pile_kind;          /* 0=墓地 1=除外 */
static uint32_t g_detail_code;     /* 当前详情卡 */

static int ui_last_req_version = -1;
static int ui_answered_ver = -1;   /* 已经提交过答案的请求版本；防止一次点击重复提交 */
static int ui_last_req_fp = -1;   /* 请求指纹：同指纹重复渲染不清空多选状态 */
static int ui_last_snap_version = -1;
static int ui_multi_mode;
static int ui_multi_sel[DUEL_MAX_CHOICES];
static int ui_multi_n;
static lv_timer_t *g_timer;

static const char *phase_name(int ph)
{
    switch (ph) {
    case 0x01: return "Draw";
    case 0x02: return "Standby";
    case 0x04: return "Main1";
    case 0x08: return "BP Start";
    case 0x10: return "Battle Step";
    case 0x20: return "Damage";
    case 0x40: return "Damage Calc";
    case 0x80: return "Battle";
    case 0x100: return "Main2";
    case 0x200: return "End";
    default: return "-";
    }
}

/* ---------- 创建控件 ---------- */
static lv_obj_t *mk_panel(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, 4, 0);
    return o;
}

static lv_obj_t *mk_label(lv_obj_t *parent, int x, int y, int w, int h,
                          const char *txt, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, h);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}


/* 按卡片类型与正/背面给格子填底/边色，并生成显示文本 */
/* owner_is_me: 1=这张卡属于玩家0（我方），0=属于对手。
 * 保密规则与上游 single_duel.cpp 一致：
 *   - 里侧盖放的牌，只有主人看得见内容；对手只能看到"有个盖牌"
 *   - 上游是网络模式由服务端把 code 改 0；这里是本地对局，直接在此裁剪 */
static void apply_card_style(lv_obj_t *cell, lv_obj_t *lbl, uint32_t code,
                             uint8_t pos, int owner_is_me, int32_t atk_rt, int32_t def_rt)
{
    int facedown = duel_pos_facedown(pos);
    int cls = duel_card_class(code);      /* 0=怪兽 1=魔法 2=陷阱 3=未知 */
    /* 守备表示只对「怪兽卡」有意义。
     * 注意：POS_FACEUP=0x5 本身就含 0x4 位，所以对魔法/陷阱卡用 0x4 判断会误报守备。
     * 必须限定 cls==0（怪兽）才判守备。 */
    int defense_pos = (cls == 0) && (pos & 0x4) != 0 && !facedown;
    /* 对手的里侧盖牌：内容不可见（模拟上游 code=0） */
    int hidden = facedown && !owner_is_me;
    uint32_t bg, bd;
    if (facedown) {
        bg = C_SET; bd = C_SET_B;
    } else if (cls == 0) {
        /* 怪兽细分：按游戏王卡框传统配色 */
        uint32_t t = duel_card_type(code);
        if (t & 0x40u)        { bg = C_FUSION;  bd = C_FUSION_B;  }  /* 融合 紫 */
        else if (t & 0x2000u) { bg = C_SYNCHRO; bd = C_SYNCHRO_B; }  /* 同调 银白 */
        else if (t & 0x800000u){ bg = C_XYZ;    bd = C_XYZ_B;     }  /* 超量 黑 */
        else if (t & 0x4000000u){ bg = C_LINK;  bd = C_LINK_B;    }  /* 连接 深蓝 */
        else if (t & 0x80u)   { bg = C_RITUAL;  bd = C_RITUAL_B;  }  /* 仪式 蓝 */
        else if (t & 0x10u)   { bg = C_NORMAL;  bd = C_NORMAL_B;  }  /* 通常 土黄 */
        else                  { bg = C_EFFECT;  bd = C_EFFECT_B;  }  /* 效果 橙棕 */
    } else if (cls == 1) {
        bg = C_SPELL; bd = C_SPELL_B;
    } else if (cls == 2) {
        bg = C_TRAP;  bd = C_TRAP_B;
    } else {
        bg = C_PANEL; bd = C_BORDER;
    }
    lv_obj_set_style_bg_color(cell, lv_color_hex(bg), 0);
    /* 边框一律用类型色：归属圈画在框外，不能和这里撞色 */
    lv_obj_set_style_border_width(cell, 1, 0);
    lv_obj_set_style_border_color(cell, lv_color_hex(bd), 0);

    /* 守备表示：格内左侧醒目竖条。用 user_data 魔数标记，不依赖子对象 index。 */
    {
        #define BAR_TAG ((void*)(uintptr_t)0xB0B0)
        lv_obj_t *bar = NULL;
        uint32_t cc = lv_obj_get_child_count(cell);
        for (uint32_t bi = 0; bi < cc; ++bi) {
            lv_obj_t *ch = lv_obj_get_child(cell, bi);
            if (ch && lv_obj_get_user_data(ch) == BAR_TAG) { bar = ch; break; }
        }
        int want_bar = (defense_pos && !facedown && code != 0);
        if (want_bar) {
            if (!bar) {
                bar = lv_obj_create(cell);
                lv_obj_remove_style_all(bar);
                lv_obj_set_user_data(bar, BAR_TAG);
                lv_obj_set_size(bar, 3, lv_obj_get_height(cell) - 4);
                lv_obj_set_style_bg_color(bar, lv_color_hex(0xFFD54F), 0);
                lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
                lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
            }
            lv_obj_set_pos(bar, 1, 2);
            lv_obj_clear_flag(bar, LV_OBJ_FLAG_HIDDEN);
        } else if (bar) {
            lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
        }
        #undef BAR_TAG
    }

    /* 攻防行 label：固定为 index 1（先创建）。守备竖条必须后创建（index 2），
     * 否则会张冠李戴。这里保证顺序：若 index1 不存在则建之。 */

    /* 先确保 stat label 存在于 index 1 */
    {
        uint32_t cc = lv_obj_get_child_count(cell);
        if (cc < 2) {
            lv_obj_t *al = lv_label_create(cell);
            lv_obj_set_style_text_font(al, &lv_font_montserrat_12, 0);
        }
    }
    #define STAT_LBL(cell) (lv_obj_get_child_count(cell) >= 2 ? lv_obj_get_child(cell, 1) : NULL)

    if (code == 0) {
        lv_label_set_text(lbl, "");
        lv_obj_t *al = STAT_LBL(cell);
        if (al) lv_label_set_text(al, "");
        return;
    }
    if (hidden) {   /* 对手盖牌：只显示 ? */
        lv_label_set_text(lbl, "?");
        lv_obj_set_style_text_color(lbl, lv_color_hex(C_TEXT), 0);
        { lv_obj_t *al = STAT_LBL(cell); if (al) lv_label_set_text(al, ""); }
        return;
    }
    if (facedown) {
        /* 自己的盖牌：可确认内容，但标注 set */
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xCFCFCF), 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
        lv_label_set_text_fmt(lbl, "%s", duel_card_name(code));
        lv_obj_set_pos(lbl, 2, 1);
        lv_obj_set_size(lbl, lv_obj_get_width(cell) - 4, lv_obj_get_height(cell) - 15);
        {
            lv_obj_t *al = STAT_LBL(cell);
            if (!al) {
                al = lv_label_create(cell);
                lv_obj_set_style_text_font(al, &lv_font_montserrat_12, 0);
            }
            lv_label_set_text(al, "(set)");
            lv_obj_set_pos(al, 2, lv_obj_get_height(cell) - 14);
            lv_obj_set_size(al, lv_obj_get_width(cell) - 4, 12);
            lv_obj_set_style_text_color(al, lv_color_hex(0xCFCFCF), 0);
        }
        return;
    }

    /* 浅底卡片用深色字 */
    int light_bg = (bg == C_NORMAL || bg == C_SYNCHRO);
    uint32_t fg = light_bg ? 0x1A1A1A : C_TEXT;
    lv_obj_set_style_text_color(lbl, lv_color_hex(fg), 0);

    if (cls == 0) {
        /* 怪兽：名字占上部（可裁切、不换行），攻防固定贴底行 */
        int ch = lv_obj_get_height(cell);
        int cw = lv_obj_get_width(cell);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);   /* 名字过长直接裁掉，不挤占 */
        lv_label_set_text(lbl, duel_card_name(code));
        lv_obj_set_pos(lbl, 2, 1);
        lv_obj_set_size(lbl, cw - 4, ch - 15);

        lv_obj_t *al = STAT_LBL(cell);
        if (!al) {
            al = lv_label_create(cell);
            lv_obj_set_style_text_font(al, &lv_font_montserrat_12, 0);
        }
        {
            int32_t A = (atk_rt >= 0) ? atk_rt : duel_card_atk(code);
            int32_t D = (def_rt >= 0) ? def_rt : duel_card_def(code);
            /* 守备表示加 "D" 前缀，攻/防可辨 */
            if (defense_pos) lv_label_set_text_fmt(al, "D %d/%d", (int)A, (int)D);
            else             lv_label_set_text_fmt(al, "%d/%d", (int)A, (int)D);
        }
        lv_obj_set_pos(al, 2, ch - 14);
        lv_obj_set_size(al, cw - 4, 12);
        lv_obj_set_style_text_color(al, lv_color_hex(fg), 0);
    } else {
        /* 魔法/陷阱：只显示名字（可裁），清掉可能残留的攻防行 */
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
        lv_label_set_text(lbl, duel_card_name(code));
        lv_obj_set_pos(lbl, 2, 1);
        lv_obj_set_size(lbl, lv_obj_get_width(cell) - 4, lv_obj_get_height(cell) - 2);
        { lv_obj_t *al = STAT_LBL(cell); if (al) lv_label_set_text(al, ""); }
    }
    #undef STAT_LBL
}

/* 渲染卡片详情到右侧面板 */
static void render_card_detail(uint32_t code, int facedown, int owner_is_me)
{
    if (code == 0) {
        lv_label_set_text(lbl_cardinfo, "Tap a card to\nsee details");
        lv_obj_set_style_text_color(lbl_cardinfo, lv_color_hex(C_MUTED), 0);
        return;
    }
    /* 只有"对手的里侧盖牌"才不可知；自己的盖牌随便看 */
    if (facedown && !owner_is_me) {
        lv_label_set_text(lbl_cardinfo, "Face-down card\n(unknown)");
        lv_obj_set_style_text_color(lbl_cardinfo, lv_color_hex(C_MUTED), 0);
        return;
    }
    duel_card_info ci;
    duel_card_get_info(code, &ci);
    char buf[1024];
    int n = 0;
    n += snprintf(buf + n, sizeof buf - n, "%s\n", ci.name ? ci.name : "?");
    n += snprintf(buf + n, sizeof buf - n, "Type: %s\n", duel_subtype_name(&ci));
    if (ci.cls == 0) {
        n += snprintf(buf + n, sizeof buf - n, "Attr: %s  Race: %s\n",
                      duel_attr_name(ci.attr), duel_race_name(ci.race));
        if (ci.level >= 0)
            n += snprintf(buf + n, sizeof buf - n, "Level: %d   ", ci.level);
        n += snprintf(buf + n, sizeof buf - n, "ATK %d / DEF %d\n", ci.atk, ci.def);
    }
    if (facedown) n += snprintf(buf + n, sizeof buf - n, "\n[Face-down on field]\n");
    /* 效果文本 */
    n += snprintf(buf + n, sizeof buf - n, "\n%s", (ci.desc && ci.desc[0]) ? ci.desc : "(no effect text)");
    lv_label_set_text(lbl_cardinfo, buf);
    lv_obj_set_style_text_color(lbl_cardinfo, lv_color_hex(C_TEXT), 0);
}

/* 每格当前内容，供点击查看详情。
 * 分四组：AI怪兽7 / AI魔陷8 / 我方怪兽7 / 我方魔陷8 / 手牌10 */
#define GRP_AI_MZ  0
#define GRP_AI_SZ  1
#define GRP_MY_MZ  2
#define GRP_MY_SZ  3
#define GRP_HAND   4
#define GRP_GRAVE  5   /* 墓地（仅显示顶卡，点击看顶卡详情） */
#define GRP_RFG    6
#define GRP_OPP_HAND 7  /* 对手手牌（仅公开的可见） */
static uint32_t g_slot_code[8][10];
static uint8_t  g_slot_fd[8][10];
static uint8_t  g_slot_owner[8][10];   /* 1=我方卡 0=对手卡 */
static uint32_t g_slot_idx;   /* 打包 group*16+slot 传给回调 */

static void card_click_cb(lv_event_t *e)
{
    uintptr_t v = (uintptr_t)lv_event_get_user_data(e);
    int grp = (int)(v / 16), slot = (int)(v % 16);
    uint32_t code = g_slot_code[grp][slot];
    int fd = g_slot_fd[grp][slot];
    int owner_is_me = g_slot_owner[grp][slot];
    /* 对手的里侧盖牌：详情也不给内容（code 置 0，走"未知"分支） */
    if (fd && !owner_is_me) code = 0;
    g_detail_code = code;
    render_card_detail(code, fd, owner_is_me);
}

/* 给某格绑定点击事件（只需绑一次） */
static void bind_card_click(lv_obj_t *obj, int grp, int slot)
{
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(obj, card_click_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)(grp * 16 + slot));
}

/* ---------- 墓地/除外 弹出列表 ---------- */
/* 点列表中的一行 -> 在右侧卡片详情区显示该卡（墓地/除外是公开区，完整信息） */
static void pile_row_click_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    uint32_t code = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (!code) return;
    g_detail_code = code;
    render_card_detail(code, 0, 1);   /* facedown=0, owner_is_me=1(公开可见) */
}
/* 填充列表内容（owner=0 我方 1 对手；kind=0 墓地 1 除外） */
static void pile_fill(const duel_snapshot *s, int owner, int kind)
{
    /* 清空旧内容 */
    lv_obj_clean(pile_list);

    const uint32_t *list = kind == 0 ? s->grave_list[owner] : s->removed_list[owner];
    const uint8_t *posl = (kind == 1) ? s->removed_list_pos[owner] : NULL;
    int n = kind == 0 ? s->grave_n[owner] : s->removed_n[owner];
    int cap = n > DUEL_PILE_MAX ? DUEL_PILE_MAX : n;
    int owner_is_me = (owner == 0);

    lv_label_set_text_fmt(pile_title, "%s - %s  (%d cards)",
                          owner == 0 ? "YOUR" : "AI",
                          kind == 0 ? "Graveyard" : "Banished", n);

    if (cap == 0) {
        lv_obj_t *e = lv_label_create(pile_list);
        lv_label_set_text(e, "(empty)");
        lv_obj_set_style_text_color(e, lv_color_hex(C_MUTED), 0);
        lv_obj_set_style_text_font(e, &lv_font_montserrat_14, 0);
        return;
    }
    /* 最新的在最上面（墓地末尾是最新），逐行列出 */
    for (int i = cap - 1; i >= 0; --i) {
        uint32_t code = list[i];
        /* 除外区的里侧卡：对对手保密（和盖放规则一致） */
        int hidden = 0;
        if (kind == 1 && posl && !owner_is_me && duel_pos_facedown(posl[i]))
            hidden = 1;
        lv_obj_t *row = lv_obj_create(pile_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, 26);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        /* 按卡片类型着色（里侧除外用盖放灰） */
        int cls = hidden ? 3 : duel_card_class(code);
        uint32_t bg = hidden ? C_SET : (cls == 0 ? C_MON : cls == 1 ? C_SPELL : cls == 2 ? C_TRAP : C_PANEL);
        lv_obj_set_style_bg_color(row, lv_color_hex(bg), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 2, 0);
        lv_obj_t *t = lv_label_create(row);
        char tb[96];
        if (hidden)
            snprintf(tb, sizeof tb, "%d. (face-down)", i + 1);
        else if (cls == 0)
            snprintf(tb, sizeof tb, "%d. %s  (%d/%d)", i + 1, duel_card_name(code),
                     (int)duel_card_atk(code), (int)duel_card_def(code));
        else
            snprintf(tb, sizeof tb, "%d. %s", i + 1, duel_card_name(code));
        lv_label_set_text(t, tb);
        int light = (bg == C_NORMAL || bg == C_SYNCHRO);
        lv_obj_set_style_text_color(t, lv_color_hex(light ? 0x1A1A1A : C_TEXT), 0);
        lv_obj_set_style_text_font(t, &lv_font_montserrat_12, 0);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 6, 0);
        /* 点该行 -> 右侧显示卡片详情 */
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, pile_row_click_cb, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)(hidden ? 0 : code));
    }
}

/* 打开/关闭弹层 */
static void pile_close(void)
{
    if (pile_popup) lv_obj_add_flag(pile_popup, LV_OBJ_FLAG_HIDDEN);
    g_pile_open_owner = -1;
}
static void pile_open(const duel_snapshot *s, int owner, int kind)
{
    pile_fill(s, owner, kind);
    lv_obj_clear_flag(pile_popup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(pile_popup);
    g_pile_open_owner = owner;
    g_pile_kind = kind;
}

/* 墓地格点击：弹出/收起切换 */
/* 额外怪兽格点击：显示当前占用方的卡详情 */
static void emz_click_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    /* 由渲染阶段记录的归属决定；用全局表存 */
    extern uint32_t g_emz_code[2];
    extern uint8_t  g_emz_owner[2];
    if (k < 0 || k > 1 || g_emz_code[k] == 0) return;
    g_detail_code = g_emz_code[k];
    render_card_detail(g_emz_code[k], 0, g_emz_owner[k] == 0);
}

static void pile_click_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    /* user_data = owner*2 + kind  (kind: 0=墓地 1=除外) */
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    int owner = (int)(v / 2), kind = (int)(v % 2);
    duel_snapshot s;
    duel_get_snapshot(&s);
    /* 同格再点则收起 */
    if (g_pile_open_owner == owner && g_pile_kind == kind) { pile_close(); return; }
    pile_open(&s, owner, kind);
}

/* 点空白处收起：整屏背景加一个点击层（放在弹层之下、其它控件之上） */
static void bg_click_cb(lv_event_t *e)
{
    if (g_pile_open_owner < 0) return;
    /* 取点击坐标；落在弹层矩形内则不关闭（点击弹层内部/子控件冒泡上来时） */
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;          /* 无输入设备（程序化事件）不关闭，避免误关 */
    {
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        lv_area_t a;
        if (pile_popup) {
            lv_obj_get_coords(pile_popup, &a);
            if (pt.x >= a.x1 && pt.x <= a.x2 && pt.y >= a.y1 && pt.y <= a.y2)
                return;          /* 点在弹层内：不关 */
        }
    }
    pile_close();
}

/* ---------- 选项按钮回调 ---------- */

/* 计算已选项的"值总和"：TRIBUTE 用 release_param 累加，其它多选按张数。
 * 对应上游 CheckSelectTribute / check_sum_trib 的语义。 */
static int multi_value_sum(const duel_request *req)
{
    int sum = 0;
    for (int i = 0; i < ui_multi_n; ++i) {
        int ci = ui_multi_sel[i];
        if (ci < 0 || ci >= req->nchoices) continue;
        int rp = req->choices[ci].release_param;
        sum += (rp > 0 ? rp : 1);
    }
    return sum;
}

/* 多选时刷新条目高亮：已选的条目改绿底 + 勾选标记 */
static void refresh_multi_highlight(void)
{
    uint32_t n = lv_obj_get_child_count(opt_body_area);
    for (uint32_t k = 0; k < n; ++k) {
        lv_obj_t *it = lv_obj_get_child(opt_body_area, k);
        if (!it) continue;
        int cidx = (int)(intptr_t)lv_obj_get_user_data(it);   /* 该条目对应的 choice 下标 */
        int sel = 0;
        for (int i = 0; i < ui_multi_n; ++i) if (ui_multi_sel[i] == cidx) { sel = 1; break; }
        /* 遍历它内部的 label，加/去 "> " 前缀 */
        uint32_t lc = lv_obj_get_child_count(it);
        for (uint32_t j = 0; j < lc; ++j) {
            lv_obj_t *l = lv_obj_get_child(it, j);
            const char *t = lv_label_get_text(l);
            if (!t) continue;
            if (sel && t[0] != '>') lv_label_set_text_fmt(l, "> %s", t);
            else if (!sel && t[0] == '>' && t[1] == ' ') lv_label_set_text(l, t + 2);
        }
        lv_obj_set_style_bg_color(it, lv_color_hex(sel ? 0x2E6B4F : C_BTN), 0);
    }
}

static void opt_click_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    int ci = (int)(intptr_t)lv_event_get_user_data(e);   /* 直接是 choice 下标 */

    duel_request req;
    int ver;
    if (!duel_get_request(&req, &ver)) return;
    if (ver == ui_answered_ver) return;   /* 本请求已提交过，忽略后续点击 */

    if (req.kind == DUEL_REQ_CARD || req.kind == DUEL_REQ_TRIBUTE ||
        req.kind == DUEL_REQ_UNSELECT || req.kind == DUEL_REQ_PLACE) {
        /* 多选：切换选择状态 */
        int found = -1;
        for (int i = 0; i < ui_multi_n; ++i)
            if (ui_multi_sel[i] == ci) { found = i; break; }
        if (found >= 0) {
            for (int i = found; i < ui_multi_n - 1; ++i) ui_multi_sel[i] = ui_multi_sel[i + 1];
            ui_multi_n--;
        } else {
            if (ui_multi_n < req.max || req.max == 0) {
                ui_multi_sel[ui_multi_n++] = ci;
            } else if (ui_multi_n > 0) {
                ui_multi_sel[ui_multi_n - 1] = ci;   /* 已满则替换最后一个 */
            }
        }
        ui_multi_mode = 1;
        refresh_multi_highlight();
        /* 祭品选择按 release_param 的"值总和"判断是否够（上游 CheckSelectTribute 语义） */
        int vsum = multi_value_sum(&req);
        int need = req.min > 0 ? req.min : 1;
        int vmax = req.max > 0 ? req.max : need;
        if (vsum >= need && vsum <= vmax && req.max == req.min) {
            /* 恰好满足且唯一解 → 自动提交（记录版本，防止同一次点击二次提交） */
            duel_answer_multi(ui_multi_sel, ui_multi_n);
            ui_answered_ver = ver;
            ui_multi_n = 0;
            lv_obj_add_flag(btn_ok, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(btn_cancel, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clean(opt_body_area);
        } else if (vsum < need) {
            lv_label_set_text_fmt(lbl_prompt, "%s  %d/%d", req.prompt, vsum, need);
        } else {
            lv_label_set_text_fmt(lbl_prompt, "%s  %d/%d  - press OK", req.prompt, vsum, need);
        }
        return;
    }
    /* 单选：直接提交 */
    duel_answer_choice(ci);
}

static void ok_click_cb(lv_event_t *e)
{
    (void)e;
    duel_request req; int ver;
    if (!duel_get_request(&req, &ver)) return;
    if (ver == ui_answered_ver) return;      /* 已提交过 */
    if (ui_multi_n <= 0) return;             /* 没选任何东西，不提交 */
    if (req.kind == DUEL_REQ_CARD || req.kind == DUEL_REQ_TRIBUTE ||
        req.kind == DUEL_REQ_UNSELECT || req.kind == DUEL_REQ_PLACE) {
        /* 必须满足 core 的最小值（祭品值总和），否则 core 会 RETRY */
        int need = req.min > 0 ? req.min : 1;
        int vsum = multi_value_sum(&req);
        if (vsum < need) {
            lv_label_set_text_fmt(lbl_prompt, "Need %d more (have %d/%d)",
                                  need - vsum, vsum, need);
            return;
        }
        duel_answer_multi(ui_multi_sel, ui_multi_n);
        ui_answered_ver = ver;
        ui_multi_n = 0;
        ui_multi_mode = 0;
        refresh_multi_highlight();
    }
}

static void cancel_click_cb(lv_event_t *e)
{
    (void)e;
    ui_multi_n = 0; ui_multi_mode = 0;
    duel_answer_cancel();
}

static const char *opt_cat_name(int c);   /* 前置声明 */
static int opt_category(const char *label);

/* 生成第 idx 个分支的条目到 opt_body_area（互斥：其它分支的条目被清掉） */
static void render_group_body(const duel_request *req, int idx)
{
    if (idx < 0 || idx >= OPT_GROUP_MAX) return;
    int c = opt_grp_kind[idx];          /* 该按钮对应的类别 */

    lv_obj_clean(opt_body_area);        /* 只显示一个分支 */
    g_cur_open = idx;

    int groupable = (req->kind == DUEL_REQ_IDLE || req->kind == DUEL_REQ_BATTLE);
    for (int i = 0; i < req->nchoices; ++i) {
        int cat = groupable ? opt_category(req->choices[i].label) : 7;
        if (cat != c) continue;
        lv_obj_t *it = lv_btn_create(opt_body_area);
        lv_obj_remove_style_all(it);
        lv_obj_set_width(it, LV_PCT(100));
        lv_obj_set_height(it, 34);
        lv_obj_set_style_bg_color(it, lv_color_hex(C_BTN), 0);
        lv_obj_set_style_bg_opa(it, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(it, 3, 0);
        lv_obj_t *il = lv_label_create(it);
        lv_label_set_text(il, req->choices[i].label);
        lv_obj_set_style_text_font(il, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(il, lv_color_hex(C_TEXT), 0);
        lv_obj_align(il, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_add_event_cb(it, opt_click_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        lv_obj_set_user_data(it, (void*)(intptr_t)i);   /* 供多选高亮反查 */
    }
    /* 高亮当前分支按钮 */
    for (int k = 0; k < OPT_GROUP_MAX; ++k) {
        if (!opt_grp_title[k]) continue;
        if (!lv_obj_is_valid(opt_grp_title[k])) continue;
        uint32_t col = (k == idx) ? 0x3D6BA8 : 0x2F4A78;
        lv_obj_set_style_bg_color(opt_grp_title[k], lv_color_hex(col), 0);
    }
}

/* 分支按钮点击：展开该分支（再点同一分支则收起） */
static void opt_group_toggle_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= OPT_GROUP_MAX || !opt_grp_title[idx]) return;

    if (g_cur_open == idx) {
        /* 收起 */
        lv_obj_clean(opt_body_area);
        g_cur_open = -1;
        lv_obj_set_style_bg_color(opt_grp_title[idx], lv_color_hex(0x2F4A78), 0);
    } else {
        render_group_body(&g_cur_req, idx);
    }
}

/* 从选项标签推断类别（用于分组折叠） */
static int opt_category(const char *label)
{
    if (!label) return 0;
    if (strncmp(label, "Summon", 6) == 0)      return 0;
    if (strncmp(label, "Spsummon", 8) == 0)    return 1;
    if (strncmp(label, "Activate", 8) == 0)    return 2;
    if (strncmp(label, "Set S/T", 7) == 0)     return 3;
    if (strncmp(label, "Set", 3) == 0)         return 4;
    if (strncmp(label, "Reposition", 10) == 0) return 5;
    if (strncmp(label, "MZone", 5) == 0 ||
        strncmp(label, "SZone", 5) == 0)       return 6;
    if (strncmp(label, ">>", 2) == 0)          return 7;   /* 阶段切换 */
    return 7;
}
static const char *opt_cat_name(int c)
{
    switch (c) {
    case 0: return "Summon";
    case 1: return "Special Summon";
    case 2: return "Activate";
    case 3: return "Set Spell/Trap";
    case 4: return "Set Monster";
    case 5: return "Change Position";
    case 6: return "Place on Field";
    default: return "Phase / Other";
    }
}

/* 重建选项列表：按类别分组，每组一个可点击折叠头。条目数不受 10 限制。 */
static void render_request(const duel_request *req)
{
    /* 计算请求指纹：kind/min/max/nchoices/首个标签 都相同 => 视为同一请求，
     * 不清空玩家已做的多选（否则"只能选 1 个"）。 */
    int fp = req->kind * 1000003 + req->min * 10007 + req->max * 101 + req->nchoices;
    if (req->nchoices > 0) {
        const char *t = req->choices[0].label; int h = 0;
        while (t && *t) h = h * 131 + *t++;
        fp = fp * 31 + h;
    }
    if (fp != ui_last_req_fp) {
        ui_last_req_fp = fp;
        ui_multi_mode = 0;
        ui_multi_n = 0;
    }
    lv_label_set_text(lbl_prompt, req->prompt);

    int multi = (req->kind == DUEL_REQ_CARD || req->kind == DUEL_REQ_TRIBUTE ||
                 req->kind == DUEL_REQ_UNSELECT || req->kind == DUEL_REQ_PLACE);

    g_cur_req = *req;                 /* 保存副本供分支切换用 */
    g_cur_open = -1;
    lv_obj_clean(opt_btn_row);        /* 清空按钮行 */
    lv_obj_clean(opt_body_area);      /* 清空条目区 */
    /* 清空组指针，避免上一轮残留的野指针（旧对象已被 clean 销毁） */
    for (int k = 0; k < OPT_GROUP_MAX; ++k) { opt_grp_title[k] = NULL; opt_grp_body[k] = NULL; }

    /* 只有 IDLE / BATTLE 这类"带动作前缀"的请求才按类别分组；
     * 其它（祭品/选卡/放置/连锁/位置/选项/是非）都是纯条目列表，必须整体平铺，
     * 绝不能分组——否则像 "Summoned Skull" 会被误判进 Summon 组，导致在两个组间来回切。 */
    int groupable = (req->kind == DUEL_REQ_IDLE || req->kind == DUEL_REQ_BATTLE);

    /* 统计每类有多少项 */
    int per_cat[OPT_GROUP_MAX];
    memset(per_cat, 0, sizeof per_cat);
    for (int i = 0; i < req->nchoices; ++i)
        per_cat[groupable ? opt_category(req->choices[i].label) : 7]++;

    /* ---- 1) 生成横向并排的分支按钮 ---- */
    int ngrp = 0;
    for (int c = 0; c < OPT_GROUP_MAX; ++c) {
        if (per_cat[c] == 0) continue;
        opt_grp_kind[ngrp] = c;                    /* 按钮序号 -> 类别 */
        opt_grp_count[ngrp] = per_cat[c];
        opt_grp_open[ngrp] = 0;

        lv_obj_t *head = lv_btn_create(opt_btn_row);
        lv_obj_remove_style_all(head);
        lv_obj_set_height(head, 44);
        lv_obj_set_width(head, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(head, 10, 0);
        lv_obj_set_style_bg_color(head, lv_color_hex(0x2F4A78), 0);
        lv_obj_set_style_bg_opa(head, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(head, 5, 0);
        lv_obj_set_style_border_width(head, 1, 0);
        lv_obj_set_style_border_color(head, lv_color_hex(C_ACCENT), 0);
        lv_obj_t *hl = lv_label_create(head);
        lv_label_set_text_fmt(hl, "%s (%d)", opt_cat_name(c), per_cat[c]);
        lv_obj_set_style_text_font(hl, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(hl, lv_color_hex(0xFFFFFF), 0);
        lv_obj_center(hl);
        lv_obj_add_event_cb(head, opt_group_toggle_cb, LV_EVENT_CLICKED, (void*)(intptr_t)ngrp);

        opt_grp_body[ngrp] = NULL;                 /* 条目在打开时才生成 */
        opt_grp_title[ngrp] = head;
        ngrp++;
    }

    /* 按实际占用高度调整按钮行，并让条目区紧贴其下（不浪费空间） */
    {
        lv_obj_update_layout(opt_btn_row);
        int rh = lv_obj_get_height(opt_btn_row);
        if (rh < 46) rh = 46;
        if (rh > 96) rh = 96;   /* 最多两行，超出可滚动 */
        lv_obj_set_pos(opt_body_area, 4, rh + 6);
        int body_h = 244 - (rh + 6) - 4;
        if (body_h < 60) body_h = 60;
        lv_obj_set_height(opt_body_area, body_h);
    }
    /* ---- 2) 展开内容 ---- */
    if (!groupable) {
        /* 非分组请求：隐藏按钮行，直接把所有条目平铺出来，一次点击即可选 */
        lv_obj_add_flag(opt_btn_row, LV_OBJ_FLAG_HIDDEN);
        if (ngrp > 0) render_group_body(req, 0);
        /* 条目区占满整个选项区高度 */
        lv_obj_set_pos(opt_body_area, 4, 4);
        lv_obj_set_height(opt_body_area, 238);
    } else {
        lv_obj_clear_flag(opt_btn_row, LV_OBJ_FLAG_HIDDEN);
        if (ngrp > 0) render_group_body(req, 0);
    }

    if (multi) {
        lv_obj_clear_flag(btn_ok, LV_OBJ_FLAG_HIDDEN);
        if (req->cancelable) lv_obj_clear_flag(btn_cancel, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(btn_cancel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(btn_ok, LV_OBJ_FLAG_HIDDEN);
        if (req->cancelable) lv_obj_clear_flag(btn_cancel, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(btn_cancel, LV_OBJ_FLAG_HIDDEN);
    }
    if (req->nchoices == 0) lv_label_set_text(lbl_prompt, "");
}

static void clear_request_ui(void);

static uint32_t g_seed = 20261128u;

static void restart_click_cb(lv_event_t *e)
{
    (void)e;
    /* 换种子重开一局 */
    g_seed = g_seed * 1103515245u + 12345u;
    ui_last_req_version = -1;
    ui_last_snap_version = -1;
    lv_label_set_text(lbl_event, "New duel starting...");
    clear_request_ui();
    duel_start(g_seed);          /* duel_start 内部会先 stop 旧的 */
    lv_obj_add_flag(btn_restart, LV_OBJ_FLAG_HIDDEN);
}

static void back_click_cb(lv_event_t *e)
{
    (void)e;
    /* 关键：离开页面前必须把引擎线程停掉，否则对局在后台继续跑、
     * 且下次进入时引擎还在旧状态，界面就像死住一样。 */
    duel_ui_shutdown();
    if (g_back_cb) g_back_cb();
}

/* ---------- 数据 -> UI ---------- */
static void render_snapshot(const duel_snapshot *s)
{
    char buf[128];
    snprintf(buf, sizeof buf, "Turn %d    Phase: %s", s->turn, phase_name(s->phase));
    lv_label_set_text(lbl_turn, buf);

    snprintf(buf, sizeof buf, "YOU  LP %d", s->lp[0]);
    lv_label_set_text(lbl_lp0, buf);
    lv_obj_set_style_text_color(lbl_lp0, lv_color_hex(s->lp[0] < 3000 ? C_WARN : C_TEXT), 0);
    snprintf(buf, sizeof buf, "AI   LP %d", s->lp[1]);
    lv_label_set_text(lbl_lp1, buf);
    lv_obj_set_style_text_color(lbl_lp1, lv_color_hex(s->lp[1] < 3000 ? C_WARN : C_TEXT), 0);

    /* 事件行：有连锁时优先显示连锁 */
    if (s->chain_n > 0) {
        char cb[160]; int n = 0;
        n += snprintf(cb + n, sizeof cb - n, "CHAIN %d:", s->chain_n);
        for (int i = 0; i < s->chain_n && i < 8 && n < (int)sizeof cb - 20; ++i)
            n += snprintf(cb + n, sizeof cb - n, " [%d]%s", i + 1, duel_card_name(s->chain_card[i]));
        lv_label_set_text(lbl_event, cb);
        lv_obj_set_style_text_color(lbl_event, lv_color_hex(0xFFD54F), 0);
    } else {
        lv_label_set_text(lbl_event, s->event);
        lv_obj_set_style_text_color(lbl_event, lv_color_hex(C_MUTED), 0);
    }

    /* 怪兽区主槽（双方各 5 格；第 5/6 格是额外怪兽区，见下方单独处理） */
    for (int i = 0; i < 5; ++i) {
        uint32_t c0 = (i < s->mz_n[0]) ? s->mz[0][i] : 0;
        uint32_t c1 = (i < s->mz_n[1]) ? s->mz[1][i] : 0;
        uint8_t p0 = (i < s->mz_n[0]) ? s->mz_pos[0][i] : 0;
        uint8_t p1 = (i < s->mz_n[1]) ? s->mz_pos[1][i] : 0;
        int32_t a0 = (i < s->mz_n[0]) ? s->mz_atk[0][i] : -1;
        int32_t d0 = (i < s->mz_n[0]) ? s->mz_def[0][i] : -1;
        int32_t a1 = (i < s->mz_n[1]) ? s->mz_atk[1][i] : -1;
        int32_t d1 = (i < s->mz_n[1]) ? s->mz_def[1][i] : -1;
        apply_card_style(mz0[i], mz0lbl[i], c0, p0, 1, a0, d0);   /* 我方怪兽 */
        apply_card_style(mz1[i], mz1lbl[i], c1, p1, 0, a1, d1);   /* 对手怪兽 */
        if (c0 == 0) lv_obj_set_style_border_color(mz0[i], lv_color_hex(C_BORDER), 0);
        if (c1 == 0) lv_obj_set_style_border_color(mz1[i], lv_color_hex(C_BORDER), 0);
        g_slot_code[GRP_MY_MZ][i] = c0; g_slot_fd[GRP_MY_MZ][i] = duel_pos_facedown(p0); g_slot_owner[GRP_MY_MZ][i] = 1;
        g_slot_code[GRP_AI_MZ][i] = c1; g_slot_fd[GRP_AI_MZ][i] = duel_pos_facedown(p1); g_slot_owner[GRP_AI_MZ][i] = 0;
    }
    /* ===== 额外怪兽区：2 个物理格，双方共用 =====
     * 矩形 k=0 (第2列)  -> 我方 mzone[5] / 对手 mzone[6]
     * 矩形 k=1 (第4列)  -> 我方 mzone[6] / 对手 mzone[5]
     * 谁占用就在框外画谁的圈：我方=青, 对手=橙。 */
    for (int k = 0; k < 2; ++k) {
        int my_seq = 5 + (k == 0 ? 0 : 1);      /* k=0->我方5, k=1->我方6 */
        int ai_seq = 5 + (k == 0 ? 1 : 0);      /* k=0->对手6, k=1->对手5 */
        uint32_t myc = (my_seq < s->mz_n[0]) ? s->mz[0][my_seq] : 0;
        uint32_t aic = (ai_seq < s->mz_n[1]) ? s->mz[1][ai_seq] : 0;
        uint8_t myp = (my_seq < s->mz_n[0]) ? s->mz_pos[0][my_seq] : 0;
        uint8_t aip = (ai_seq < s->mz_n[1]) ? s->mz_pos[1][ai_seq] : 0;
        int32_t mya = (my_seq < s->mz_n[0]) ? s->mz_atk[0][my_seq] : -1;
        int32_t myd = (my_seq < s->mz_n[0]) ? s->mz_def[0][my_seq] : -1;
        int32_t aia = (ai_seq < s->mz_n[1]) ? s->mz_atk[1][ai_seq] : -1;
        int32_t aid = (ai_seq < s->mz_n[1]) ? s->mz_def[1][ai_seq] : -1;

        if (myc) {          /* 我方占用 */
            apply_card_style(emz_cell[k], emz_lbl[k], myc, myp, 1, mya, myd);
            lv_obj_clear_flag(emz_ring[0][k], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(emz_ring[1][k], LV_OBJ_FLAG_HIDDEN);
            g_emz_code[k] = myc; g_emz_owner[k] = 0;
        } else if (aic) {   /* 对手占用 */
            apply_card_style(emz_cell[k], emz_lbl[k], aic, aip, 0, aia, aid);
            lv_obj_clear_flag(emz_ring[1][k], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(emz_ring[0][k], LV_OBJ_FLAG_HIDDEN);
            g_emz_code[k] = aic; g_emz_owner[k] = 1;
        } else {            /* 空 */
            apply_card_style(emz_cell[k], emz_lbl[k], 0, 0, 1, -1, -1);
            lv_obj_add_flag(emz_ring[0][k], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(emz_ring[1][k], LV_OBJ_FLAG_HIDDEN);
            g_emz_code[k] = 0; g_emz_owner[k] = 0;
        }
    }
    /* 魔法陷阱区：只处理实际存在的槽（szone[5]=场地、[6] 未画、[7]=右灵摆） */
    for (int i = 0; i < 8; ++i) {
        uint32_t c0 = (i < s->sz_n[0]) ? s->sz[0][i] : 0;
        uint32_t c1 = (i < s->sz_n[1]) ? s->sz[1][i] : 0;
        uint8_t p0 = (i < s->sz_n[0]) ? s->sz_pos[0][i] : 0;
        uint8_t p1 = (i < s->sz_n[1]) ? s->sz_pos[1][i] : 0;
        if (sz0[i] && sz0lbl[i]) {
            apply_card_style(sz0[i], sz0lbl[i], c0, p0, 1, -1, -1);
            if (c0 == 0 && i != 5 && i != 7)
                lv_obj_set_style_border_color(sz0[i], lv_color_hex(C_BORDER), 0);
        }
        if (sz1[i] && sz1lbl[i]) {
            apply_card_style(sz1[i], sz1lbl[i], c1, p1, 0, -1, -1);
            if (c1 == 0 && i != 5 && i != 7)
                lv_obj_set_style_border_color(sz1[i], lv_color_hex(C_BORDER), 0);
        }
        g_slot_code[GRP_MY_SZ][i] = c0; g_slot_fd[GRP_MY_SZ][i] = duel_pos_facedown(p0); g_slot_owner[GRP_MY_SZ][i] = 1;
        g_slot_code[GRP_AI_SZ][i] = c1; g_slot_fd[GRP_AI_SZ][i] = duel_pos_facedown(p1); g_slot_owner[GRP_AI_SZ][i] = 0;
    }

    /* 手牌：按类型分色 */
    for (int i = 0; i < HAND_SLOTS; ++i) {
        if (i < s->hand_n && s->hand[i]) {
            apply_card_style(hand_btn[i], hand_lbl[i], s->hand[i], 0x1, 1, -1, -1); /* 手牌属于我方 */
            g_slot_code[GRP_HAND][i] = s->hand[i]; g_slot_fd[GRP_HAND][i] = 0; g_slot_owner[GRP_HAND][i] = 1;
            lv_obj_clear_flag(hand_btn[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            g_slot_code[GRP_HAND][i] = 0; g_slot_fd[GRP_HAND][i] = 0; g_slot_owner[GRP_HAND][i] = 1;
            lv_obj_add_flag(hand_btn[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* 对手信息条 */
    snprintf(buf, sizeof buf, "AI hand: %d", s->opp_hand_n);
    lv_label_set_text(lbl_oppinfo, buf);

    /* 对手手牌：有牌的格子显示，公开的显示卡名(按类型分色)，未公开显示 "?" 盖牌背 */
    for (int i = 0; i < OPP_HAND_SLOTS; ++i) {
        if (i < s->opp_hand_slots) {
            int revealed = s->opp_hand_revealed[i];
            if (revealed && s->opp_hand[i]) {
                /* 公开：和看自己手牌一样的显示方式 */
                apply_card_style(opp_hand_btn[i], opp_hand_lbl[i], s->opp_hand[i], 0x1, 1, -1, -1);
                g_slot_code[GRP_OPP_HAND][i] = s->opp_hand[i];
                g_slot_fd[GRP_OPP_HAND][i] = 0;
                g_slot_owner[GRP_OPP_HAND][i] = 1;   /* 已公开，可点看详情 */
            } else {
                /* 未公开：只显示盖牌背 */
                lv_obj_set_style_bg_color(opp_hand_btn[i], lv_color_hex(C_SET), 0);
                lv_obj_set_style_border_color(opp_hand_btn[i], lv_color_hex(C_SET_B), 0);
                lv_label_set_text(opp_hand_lbl[i], "?");
                lv_obj_set_style_text_color(opp_hand_lbl[i], lv_color_hex(C_TEXT), 0);
                g_slot_code[GRP_OPP_HAND][i] = 0;
                g_slot_fd[GRP_OPP_HAND][i] = 1;
                g_slot_owner[GRP_OPP_HAND][i] = 0;   /* 不可见 */
            }
            lv_obj_clear_flag(opp_hand_btn[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            g_slot_code[GRP_OPP_HAND][i] = 0;
            g_slot_fd[GRP_OPP_HAND][i] = 0;
            g_slot_owner[GRP_OPP_HAND][i] = 0;
            lv_obj_add_flag(opp_hand_btn[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* 各独立区域格子：卡组/额外 只给数量；墓地/除外 给数量 + 顶卡名 */
    for (int p = 0; p < 2; ++p) {
        snprintf(buf, sizeof buf, "Deck\n%d", s->deck_n[p]);
        lv_label_set_text(slot_deck_l[p], buf);
        snprintf(buf, sizeof buf, "Extra\n%d", s->extra_n[p]);
        lv_label_set_text(slot_extra_l[p], buf);
        snprintf(buf, sizeof buf, "GY\n%d", s->grave_n[p]);
        lv_label_set_text(slot_grave_l[p], buf);
        snprintf(buf, sizeof buf, "RFG\n%d", s->removed_n[p]);
        lv_label_set_text(slot_rfg_l[p], buf);
        /* 点击表：墓地/除外顶卡 */
        g_slot_code[GRP_GRAVE][p] = s->grave_top[p];
        g_slot_fd[GRP_GRAVE][p] = 0;
        g_slot_owner[GRP_GRAVE][p] = (p == 0);
        g_slot_code[GRP_RFG][p] = s->removed_top[p];
        g_slot_fd[GRP_RFG][p] = 0;
        g_slot_owner[GRP_RFG][p] = (p == 0);
    }

    /* 顶部两行文字仍显示区域数字摘要（便于一眼核对） */
    snprintf(buf, sizeof buf, "AI   Deck %d  Extra %d  Grave %d  RFG %d",
             s->deck_n[1], s->extra_n[1], s->grave_n[1], s->removed_n[1]);
    lv_label_set_text(lbl_ai_zones, buf);
    snprintf(buf, sizeof buf, "YOU  Deck %d  Extra %d  Grave %d  RFG %d",
             s->deck_n[0], s->extra_n[0], s->grave_n[0], s->removed_n[0]);
    lv_label_set_text(lbl_my_zones, buf);

    if (s->log_n > 0) {
        char lb[DUEL_LOG_LINES * DUEL_LOG_LEN + 16];
        int n = 0;
        int total = s->log_n < DUEL_LOG_LINES ? s->log_n : DUEL_LOG_LINES;
        /* 从最旧的开始，最新的在最后一行 */
        for (int i = 0; i < total; ++i) {
            int idx = (s->log_n - total + i) % DUEL_LOG_LINES;
            n += snprintf(lb + n, sizeof lb - n, "%s\n", s->log[idx]);
        }
        lv_label_set_text(lbl_log, lb);
    }
}

static void clear_request_ui(void)
{
    if (opt_btn_row) lv_obj_clean(opt_btn_row);
    if (opt_body_area) lv_obj_clean(opt_body_area);
    g_cur_open = -1;
    lv_obj_add_flag(btn_ok, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(btn_cancel, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(lbl_prompt, "");
}

/* 轮询定时器：拉快照与请求 */
static int g_autoplay = -1;
static unsigned g_autoplay_tick;

static void poll_timer(lv_timer_t *t)
{
    (void)t;
    if (g_autoplay < 0) g_autoplay = getenv("DUEL_AUTOPLAY") ? 1 : 0;
    duel_snapshot s;
    duel_get_snapshot(&s);
    if (s.version != ui_last_snap_version) {
        ui_last_snap_version = s.version;
        render_snapshot(&s);
        if (s.finished && s.winner >= 0) {
            char buf[96];
            snprintf(buf, sizeof buf, "DUEL OVER - %s wins   (press Rematch or Back)",
                     s.winner == 0 ? "YOU" : "AI");
            lv_label_set_text(lbl_event, buf);
            clear_request_ui();
            lv_obj_clear_flag(btn_restart, LV_OBJ_FLAG_HIDDEN);
        }
    }
    duel_request req;
    int ver;
    if (duel_get_request(&req, &ver)) {
        if (ver != ui_last_req_version) {
            ui_last_req_version = ver;
            render_request(&req);
        }
    } else {
        if (ui_last_req_version != -1) {
            ui_last_req_version = -1;
            clear_request_ui();
        }
    }
    /* 自动演示：模拟触摸点击第一个可见选项（走与真实触摸相同的 opt_click_cb） */
    if (getenv("DUEL_AUTOPLAY") && s.finished) {
        /* 自动演示模式下对局结束就不再点击 */
    }
    if (g_autoplay && duel_get_request(&req, &ver)) {
        if (++g_autoplay_tick % 3 == 0) {
            /* 直接点当前展开分支里的第一个条目（opt_body_area 的子节点都是条目） */
            if (lv_obj_get_child_count(opt_body_area) > 0) {
                lv_obj_t *item = lv_obj_get_child(opt_body_area, 0);
                if (item && !lv_obj_has_flag(item, LV_OBJ_FLAG_HIDDEN))
                    lv_obj_send_event(item, LV_EVENT_CLICKED, NULL);
            }
        }
    }
}

/* ---------- 构建界面 ---------- */
void duel_ui_create(lv_obj_t *parent, void (*back_cb)(void))
{
    g_screen = parent;
    g_back_cb = back_cb;
    lv_obj_add_flag(parent, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(parent, bg_click_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_bg_color(parent, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶栏 */
    lv_obj_t *top = mk_panel(parent, 0, 0, SCR_W, 44, C_PANEL);
    (void)top;
    lbl_turn = mk_label(parent, 12, 10, 420, 24, "Turn -", &lv_font_montserrat_16, C_TEXT);
    lbl_lp0 = mk_label(parent, 340, 10, 170, 24, "YOU LP 8000", &lv_font_montserrat_16, C_TEXT);
    lbl_lp1 = mk_label(parent, 510, 10, 170, 24, "AI LP 8000", &lv_font_montserrat_16, C_TEXT);

    /* 返回按钮 */
    lv_obj_t *bback = lv_btn_create(parent);
    lv_obj_set_pos(bback, 934, 4);
    lv_obj_set_size(bback, 84, 32);
    lv_obj_set_style_bg_color(bback, lv_color_hex(C_BTN), 0);
    lv_obj_add_event_cb(bback, back_click_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lb = lv_label_create(bback);
    lv_label_set_text(lb, "Back");
    lv_obj_set_style_text_font(lb, &lv_font_montserrat_16, 0);
    lv_obj_center(lb);

    /* 事件条 */
    lbl_event = mk_label(parent, 2, 46, 700, 14, "", &lv_font_montserrat_12, C_MUTED);

    /* ---- 布局：左侧 700px 场地，右侧 310px 信息栏 ---- */
    /* ============ 布局：严格按上游 gframe/materials.cpp 的 3D 顶点坐标换算 ============
     * 源码横轴单位=卡宽，全场 0.0~8.7 映射到 0~760px：px = 单位/8.7*760
     *
     *   自己 P0（y 向下=靠近自己）：               对手 P1（完全镜像）：
     *     场地魔法 szone[5]  x=0.2~1.0(最左)          场地魔法 szone[5]  x=6.9~7.7(最右)
     *     额外卡组 extra     x=0.2~1.0(最左)          额外卡组 extra     x=6.9~7.7(最右)
     *     怪兽 mzone[i]      x=1.2+i*1.1              怪兽 mzone[i]      x=6.7-i*1.1(反序)
     *     魔陷 szone[i]      x=1.2+i*1.1              魔陷 szone[i]      x=6.7-i*1.1(反序)
     *     墓地 grave         x=6.9~7.7(右)            墓地 grave         x=0.2~1.0(左)
     *     卡组 deck          x=6.9~7.7(右)            卡组 deck          x=0.2~1.0(左)
     *     除外 remove        x=7.9~8.7(最右)          除外 remove        x=-0.8~0.0(最左)
     *
     * 纵向（源码 y 是纵深）：怪兽区最靠中线，往外依次 魔陷 → 卡组/墓地/额外/除外。
     */
    const int L = 2;
    /* 列坐标（px）—— 自己与对手共用这些列，只是分配到不同区域 */
    const int X_LEFT   = 17;    /* 0.2~1.0 */
    const int W_COL    = 70;
    const int X_MZ0    = 105;   /* 1.2 起点；5 槽步长 1.1=96px */
    const int W_MZ     = 96;
    const int X_RIGHT  = 603;   /* 6.9~7.7 */
    const int X_FARR   = 690;   /* 7.9~8.7（除外） */
    const int X_FARR_NEG = 690; /* 对手除外：源码 -0.8~0.0，屏幕镜像后同样落在最外侧，
                                 * 这里用最右外列 690 表示（左右镜像） */
    const int W_FARR   = 70;

    /* ---------- 对手区（上方，镜像 + 同样按行对齐） ----------
     * 对手纵向：魔陷行 y=20~50（外），怪兽行 y=52~104（靠中线）。
     *   X_LEFT 列（对手的卡组/墓地）：卡组对齐【魔陷行】、墓地对齐【怪兽行】
     *   X_RIGHT列（对手的额外卡组/场地魔法）：额外卡组对齐【魔陷行】、场地对齐【怪兽行】
     *   X_LEFT 外侧：对手除外（源码 x=-0.8~0.0 钳最左）
     */
    lbl_ai_zones = mk_label(parent, L, 60, 300, 14, "AI", &lv_font_montserrat_12, C_MUTED);

    /* 对手 卡组（最左列，对齐魔陷行 y20~50） */
    slot_deck[1] = mk_panel(parent, X_LEFT, 74, W_COL, 28, 0x22283A);
    slot_deck_l[1] = mk_label(slot_deck[1], 1, 1, W_COL-2, 28, "", &lv_font_montserrat_12, C_MUTED);
    /* 对手 墓地（同列，对齐怪兽行 y52~104） */
    slot_grave[1] = mk_panel(parent, X_LEFT, 104, W_COL, 50, 0x2A2230);
    slot_grave_l[1] = mk_label(slot_grave[1], 1, 1, W_COL-2, 50, "", &lv_font_montserrat_12, C_TEXT);
    lv_obj_add_flag(slot_grave[1], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(slot_grave[1], pile_click_cb, LV_EVENT_CLICKED, (void*)(intptr_t)(1*2+0));  /* 对手墓地 */
    /* 对手 除外（更外一列，跨两行）——源码 x=-0.8~0.0 */
    slot_rfg[1] = mk_panel(parent, X_FARR_NEG, 74, W_FARR, 80, 0x2A2230);
    slot_rfg_l[1] = mk_label(slot_rfg[1], 1, 1, W_FARR-2, 82, "", &lv_font_montserrat_12, C_TEXT);
    lv_obj_add_flag(slot_rfg[1], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(slot_rfg[1], pile_click_cb, LV_EVENT_CLICKED, (void*)(intptr_t)(1*2+1));  /* 对手除外 */

    /* 对手 额外卡组（最右列，对齐魔陷行）+ 场地魔法（同列，对齐怪兽行） */
    slot_extra[1] = mk_panel(parent, X_RIGHT, 74, W_COL, 28, 0x22283A);
    slot_extra_l[1] = mk_label(slot_extra[1], 1, 1, W_COL-2, 28, "", &lv_font_montserrat_12, C_MUTED);
    sz1[5] = mk_panel(parent, X_RIGHT, 104, W_COL, 50, C_PANEL);
    lv_obj_set_style_border_width(sz1[5], 2, 0);
    lv_obj_set_style_border_color(sz1[5], lv_color_hex(C_FZONE_B), 0);
    sz1lbl[5] = mk_label(sz1[5], 1, 1, W_COL-2, 50, "", &lv_font_montserrat_12, C_TEXT);
    bind_card_click(sz1[5], GRP_AI_SZ, 5);

    /* 对手 魔陷 5 槽（反序：szone[0] 在最右） */
    for (int i = 0; i < 5; ++i) {
        int x = X_MZ0 + (4 - i) * W_MZ;      /* i=0 最右 → 489；i=4 最左 → 105 */
        sz1[i] = mk_panel(parent, x, 74, W_MZ, 28, C_PANEL);
        lv_obj_set_style_border_width(sz1[i], 1, 0);
        lv_obj_set_style_border_color(sz1[i], lv_color_hex(C_BORDER), 0);
        sz1lbl[i] = mk_label(sz1[i], 1, 1, W_MZ-2, 28, "", &lv_font_montserrat_12, C_TEXT);
        bind_card_click(sz1[i], GRP_AI_SZ, i);
    }
    /* 对手 怪兽 5 主槽（反序，最靠中线）+ 2 额外怪槽 */
    for (int i = 0; i < 5; ++i) {
        int x = X_MZ0 + (4 - i) * W_MZ;
        mz1[i] = mk_panel(parent, x, 104, W_MZ, 50, C_PANEL);
        lv_obj_set_style_border_width(mz1[i], 1, 0);
        lv_obj_set_style_border_color(mz1[i], lv_color_hex(C_BORDER), 0);
        mz1lbl[i] = mk_label(mz1[i], 2, 1, W_MZ-4, 50, "", &lv_font_montserrat_12, C_TEXT);
        bind_card_click(mz1[i], GRP_AI_MZ, i);
    }
    /* 额外怪兽区改用 emz_cell[]，不建 mz1[5..6]/mz0[5..6] */
    mz1[5] = NULL; mz1lbl[5] = NULL; mz1[6] = NULL; mz1lbl[6] = NULL;
    mz0[5] = NULL; mz0lbl[5] = NULL; mz0[6] = NULL; mz0lbl[6] = NULL;
    sz1[6] = NULL; sz1lbl[6] = NULL;   /* 左灵摆与场地魔法同列，不单独画 */

    /* ---------- 中线：2 个物理额外怪兽格，双方共用 ----------
     * 源码：vFieldMzone[0][5] 与 vFieldMzone[1][6] 是同一矩形(x=2.3~3.4)，
     *       vFieldMzone[0][6] 与 vFieldMzone[1][5] 是同一矩形(x=4.5~5.6)。
     * 即：物理上只有 2 个格子，谁占谁显示，没有"上下两半"。
     * 画法：2 个完整格子，横跨中线；归属方在框外画一圈以示区分。 */
    mk_panel(parent, L, 171, 760, 2, C_BORDER);
    for (int k = 0; k < 2; ++k) {
        int x = X_MZ0 + (1 + k*2) * W_MZ;   /* 矩形A=第2列(201)，矩形B=第4列(393) */
        /* 单个完整格子，y 从 152 到 190（跨中线 171） */
        emz_ring[0][k] = NULL; emz_ring[1][k] = NULL; emz_lbl[k] = NULL;
        /* 我方格 (mzone[0][5+k]) 与 对手格 (mzone[1][?]) 共用同一矩形，这里只画一个格，
         * 由渲染阶段根据谁占用来决定内容和圈色。占位对象存 emz_cell[k]。 */
        emz_cell[k] = mk_panel(parent, x, 152, W_MZ, 38, 0x2A2A3A);
        lv_obj_set_style_border_width(emz_cell[k], 2, 0);
        lv_obj_set_style_border_color(emz_cell[k], lv_color_hex(C_XYZ_B), 0);
        emz_lbl[k] = mk_label(emz_cell[k], 2, 0, W_MZ-4, 36, "", &lv_font_montserrat_12, C_TEXT);
        lv_obj_add_flag(emz_cell[k], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(emz_cell[k], emz_click_cb, LV_EVENT_CLICKED, (void*)(intptr_t)k);
        /* 归属圈：框外 1px 的圆角描边，初始隐藏 */
        emz_ring[0][k] = mk_panel(parent, x-3, 149, W_MZ+6, 44, 0x000000);
        lv_obj_set_style_bg_opa(emz_ring[0][k], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(emz_ring[0][k], 2, 0);
        lv_obj_set_style_border_color(emz_ring[0][k], lv_color_hex(0x66BB6A), 0);  /* 我方=绿 */
        lv_obj_set_style_radius(emz_ring[0][k], 8, 0);
        lv_obj_clear_flag(emz_ring[0][k], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(emz_ring[0][k], LV_OBJ_FLAG_HIDDEN);
        emz_ring[1][k] = mk_panel(parent, x-3, 149, W_MZ+6, 44, 0x000000);
        lv_obj_set_style_bg_opa(emz_ring[1][k], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(emz_ring[1][k], 2, 0);
        lv_obj_set_style_border_color(emz_ring[1][k], lv_color_hex(0xEF5350), 0);  /* 对手=红 */
        lv_obj_set_style_radius(emz_ring[1][k], 8, 0);
        lv_obj_clear_flag(emz_ring[1][k], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(emz_ring[1][k], LV_OBJ_FLAG_HIDDEN);
    }

    /* ---------- 我方区（下方，纵向镜像：怪兽靠中线，往外 魔陷 → 卡组/墓地/额外/除外） ---------- */
    lbl_my_zones = mk_label(parent, L, 176, 300, 12, "YOU", &lv_font_montserrat_12, C_MUTED);

    /* 我方 怪兽 5 主槽（正序：mzone[0] 在最左） */
    for (int i = 0; i < 5; ++i) {
        int x = X_MZ0 + i * W_MZ;
        mz0[i] = mk_panel(parent, x, 190, W_MZ, 50, C_PANEL);
        lv_obj_set_style_border_width(mz0[i], 1, 0);
        lv_obj_set_style_border_color(mz0[i], lv_color_hex(C_BORDER), 0);
        mz0lbl[i] = mk_label(mz0[i], 2, 1, W_MZ-4, 50, "", &lv_font_montserrat_12, C_TEXT);
        bind_card_click(mz0[i], GRP_MY_MZ, i);
    }
    /* 我方 魔陷 5 槽（正序） */
    for (int i = 0; i < 5; ++i) {
        int x = X_MZ0 + i * W_MZ;
        sz0[i] = mk_panel(parent, x, 242, W_MZ, 28, C_PANEL);
        lv_obj_set_style_border_width(sz0[i], 1, 0);
        lv_obj_set_style_border_color(sz0[i], lv_color_hex(C_BORDER), 0);
        sz0lbl[i] = mk_label(sz0[i], 1, 1, W_MZ-2, 28, "", &lv_font_montserrat_12, C_TEXT);
        bind_card_click(sz0[i], GRP_MY_SZ, i);
    }
    /* ===== 第4点：场地列/卡组列 与 怪兽行/魔陷行 高低对齐 =====
     * 我方纵向：怪兽行 y=258~310（高52），魔陷行 y=312~342（高30）。
     *   X_LEFT 列：场地魔法对齐【怪兽行】、额外卡组对齐【魔陷行】
     *   X_RIGHT列：墓地对齐【怪兽行】、卡组对齐【魔陷行】
     *   X_FARR 列：除外跨两行(258~342)
     */
    /* 我方 场地魔法（最左列，对齐怪兽行 258~310） */
    sz0[5] = mk_panel(parent, X_LEFT, 190, W_COL, 50, C_PANEL);
    lv_obj_set_style_border_width(sz0[5], 2, 0);
    lv_obj_set_style_border_color(sz0[5], lv_color_hex(C_FZONE_B), 0);
    sz0lbl[5] = mk_label(sz0[5], 1, 1, W_COL-2, 50, "", &lv_font_montserrat_12, C_TEXT);
    bind_card_click(sz0[5], GRP_MY_SZ, 5);
    /* 我方 额外卡组（同列，对齐魔陷行 312~342） */
    slot_extra[0] = mk_panel(parent, X_LEFT, 242, W_COL, 28, 0x22283A);
    slot_extra_l[0] = mk_label(slot_extra[0], 1, 1, W_COL-2, 28, "", &lv_font_montserrat_12, C_MUTED);
    /* 我方 墓地（最右列，对齐怪兽行）——源码 墓地 y=0.1~2.6 与怪兽同带 */
    slot_grave[0] = mk_panel(parent, X_RIGHT, 190, W_COL, 50, 0x2A2230);
    slot_grave_l[0] = mk_label(slot_grave[0], 1, 1, W_COL-2, 50, "", &lv_font_montserrat_12, C_TEXT);
    lv_obj_add_flag(slot_grave[0], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(slot_grave[0], pile_click_cb, LV_EVENT_CLICKED, (void*)(intptr_t)(0*2+0));  /* 我方墓地 */
    /* 我方 卡组（最右列，对齐魔陷行）——源码 卡组 y=2.7~3.9 更靠外 */
    slot_deck[0] = mk_panel(parent, X_RIGHT, 242, W_COL, 28, 0x22283A);
    slot_deck_l[0] = mk_label(slot_deck[0], 1, 1, W_COL-2, 28, "", &lv_font_montserrat_12, C_MUTED);
    /* 我方 除外（最右外列 x=690，跨怪兽+魔陷两行） */
    slot_rfg[0] = mk_panel(parent, X_FARR, 190, W_FARR, 80, 0x2A2230);
    slot_rfg_l[0] = mk_label(slot_rfg[0], 1, 1, W_FARR-2, 82, "", &lv_font_montserrat_12, C_TEXT);
    lv_obj_add_flag(slot_rfg[0], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(slot_rfg[0], pile_click_cb, LV_EVENT_CLICKED, (void*)(intptr_t)(0*2+1));  /* 我方除外 */
    sz0[6] = NULL; sz0lbl[6] = NULL;   /* 灵摆左与场地魔法同列 */

    /* ---------- 手牌（横向滚动，格宽保持 67 不变） ---------- */
    mk_label(parent, L, 272, 50, 12, "HAND", &lv_font_montserrat_12, C_MUTED);
    hand_row = lv_obj_create(parent);
    lv_obj_remove_style_all(hand_row);
    lv_obj_set_pos(hand_row, 44, 288);
    lv_obj_set_size(hand_row, 712, 34);
    lv_obj_set_style_bg_opa(hand_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(hand_row, 0, 0);
    lv_obj_set_style_pad_column(hand_row, 4, 0);
    lv_obj_set_flex_flow(hand_row, LV_FLEX_FLOW_ROW);
    lv_obj_add_flag(hand_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(hand_row, LV_DIR_HOR);
    lv_obj_set_style_bg_color(hand_row, lv_color_hex(0x4A5566), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(hand_row, LV_OPA_COVER, LV_PART_SCROLLBAR);
    for (int i = 0; i < HAND_SLOTS; ++i) {
        hand_btn[i] = mk_panel(hand_row, 0, 0, 67, 34, 0x263241);
        lv_obj_set_style_border_width(hand_btn[i], 1, 0);
        lv_obj_set_style_border_color(hand_btn[i], lv_color_hex(C_BORDER), 0);
        hand_lbl[i] = mk_label(hand_btn[i], 1, 1, 65, 32, "", &lv_font_montserrat_12, C_TEXT);
        bind_card_click(hand_btn[i], GRP_HAND, i);
    }
    lbl_prompt = mk_label(parent, L, 328, 756, 18, "", &lv_font_montserrat_14, C_ACCENT);

    /* 需求提示 */
    

    /* 选项区：上方一排分支按钮（横向并排），下方展开的条目区（纵向滚动） */
    opt_container = lv_obj_create(parent);
    lv_obj_remove_style_all(opt_container);
    lv_obj_set_pos(opt_container, 2, 350);
    lv_obj_set_size(opt_container, 756, 246);
    lv_obj_set_style_bg_color(opt_container, lv_color_hex(0x11151B), 0);
    lv_obj_set_style_bg_opa(opt_container, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(opt_container, 0, 0);
    lv_obj_clear_flag(opt_container, LV_OBJ_FLAG_SCROLLABLE);

    /* 分支按钮行：横向并排（绝对定位，不用嵌套 flex，避免被压成 0 高） */
    opt_btn_row = lv_obj_create(opt_container);
    lv_obj_remove_style_all(opt_btn_row);
    lv_obj_set_pos(opt_btn_row, 4, 2);
    lv_obj_set_width(opt_btn_row, 748);
    lv_obj_set_height(opt_btn_row, LV_SIZE_CONTENT);  /* 按实际行数自适应 */
    lv_obj_set_style_bg_opa(opt_btn_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(opt_btn_row, 0, 0);
    lv_obj_set_style_pad_gap(opt_btn_row, 4, 0);
    lv_obj_set_flex_flow(opt_btn_row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_clear_flag(opt_btn_row, LV_OBJ_FLAG_SCROLLABLE);

    /* 条目区：纵向排列 + 垂直滚动（绝对定位在按钮行下方） */
    opt_body_area = lv_obj_create(opt_container);
    lv_obj_remove_style_all(opt_body_area);
    lv_obj_set_pos(opt_body_area, 4, 50);
    lv_obj_set_size(opt_body_area, 740, 190);
    lv_obj_set_style_bg_opa(opt_body_area, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(opt_body_area, 3, 0);
    lv_obj_set_style_pad_row(opt_body_area, 4, 0);
    lv_obj_set_flex_flow(opt_body_area, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(opt_body_area, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(opt_body_area, LV_DIR_VER);
    lv_obj_set_style_bg_color(opt_body_area, lv_color_hex(0x4A5566), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(opt_body_area, LV_OPA_COVER, LV_PART_SCROLLBAR);

    /* OK / Cancel */
    btn_ok = lv_btn_create(parent);
    lv_obj_set_pos(btn_ok, 560, 330);
    lv_obj_set_size(btn_ok, 72, 20);
    lv_obj_set_style_bg_color(btn_ok, lv_color_hex(C_SEL), 0);
    lv_obj_add_event_cb(btn_ok, ok_click_cb, LV_EVENT_CLICKED, NULL);
    { lv_obj_t *l = lv_label_create(btn_ok); lv_label_set_text(l, "OK"); lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0); lv_obj_center(l); }
    lv_obj_add_flag(btn_ok, LV_OBJ_FLAG_HIDDEN);

    btn_cancel = lv_btn_create(parent);
    lv_obj_set_pos(btn_cancel, 636, 330);
    lv_obj_set_size(btn_cancel, 82, 20);
    lv_obj_set_style_bg_color(btn_cancel, lv_color_hex(C_WARN), 0);
    lv_obj_add_event_cb(btn_cancel, cancel_click_cb, LV_EVENT_CLICKED, NULL);
    { lv_obj_t *l = lv_label_create(btn_cancel); lv_label_set_text(l, "Cancel"); lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0); lv_obj_center(l); }
    lv_obj_add_flag(btn_cancel, LV_OBJ_FLAG_HIDDEN);

    /* 再来一局（仅对局结束后显示） */
    btn_restart = lv_btn_create(parent);
    lv_obj_set_pos(btn_restart, 470, 330);
    lv_obj_set_size(btn_restart, 86, 20);
    lv_obj_set_style_bg_color(btn_restart, lv_color_hex(C_ACCENT), 0);
    lv_obj_add_event_cb(btn_restart, restart_click_cb, LV_EVENT_CLICKED, NULL);
    { lv_obj_t *l = lv_label_create(btn_restart); lv_label_set_text(l, "Rematch");
      lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0); lv_obj_center(l); }
    lv_obj_add_flag(btn_restart, LV_OBJ_FLAG_HIDDEN);

    /* ===== 墓地/除外 弹出列表（默认隐藏）=====
     * 点墓地区域弹出，点其它区域收起；列表可上下滚动，容纳大量卡。 */
    pile_popup = mk_panel(parent, 180, 70, 566, 430, 0x1A1F27);
    lv_obj_set_style_border_width(pile_popup, 2, 0);
    lv_obj_set_style_border_color(pile_popup, lv_color_hex(C_ACCENT), 0);
    lv_obj_add_flag(pile_popup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(pile_popup, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(pile_popup, bg_click_cb, LV_EVENT_CLICKED, NULL);
    pile_title = mk_label(pile_popup, 10, 6, 540, 20, "Graveyard", &lv_font_montserrat_16, C_TEXT);
    /* 滚动列表容器 */
    pile_list = lv_obj_create(pile_popup);
    lv_obj_remove_style_all(pile_list);          /* 去掉 LVGL 默认主题的灰底/蓝框 */
    lv_obj_set_pos(pile_list, 8, 32);
    lv_obj_set_size(pile_list, 550, 390);
    lv_obj_set_style_bg_color(pile_list, lv_color_hex(0x14171C), 0);
    lv_obj_set_style_bg_opa(pile_list, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pile_list, 0, 0);
    lv_obj_set_style_pad_all(pile_list, 4, 0);
    lv_obj_set_flex_flow(pile_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(pile_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(pile_list, LV_DIR_VER);
    /* 滚动条样式：宽条、高亮，便于触摸拖拽 */
    lv_obj_set_style_bg_color(pile_list, lv_color_hex(0x4A5566), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(pile_list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(pile_list, 5, LV_PART_SCROLLBAR);

    /* ===== 右侧信息栏 (x=768..1020) =====
     * 注意：左侧场地用到 x=760（除外列 690+70），右栏必须从 768 起，否则会重叠。 */
    const int R_X = 768, R_W = 252;

    /* 对手信息条 */
    mk_panel(parent, R_X, 44, R_W, 22, C_PANEL);
    lbl_oppinfo = mk_label(parent, R_X + 4, 47, R_W - 8, 16,
                           "AI hand: -", &lv_font_montserrat_12, C_TEXT);

    /* 对手手牌区（10 个小格；未公开的显示为盖牌背 "?"） */
    mk_label(parent, R_X + 4, 68, R_W - 8, 12, "AI HAND", &lv_font_montserrat_12, C_MUTED);
    for (int i = 0; i < OPP_HAND_SLOTS; ++i) {
        int col = i % 5, row = i / 5;
        int x = R_X + 4 + col * 49;
        int y = 82 + row * 30;
        opp_hand_btn[i] = mk_panel(parent, x, y, 46, 27, 0x263241);
        lv_obj_set_style_border_width(opp_hand_btn[i], 1, 0);
        lv_obj_set_style_border_color(opp_hand_btn[i], lv_color_hex(C_BORDER), 0);
        opp_hand_lbl[i] = mk_label(opp_hand_btn[i], 1, 0, 44, 26, "", &lv_font_montserrat_12, C_TEXT);
        lv_label_set_long_mode(opp_hand_lbl[i], LV_LABEL_LONG_CLIP);
        bind_card_click(opp_hand_btn[i], GRP_OPP_HAND, i);
    }

    /* 动作日志 */
    mk_panel(parent, R_X, 146, R_W, 140, C_PANEL);
    mk_label(parent, R_X + 4, 148, R_W - 8, 12, "ACTIONS", &lv_font_montserrat_12, C_MUTED);
    lbl_log = mk_label(parent, R_X + 4, 162, R_W - 8, 120, "", &lv_font_montserrat_12, C_TEXT);

    /* 卡片详情 */
    cardinfo_panel = mk_panel(parent, R_X, 290, R_W, 302, C_PANEL);
    lv_obj_set_style_border_width(cardinfo_panel, 1, 0);
    lv_obj_set_style_border_color(cardinfo_panel, lv_color_hex(C_BORDER), 0);
    mk_label(parent, R_X + 4, 292, R_W - 8, 12, "CARD INFO", &lv_font_montserrat_12, C_MUTED);
    lbl_cardinfo = mk_label(parent, R_X + 4, 306, R_W - 8, 282,
                            "Tap a card to\nsee details", &lv_font_montserrat_12, C_MUTED);
    lv_label_set_long_mode(lbl_cardinfo, LV_LABEL_LONG_WRAP);

    /* 不在这里启动引擎：由 duel_ui_resume() 统一负责
     * （create 只在开机建一次页面，每次进入都走 resume，避免重复建定时器） */
    ui_last_req_version = -1;
    ui_last_snap_version = -1;
    g_timer = NULL;
}

/* 进入页面：引擎没在跑就重开一局，并重置 UI 刷新基线 */
void duel_ui_resume(void)
{
    duel_snapshot s;
    duel_get_snapshot(&s);
    if (!s.running) {
        g_seed = g_seed * 1103515245u + 12345u;
        ui_last_req_version = -1;
        ui_last_snap_version = -1;
        clear_request_ui();
        if (btn_restart) lv_obj_add_flag(btn_restart, LV_OBJ_FLAG_HIDDEN);
        duel_start(g_seed);
    }
    /* 定时器：不存在则创建，存在则恢复运行 */
    if (g_timer == NULL) {
        g_timer = lv_timer_create(poll_timer, 100, NULL);
    } else {
        lv_timer_resume(g_timer);
    }
}

void duel_ui_shutdown(void)
{
    /* 只暂停、不删除：定时器对象保留，再次进入时 resume 恢复即可。
     * 反复 delete/create LVGL 定时器在嵌入式上有句柄泄漏/重入风险。 */
    if (g_timer) lv_timer_pause(g_timer);
    duel_stop();
}
