# 板载 YGOPro 对局 —— UI 层通读审计

- 审计日期：2026-11-28
- 范围：`lvgl_app/duel/duel_ui.c`（1247 行）
- 方法：逐函数与上游 `gframe/client_card.cpp` / `client_field.cpp` / `drawing.cpp` 对照
- **只做审计，未改代码**

---

## 1. 总览

| 维度 | 结论 |
|---|---|
| 场地/区域布局 | ✅ 与 `materials.cpp` 一致（含镜像） |
| 卡片类型分色 | ✅ 自建（上游依赖卡图，无参考） |
| **卡片攻防显示** | ❌ **显示静态卡表值，不是场上实时值** |
| **攻击/守备表示** | ❌ **未实现**（无法看出卡在攻/守状态） |
| **多选视觉反馈** | ❌ **未实现**（选了看不到） |
| **选中高亮** | ❌ 未实现 |
| **连锁显示** | ❌ 未实现 |
| 手牌格数 | ⚠️ 10 格，超出不显示 |

---

## 2. 【最严重】攻防显示的是静态值，不是场上实时值

### 上游做法

`single_duel.h:35-40`，刷新场地用的查询 flag：
```cpp
void RefreshMzone(int player, int flag = 0x881fff, int use_cache = 1);
void RefreshSzone(int player, int flag = 0x681fff, int use_cache = 1);
```
解码 `0x881fff`：`CODE|POSITION|ALIAS|TYPE|LEVEL|RANK|ATTRIBUTE|RACE|ATTACK|DEFENSE|BASE_ATTACK|BASE_DEFENSE|REASON|STATUS|LINK`

**关键是带 `QUERY_ATTACK / QUERY_DEFENSE / QUERY_BASE_ATTACK / QUERY_BASE_DEFENSE`**，`UpdateInfo` 里存进 `attack/defense`：
```cpp
if(flag & QUERY_ATTACK) { attack = BufferIO::ReadInt32(buf); ... }
```

### 我的做法

`snap_zone()` 只查两个字段：
```c
p_query_field_card(g_pduel, player, loc, 0x1 | 0x2, buf, 0);   // 只有 CODE|POSITION
```

UI 显示攻防时读的是**静态卡表**：
```c
lv_label_set_text_fmt(al, "%d/%d", (int)duel_card_atk(code), (int)duel_card_def(code));
```

`duel_card_atk()` 查的是 `duel_data.h` 里的编译期常量，**永远不变**。

### 后果

**场上任何攻防变化界面都看不到**：
- 装备卡加成（如「恶魔之斧」+1000）
- 永续效果（如「团结之力」）
- 效果处理（如「收缩」减半）
- 攻守互换

当前 21 张卡恰好**没有这类效果**，所以没暴露——但这是明显的功能缺口。

### 修法

1. `snap_zone()` 的 query flag 补上 `0x300 | 0x100 | 0x200`（ATTACK|DEFENSE）
2. snapshot 增加 `mz_atk[2][7] / mz_def[2][7]`
3. UI 优先用实时值，取不到再退回卡表值

---

## 3. 【严重】看不出攻击/守备表示

### 上游做法

`client_field.cpp:954-990`，`position` 直接决定卡片 3D 旋转：
```cpp
case LOCATION_MZONE: {
    if (pcard->position & POS_DEFENSE) {
        r->Z = -3.1415926f / 2.0f;      // 横放 = 守备
        if (pcard->position & POS_FACEDOWN) r->Y = 3.1415926f;  // 背面
    } else {
        r->Z = 0.0f;                    // 竖放 = 攻击
    }
}
```

### 我的做法

`apply_card_style()` 里 `pos` **只用于判断 facedown**：
```c
int facedown = duel_pos_facedown(pos);   // 只看 0x8/0x2 里侧
```
`POS_DEFENSE (0x4)` 完全没用到。

### 后果

场上怪兽是**攻击表示还是守备表示，界面完全看不出**。这在游戏王里是核心信息（守备力/攻击力的判定依据）。

### 修法

怪兽格加标识，例如：
- 守备：卡片名后加 `(D)` 或格子底色条变暗
- 攻击：不加标识
- 可在格子四边加一条 2px 装饰边区分

---

## 4. 【中】多选没有视觉反馈

### 现状

`opt_click_cb` 里多选分支记录了 `ui_multi_sel[]`，但**不改任何控件外观**：
```c
if (ui_multi_n < req.max || req.max == 0)
    ui_multi_sel[ui_multi_n++] = ci;      // 只记数组
```
仅在数量不足时改 `lbl_prompt` 文字（`have 1/2`）。

### 后果

玩家点了几张卡，**格子外观毫无变化**，只能靠提示行的计数猜。体验很差，容易误操作。

