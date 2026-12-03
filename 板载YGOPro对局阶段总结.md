# 板载 YGOPro 对局移植（B 路线）阶段总结

- 整理日期：2026-11-28
- 板卡：Vanxoak HD-RK3506-EVB V1.1（RK3506G2，3×Cortex-A7 1.5GHz，128MB DDR3L，**无 3D GPU**）
- 目标：在无 GPU 的嵌入式板上跑游戏王对局
- 结论：**B 路线（无头裁决引擎 + 自绘 LVGL 界面）完全可行，已实现可玩的对局**

---

## 1. 结论先行

| 项 | 状态 |
|---|---|
| ocgcore 交叉编译到 ARM | ✅ 通过 |
| 板上完整对局（人机） | ✅ 通过，13~50 回合正常判定胜负 |
| 与现有 LVGL PLC 应用共存 | ✅ 独立页面，主页入口 |
| 内存占用 | 峰值约 3 MB（引擎）+ LVGL 应用常驻约 30 MB |
| 单局耗时 | 0.02~0.05 秒（纯 CPU 裁决） |

**核心可行性判断**：裁决逻辑 100% 是 CPU + Lua 脚本 + 卡数据，**不依赖 GPU/OpenGL/Android**。这是 B 路线成立的根因。

---

## 2. 架构

```
┌─────────────────────────────────────────────┐
│  my_lvgl_app (LVGL 9.1, 1024x600)           │
│  ├─ 主页 / PLC / 串口 / PWM ...（原有）      │
│  └─ duel 页（新增）                          │
│       ├─ duel_ui.c   ← LVGL 界面 + 触摸      │
│       └─ duel_engine.c ← 引擎封装 + 线程      │
│              ↓ dlopen                        │
│       /userdata/duel/libocgcore.so (ARM)    │
│              ↓ 按需读取                       │
│       /userdata/duel/script/*.lua (16 个)   │
└─────────────────────────────────────────────┘
```

- **引擎线程**独立于 LVGL 主线程跑 `process()` 循环
- 人类请求经 `post_request()` 上抛 UI 等待应答；AI 请求由启发式自动应答
- 快照（`duel_snapshot`）加锁读写，UI 每 100ms 轮询

## 3. 源码文件

| 文件 | 行数 | 职责 |
|---|---|---|
| `lvgl_app/duel/duel_engine.c` | 1403 | ocgcore 绑定、消息解析、线程、快照 |
| `lvgl_app/duel/duel_ui.c` | 1247 | LVGL 对战界面、触摸交互 |
| `lvgl_app/duel/duel_data.h` | 90 | 自动生成：21 张卡数据 + 2 套卡组 |
| `lvgl_app/duel/duel_engine.h` | 151 | 引擎对外接口 |
| `lvgl_app/duel/duel_ui.h` | 20 | UI 接口 |

改动的既有文件：
- `lvgl_app/main.c`：主页加 `duel` 按钮、`create_duel_screen_obj()`、`duel_ui_resume()`
- `lvgl_app/CMakeLists.txt`：加 2 个源文件

## 4. 关键源码依据（都来自上游 ygopro）

### 4.1 卡组洗牌——core 不做，客户端负责

`start_duel()` 只发牌不洗牌。参考 `single_duel.cpp:110`：
```c
if(!host_info.no_shuffle_deck) {
    rnd.shuffle_vector(pdeck[0].main);
    rnd.shuffle_vector(pdeck[1].main);
}
```
实现：`build_deck()` 里先展开 40 张 → xorshift32 洗牌 → 逆序装载。

### 4.2 内置人机——`DUEL_SIMPLE_AI`

`opt = (3<<16) | 0x40u`。core 的 `playerop.cpp` 里 9 个 select 函数判断此标志自动应答：
`effect_yes_no / yes_no / option / card / unselect_card / chain / place / position / sort_card`。

core **不覆盖**的三类需自己实现：`SELECT_COUNTER / SELECT_SUM / SORT_CARD`。

