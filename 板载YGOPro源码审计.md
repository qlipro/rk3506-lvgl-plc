# 板载 YGOPro 对局 —— 源码通读审计

- 审计日期：2026-11-28
- 范围：`lvgl_app/duel/`（2911 行）+ 对上游 `ygopro-core` / `ygopro` 的依赖
- 方法：逐函数通读，与上游 `common.h` / `processor.cpp` / `playerop.cpp` / `materials.cpp` 交叉核对
- **本文只做审计，未修改任何代码**

---

## 1. 总览

| 维度 | 结论 |
|---|---|
| 消息类型覆盖 | 78 个宏对上游 76 个活动类型，**6 类完全未处理** |
| 选择请求处理 | 13 类 SELECT 中 **4 类有缺陷**（CAP 截断） |
| 引擎 API | 1 个死接口，2 个冗余快照字段 |
| UI 功能 | 声称的功能都实现了，但**多处静默失败** |
| 数据正确性 | 洗牌/保密/时点机制**实现正确** |

---

## 2. 未实现 / 有缺陷清单

### 2.1 【严重】6 类消息完全未处理 → 卡死

这 6 个宏**既不在主循环 switch，也不在 `skip_event`**，会落到 `default`：

```c
default: fprintf(stderr, "duel: UNHANDLED msg id=%d (skip 0)\n", m); break;
    // 注意：指针 p 不前进！→ 外层 while 死循环
```

| 宏 | 值 | 触发场景 | 影响 |
|---|---|---|---|
| `M_ANN_RACE` | 140 | 宣言种族（如「DNA改造手术」类） | **双方都卡** |
| `M_ANN_ATTR` | 141 | 宣言属性 | **双方都卡** |
| `M_ANN_CARD` | 142 | 宣言卡名 | **双方都卡** |
| `M_ANN_NUM` | 143 | 宣言数字（骰子/等级） | **双方都卡** |
| `M_RPS` | 132 | 石头剪刀布（先行者决定） | 卡 |
| `M_DISFIELD` | 24 | 选择禁用区域 | 卡 |

**关键点**：`announce_race/attribute/card/number` 在 core 里**没有 `DUEL_SIMPLE_AI` 自动应答**（已核实 `playerop.cpp` 四个函数均无该判断），所以即使是 AI 侧遇到也会卡。

**当前未暴露的原因**：现有两套卡组（21 种卡）**没有任何一张用到这些效果**。

### 2.2 【严重】CAP=24 截断导致消息错位

`handle_idle` / `handle_battle` / `handle_option` 的写法：

```c
int nSummon = rd8(&p); if (nSummon > CAP) nSummon = CAP;   // ← 把计数改小了
for (int i = 0; i < nSummon; ++i) { ... p += 3; }          // ← 指针只走 CAP 条
```

core 发的是**完整数量**的条目，超过 24 时指针少走 → 后续字段全部错位 → 解析出垃圾消息。

对比 `handle_card` 是**正确**的写法（用 `cntRaw` 推进指针，只缓存 CAP 条）：

```c
int cntRaw = rd8(&p);
for (int i = 0; i < cntRaw; ++i) { ... }     // 指针按全量走
```

**受影响**：`handle_idle`（6 个循环全部）、`handle_battle`（2 个）、`handle_option`（1 个）。
**实际风险**：手牌多时 `nAct`（可发动）可能超 24；`nSummon` 一般不会。

### 2.3 【中】`winner` 平局值未归一

```c
case M_WIN: { int w = rd8(&p); ... g_snap.winner = w; }
```

core 的 WIN 消息里 `w` 可能是 `2`（`PLAYER_NONE` = 双败/平局），UI 判断是 `s.winner >= 0`：

```c
if (s.finished && s.winner >= 0) { ... s.winner == 0 ? "YOU" : "AI" }
```

→ 平局会被显示成「**AI wins**」。应把 `w > 1` 归一成 `-1`。

### 2.4 【中】`M_CONFIRM_DECKTOP/CONFIRM_CARDS` 只跳过不展示

`skip_event` 里只是跳过字节：

```c
case M_CONFIRM_DECKTOP: case M_CONFIRM_EXTRATOP: case M_CONFIRM_CARDS:
    { p++; int c = rd8(&p); p += c * 7; break; }
```