### 上游参考

`drawing.cpp:370-384`，可选中卡片画**黄色描边**，已选中的画**不同的线**：
```cpp
if(pcard->is_selectable && ...) {
    DrawSelectionLine(..., !pcard->is_selected, 2, cv);   // 选中/未选中不同样式
}
```

### 修法

多选时给已选条目/格子加高亮底色或边框。

---

## 5. 【中】连锁（chain）完全不显示

### 上游

- `drawing.cpp:501` 画连锁数字
- `client_field.cpp:532 ShowChainCard()` 处理连锁卡片高亮
- `duelclient.cpp` 的 `MSG_CHAINING/CHAINED` 会标 `chain_code` / `chain_count`

### 我的

`MSG_CHAINING` 只在 `skip_event` 里 `p += 16` 跳过，**不记录任何连锁信息**，UI 也不显示。

### 后果

发动连锁时，玩家看不到「当前连锁 1、2、3」和连锁里有什么卡。对复杂的时点操作影响很大。

---

## 6. 【轻】手牌 10 格上限

`#define HAND_SLOTS 10`，`render_snapshot` 里 `if (i < s->hand_n && s->hand[i])` 只填前 10 格。

上游 `client_field.cpp` 手牌超过 6 张时用 `t->X = 1.9f + sequence * 4.0f / (count - 1)` **压缩排布**，支持更多。

`DUEL_MAX_HAND 16`（引擎侧）> `HAND_SLOTS 10`（UI 侧）。手牌超过 10 张时，**第 11 张起看不到，也无法点选**。这在「强欲之壶」「手札抹杀」类效果下可能发生。

---

## 7. 【轻】其他 UI 缺口

| 项 | 说明 |
|---|---|
| 场地魔法区无「场地」视觉提示 | 只靠金色边框，无文字标签（曾加过又去掉） |
| 除外区未做弹出列表 | 引擎有 `removed_list`，UI 只有 `pile_click_cb` 绑了墓地；除外格绑的是 `GRP_RFG` 单卡详情 |
| 卡组顶/墓地顶预览 | 无 |
| 超量素材/指示物(counter) | 未显示（`QUERY_OVERLAY_CARD/QUERY_COUNTERS` 未查） |
| 装备卡关系 | 未显示 |
| 效果目标标记 | 未显示 |

---

## 8. 已核对正确的 UI 部分

| 项 | 核对依据 |
|---|---|
| 区域左右镜像 | `materials.cpp:185-243` ✅ |
| 额外怪区共用带 | `mzone[0][5]` / `mzone[1][5]` 同 y 带 ✅ |
| `szone[5]`=场地魔法 | `get_pzone_sequence()` ✅ |
| 盖牌保密（自己看名字/对手看`?`） | 上游服务端 `WriteInt32(pbuf,0)` 等价 ✅ |
| 对手手牌按 `POS_FACEUP` 判公开 | `field.cpp:164 EFFECT_PUBLIC` ✅ |
| 墓地列表顺序（末尾最新） | 上游 `list_grave.push_back` ✅ |
| 选项分组/折叠/滚动 | 自建，无上游对应 ✅ |

---

## 9. 与引擎审计的对应关系

引擎审计（`板载YGOPro源码审计.md`）里的问题：

- 2.1 六类消息未处理 → **UI 会卡在"等待请求"无响应**
- 2.2 CAP 截断 → 表现为选项错乱
- 2.3 winner 平局 → UI 误报 "AI wins"
- 2.4 CONFIRM_CARDS 不展示 → UI 少了"查看卡"的界面

**UI 侧新增的独立问题**：
- 攻防非实时（第 2 节）
- 攻/守表示缺失（第 3 节）
- 多选无反馈（第 4 节）
- 连锁不显示（第 5 节）
- 手牌 10 格上限（第 6 节）

---

## 10. 优先级建议

| 优先级 | 项 | 工作量 |
|---|---|---|
| P0 | 攻防改为实时值（query flag + 快照字段） | 小 |
| P0 | 攻/守表示视觉区分 | 小 |
| P1 | 多选高亮反馈 | 小 |
| P1 | 手牌格数扩到 16 | 小 |
| P2 | 连锁显示 | 中 |
| P2 | CONFIRM_CARDS 查看界面 | 中 |
| P3 | 除外列表、counter、装备关系 | 大 |

---

## 11. 审计边界

- 本文只通读**我方 UI 源码**并对照上游 C++ 客户端逻辑
- **未在板上实测**这些缺失的实际影响（如攻防变化确实看不出来）
- 上游 `ClientCard` 的 3D 渲染细节（旋转/材质）未逐行比对，只提取了 position→朝向的映射规则