### 4.3 时点询问——`spe_effect` / `spe_count`

`processor.cpp:994` 注释：
```c
// core.spe_effect[p]: # of optional trigger effects, activate/quick effect with hints
```
每个动作后 core 都会 `add_process(PROCESSOR_SELECT_CHAIN, ..., core.spe_effect[p])`。
- `spe_count > 0` → 有时点可发动
- `spe_count == 0x7f` → 从多个诱发效果中选一个（不可跳过）
- 源码可证：`cnt == 0` ⇒ `spe == 0`，因此 `cnt==0` 静默跳过是正确的

### 4.4 盖牌保密——core 不保密，必须 UI 裁剪

`query_field_card()` 对任何玩家都返回真实 `data.code`。上游是网络模式，由服务端裁剪：
```c
// single_duel.cpp MSG_SET / MSG_MOVE
BufferIO::WriteInt32(pbuf, 0);   // 把 code 改成 0 再发给对手
```
本地单进程对局没有服务端，**保密必须在 UI 层做**。

### 4.5 对手手牌公开——`EFFECT_PUBLIC`

```c
// field.cpp:164
uint32_t pos = pcard->is_affected_by_effect(EFFECT_PUBLIC) ? POS_FACEUP : POS_FACEDOWN;
```
被效果公开的手牌 `position = POS_FACEUP`，据此判断是否显示真实卡名。

### 4.6 场地布局——`materials.cpp:185-243`

每个区域是硬编码 3D 顶点坐标，**对手 P1 是完全镜像**：

| 区域 | 自己 P0 | 对手 P1 |
|---|---|---|
| 场地魔法 `szone[5]` | x=0.2~1.0（最左） | x=6.9~7.7（最右） |
| 怪兽 `mzone[i]` | x=1.2+i*1.1（正序） | x=6.7-i*1.1（**反序**） |
| 魔陷 `szone[i]` | x=1.2+i*1.1 | x=6.7-i*1.1（反序） |
| 卡组/墓地 | x=6.9~7.7（右） | x=0.2~1.0（左） |
| 额外卡组 | x=0.2~1.0（左） | x=6.9~7.7（右） |
| 除外 | x=7.9~8.7（最右） | x=-0.8~0.0（最左） |

换算：`px = 单位/8.7*760`

### 4.7 区域槽位——`szone` 8 格不是 8 个魔陷位

`get_pzone_sequence()`：
- `szone[0..4]` = 5 个普通魔法陷阱区
- `szone[5]` = **场地魔法区**
- `szone[6..7]` = 灵摆区（MR3）

### 4.8 额外怪兽区——双方共用

`mzone[0][5]` y=-0.6~0.6、`mzone[1][5]` y=0.6~-0.6，**同一条带**。
列位：`mzone[5]` 对应怪兽区第 2 列，`mzone[6]` 对应第 4 列。

## 5. 已实现功能

### 界面
- 双方场地：怪兽 5 主槽 + 2 共用额外怪槽、魔陷 5 槽 + 场地魔法（金边）+ 灵摆
- 卡组/额外/墓地/除外 独立格子，显示数量；墓地点开有**可滚动完整列表**
- 卡片**按类型分色**（参照实体卡框）：
  通常怪土黄 / 效果怪橙棕 / 仪式蓝 / 融合紫 / 同调银白 / 超量黑 / 连接深蓝 / 魔法青绿 / 陷阱玫红 / 盖放灰
- 怪兽格：名字可裁切 + **攻防固定贴底行**
- 右侧信息栏：对手手牌数、**动作日志**、**卡片详情**（点任意卡查看）
- **对手手牌区**：未公开显示 `?`，被效果公开后显示真实卡名+类型色