这些消息的含义是**「请确认这些卡」**（查看卡组顶/手牌/墓地若干张）。当前实现**不显示给玩家**，等于玩家看不到本该能看的信息。不卡死，但功能缺失。

### 2.5 【中】AI 的盖怪/盖魔陷不区分

`ai_autoselect` 的 idle 优先级 `{5发动, 0召唤, 3盖怪, 4盖魔陷, 6战阶, 7结束}` —— 数字是 respi 低 16 位，但 **respi 的类型编码是 `(idx<<16)|type`**，比较 `&0xffff` 得 type，逻辑正确。不过 AI 永远选第 0 个，不使用 idx 多样性。

### 2.6 【轻】冗余与死代码

| 项 | 说明 |
|---|---|
| `duel_answer_end_phase()` | **UI 从未调用**，死接口（结束阶段靠 idle 选项里的 `>> End Phase`） |
| `g_snap.opp_deck_n` / `my_deck_n` | 引擎每帧计算，**UI 从未读取**（UI 用 `deck_n[2]`） |
| `label_card()` | engine 里定义但**未使用** |
| `wait_for_answer()` | engine 里定义但**未使用** |
| `duel_choice.is_multi` / `allow_ok` | 填了但 UI 逻辑未真正依赖 |
| `handle_counter/sum/sort` | 只做最简兜底（选第0个/空集），未做完整 UI |

### 2.7 【轻】`M_TAG_SWAP` / `M_RELOAD_FIELD` 未处理

- `M_TAG_SWAP`：仅 TAG 双人模式触发，当前单人对局**不会出现**，可不处理。
- `M_RELOAD_FIELD`：`reload_field_info()` 在特定脚本（如「大宇宙」类改场）时触发，当前卡组不会出现。

两者都不在 skip_event，若真出现会卡死。属**潜在风险**。

---

## 3. 已正确实现的（核对无误）

| 功能 | 依据 | 状态 |
|---|---|---|
| 洗牌 | `build_deck()` xorshift32 + 逆序装载 | ✅ 与上游 `single_duel.cpp:110` 一致 |
| 内置人机 | `opt = (3<<16)\|0x40` | ✅ 9 类 select 由 core 自动答 |
| 时点询问 | `spe_count` 判断 | ✅ `cnt==0 ⇒ spe==0` 的推理正确 |
| 盖牌保密 | UI `apply_card_style(owner_is_me)` | ✅ 自己看名字，对手只看 `?` |
| 对手手牌公开 | `EFFECT_PUBLIC → POS_FACEUP` | ✅ 按 position 判断 |
| 墓地/除外列表 | `grave_list/removed_list` | ✅ 顶卡 + 完整列表都对 |
| 场地布局 | `materials.cpp` 坐标换算 | ✅ 含对手镜像、额外怪共用带 |
| 区域槽位 | `szone[5]`=场地魔法 | ✅ 8 格语义正确 |
| `handle_chain` | 用 `cnt` 推进指针 | ✅ 正确 |
| `handle_card` | 用 `cntRaw` 推进 | ✅ 正确 |
| RETRY 重放 | 保存上条 select 原始字节 | ✅ 与上游 `last_successful_msg` 一致 |
| duel_stop 唤醒 | 塞 cancel 应答再 join | ✅ 无死锁 |

---

## 4. 优先级建议

如果要把这套东西做扎实，按此顺序：

1. **补 6 类未处理消息**（2.1）—— 卡死级，但当前卡组不触发，属"埋雷"
2. **修 CAP 截断**（2.2）—— 4 处循环，照 `handle_card` 的写法改
3. **winner 平局归一**（2.3）—— 一行判断
4. **CONFIRM_CARDS 展示**（2.4）—— 影响信息完整性
5. 清理死代码（2.6）

---

## 5. 审计边界

- 本审计**只通读代码，未在板上验证** 2.1/2.2 的实际触发条件
- 2.1 的"当前卡组不触发"是基于 `grep` 脚本库得出的，未逐张确认 `initial_effect` 路径
- 未审计上游 `libocgcore.so` 本身的正确性（视为可信）