### 交互
- 选项按类别分组：**横向并排大按钮**，点开才显示该分支条目，互斥切换、当前分支高亮
- 选项条数**不限**（可滚动），修复了原来 10 条上限吞掉 `End Phase` 导致的卡死
- 墓地/除外列表点行 → 右侧显示详情；点弹层外收起
- Back 退出立即停引擎；Rematch 换种子重开

## 6. 已修复的关键 Bug

| Bug | 后果 | 修法 |
|---|---|---|
| `OPT_SLOTS=10` 固定槽 | 第 11 个选项（常是 End Phase）被吞 → 无法结束回合 | 改动态滚动列表 |
| `opt_grp_body[]` 从未赋值 | 点折叠头 → NULL 解引用 → **板端段错误** | 赋值 + NULL 保护 |
| 组指针数组跨轮残留 | 上轮 4 组、本轮 2 组时野指针 → 段错误 | 每轮开头清空 |
| `duel_ui_shutdown` 删定时器但 resume 不建 | 退出再进 → 界面永不刷新（"开不了局"） | 改 pause/resume |
| `MSG_RETRY` 未处理 | 选够祭品数不足时 core 无限重试 → 卡死 | 重放上条 select 消息字节 |
| `handle_place` 玩家号写死 0 | AI 放置时无限 RETRY | 按实际 player 填 |
| `handle_idle` 把 `toEP` 当"必须结束" | 从不召唤、从不进战阶 | 删掉误判 |
| `LOCATION_*` 当索引用 | 日志错乱（如 `Hand->Extra`） | 改位掩码判断 |
| 右栏 x=712 与场地 x=760 重叠 48px | 界面遮挡 | 右栏移到 768 |
| `pile_list` 未清默认主题 | 灰底+蓝框 | `lv_obj_remove_style_all` |
| AI 优先级缺盖放 | AI 从不盖牌 | 加 `3(盖怪)/4(盖魔陷)` |

## 7. 未完成 / 已知限制

| 项 | 说明 |
|---|---|
| **中文显示** | 板上无中文字库，界面全英文。要中文需内嵌字库或 FreeType+TTF |
| 卡组仅 2 套 40 张 | 21 种经典卡；扩卡需重新生成 `duel_data.h` 并带对应脚本 |
| 卡图 | 未实现（纯文字界面） |
| AI 强度 | 启发式偏强且单调（有资源就全打出来） |
| 脚本内存 | core 的 `load_script` 不 free buffer，长期对局会累积泄漏（上游问题） |
| 额外怪槽共用带 | 视觉上做了上下两半，但语义上未严格按"先占先得"限制 |

## 8. 部署方式

板上：
```
/userdata/duel/libocgcore.so      1.2 MB
/userdata/duel/script/*.lua       16 个（3 系统 + 13 张卡）
/root/my_lvgl_app                 应用（自动启动脚本 cp 到 /root/.run/）
```

启动方式：
```sh
cd /userdata/duel && /root/.run/my_lvgl_app        # 主页，手动点 duel
cd /userdata/duel && /root/.run/my_lvgl_app duel   # 直接进对局页
```

**注意**：不要带 `DUEL_AUTOPLAY=1`（那是自动演示，会自己点掉选项，用户无法操作）。

## 9. 重新生成卡数据

```sh
# 数据源
/tmp/ygodb/locales/zh-CN/cards.cdb   # 卡属性
/tmp/ygodb/locales/en-US/cards.cdb   # 英文名 + 效果文本
/tmp/ygopro-scripts/c*.lua           # 卡脚本
```

修改卡组后需：
1. 重新生成 `duel_data.h`（卡表 + 卡组定义 + 效果文本）
2. 把新用到的脚本拷到 `/userdata/duel/script/`
3. 重新交叉编译

## 10. 验收边界

**可以宣称**：板上完成了从主页进入、人机对局、完整回合推进、胜负判定、退出重进的可玩闭环；验证过 100 个种子无卡死。

**不能宣称**：界面中文化、完整卡池、卡图、竞技级 AI、大规模长期稳定性（有脚本内存泄漏）。
