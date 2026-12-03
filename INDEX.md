# INDEX — 新对话从这里开始

工作区：`/home/jt/my_workspace`　仓库：Git（2026-11-25 23:2x 建立，基线提交 `1e8ab5f`）
主线：RK3506G + Linux 6.1 + LVGL 板载软 PLC

**读这一份就够，不要每次重新 `ls` / `grep` / `md5sum` 摸索现状。**
本文只回答三件事：谁是唯一事实来源、当前基线是什么、哪些结论已失效或未验证。

---

## 1. 唯一事实来源

事实冲突时，按此顺序取信：

| 顺序 | 文件 | 管什么 |
|---|---|---|
| 1 | 本文 | 基线哈希、失效结论、失败归因 |
| 2 | [工作现状整理.md](工作现状整理.md) | PLC 现状、缺口分级、验收边界。**最新、最准** |
| 3 | `lvgl_app/plc/README.md` | PLC 内核 API、工程 JSON 格式、存储语义 |
| 4 | [autoshop解包与样本分析.md](autoshop解包与样本分析.md) | H5U 目标、报文还原 |
| 5 | [维修记录_HD-RK3506-EVB_MIPI黑屏.md](维修记录_HD-RK3506-EVB_MIPI黑屏.md) | 已修复的硬件故障，结论稳定 |
| 6 | [硬件与设备树笔记.md](硬件与设备树笔记.md) | PWM/sysfs 坑、pinmux 寄存器实测值、NAND boot 分区烧录流程 |
| 7 | [板载梯形图PLC实施方案.md](板载梯形图PLC实施方案.md) | **需求与架构参考，不是状态**。见第 4 节 |

`plc_ui.c` 及其以上源码 > 任何文档。文档与代码不一致时，以代码为准并修文档。

---

## 2. 当前基线（2026-11-25 23:20 实测）

| 对象 | 值 |
|---|---|
| `lvgl_app/plc_ui.c` | mtime `11-25 23:18:07`，124,360 B |
| `build_plc/my_lvgl_app` | md5 `4dce139972b45b6d63197f5dd8989638` |
| `lvgl_app/build/my_lvgl_app` | md5 **同上**（两目录产物已一致） |
| 文档记录的板上版本 | `/root/my_lvgl_app` = `f5c3841f…`（22:20 部署） |

⚠️ **工作区二进制与板上二进制已经不是同一个版本。** 23:18 之后 `plc_ui.c` 又被改过并重新构建，但**尚未部署到板、尚未板端验证**。引用板上验证结论时必须以 `f5c3841f…` 为前提，不要默认它覆盖当前源码。

**核验约定**：已记录基线的对象，不因"保险起见"重跑哈希。只有 mtime/哈希变化（说明另一会话动过）才重查。

---

## 3. 失败原因总结

分四类，处理策略不同。**不要把"未验证"当成"已失败"，也不要把"预期拒绝"当成 bug。**

### 3.1 真实缺陷，未修复（接实机前必須处理）

| 现象 | 根因 | 状态 |
|---|---|---|
| 48 梯级满配保存报 `does not fit` | 需 36,727 B，`PLC_PROJECT_JSON_BUFFER_SIZE` 固定 16,384 B | 未修 |
| 多梯级 RUN 报 `program text too long` | `compile_model()` 缓冲 4,096 B，满配需 ~7,200 B，约 27 梯级封顶 | 未修 |
| 连续 20 条 START/STOP 全部返回 `PLC_OK` | `plc_service_command()` 在 `cmd_count >= PLC_CMD_QUEUE_DEPTH`(8) 时静默不处理仍返回成功 | 未修，**安全隐患** |
| 保存掉电后主工程消失 | 先 `rename(主,.bak)` 再 `rename(.tmp,主)`，两步间掉电只剩 `.bak`，且界面无加载 `.bak` 入口 | 未修 |

前三条已由探针实测复现，不是推测。`STOP` 丢失会让界面显示"已停止"而扫描线程仍在跑——接物理输出前必须改为返回错误或走不可丢弃通道。

### 3.2 功能缺口，属预期行为（不是 bug）

| 现象 | 原因 |
|---|---|
| AutoShop `MAIN` 在第 3 行拒绝 `MOV` | 内核只有继电器指令，缺 `D/MOV/CRC/SerialSR`。**明确报错不静默跳过是正确的设计** |
| `scan_ms` 改不回非 20 ms | UI 固定写 20 ms 且读取后不应用，可配置扫描周期未闭环 |
| 启动梯形图为空但状态栏说 "demo ladder loaded" | `init_demo_ladder()` 已全部注释，文案未同步 |

### 3.3 未验证（≠ 失败，不要当已通过）

- **真实板端 I/O 闭环**：至今只有 SIM 输入，无 GPIO/ADC 输出闭环。
- **板端工程存储自测**：只有主机 `board_check` 通过，文档已明确"不能等同板端通过"。
- **当前源码（`4dce1399…`）的任何验证**：主机测试与 ARM 构建是否为改后重跑，无记录。
- **最新界面截图**：现存截图多数早于 `OPEN/NEW` 工程栏和空演示梯级改动。

### 3.4 工具/操作层面失败（可忽略，不构成项目状态）

- `lvgl_app/cmake.logcd`：内容是 `EXIT=127 /home/jt/my_workspace/lvgl_app rm -rf build`。shell 重定向拼错（`> cmake.log` 后面误接了 `cd`），`exit 127` = command not found，错误被写进了这个文件。**纯垃圾，已 gitignore**。
- 根目录 10 个 `.ppm`：`fbcapture` 原始抓帧，转成 png 后未清理原件，纯属累积。

---

## 4. 已失效结论（不要据此决策）

| 位置 | 失效内容 | 现状 |
|---|---|---|
| [板载梯形图PLC实施方案.md](板载梯形图PLC实施方案.md):5 | "GPIO、ADC、串口尚未接入" | 串口页面已实现，但仍未纳入 PLC I/O 所有权 |
| [板载梯形图PLC实施方案.md](板载梯形图PLC实施方案.md):741 起第 13 节 | 列"独立扫描线程"为未接入；"6 条梯级"；"TON 未支持" | 独立线程已接入、48 梯级、TON 已支持 |
| `lvgl_app/plc/README.md` | 保留"默认演示梯级"描述 | 演示梯级已注释，启动为空 |
| `archive/*/板载梯形图PLC实施方案.md` | 与根目录同名文件**逐字节相同**，是过期副本 | 不要读归档里那份 |

**该文档只读第 1–12 节的需求与架构**，状态一律以 [工作现状整理.md](工作现状整理.md) 为准。

---

## 5. 已执行的清理（2026-11-25 23:33）

隔离目录 `archive/pruned-20261125-2330/`，未直接删除。确认无用后可直接 `rm -rf` 该目录。

| 已移出 | 依据 | 体积 |
|---|---|---|
| 根目录 10 个 `.ppm` | 9 个有等价 png（7 个同名一致 + `now2.ppm`→`board_now.png`、`plc_screen2.ppm`→`plc_screen3.png`，均 100%，BGR 序） | 18 MB |
| `lvgl_app/plc/` 测试二进制 ×14 | `make` 可重建（已验证 `make test_plc` + 运行通过） | 5.7 MB |
| `lvgl_app/build/` | 旧构建目录，产物已被 `build_plc/` 覆盖 | 2.4 MB |
| `lvgl_app/cmake.logcd` | `EXIT=127` 的误重定向垃圾 | 8 KB |

**唯一例外已保留**：`plc_screen.ppm` 与所有 png 不等价（全像素比对差 2175 样本），是独立历史画面。已转存为根目录 [plc_screen_hist.png](plc_screen_hist.png)（30 KB，RGB 序已修正），原始 PPM 仍在隔离目录。

### 5.1 不要删的文件（重要）

同哈希 **≠** 可删。以下文件被文档链接直接引用，删除会断链：

| 文件 | 引用位置 |
|---|---|
| 根 `plc_screen.png` | [板载梯形图PLC实施方案.md](板载梯形图PLC实施方案.md):775 `![PLC 编辑器](plc_screen.png)` |
| 根 `plc_render4.png` | [板载梯形图PLC实施方案.md](板载梯形图PLC实施方案.md):838 `![整树渲染](plc_render4.png)` |
| `autoshop_INT_001.txt` | [板载梯形图PLC实施方案.md](板载梯形图PLC实施方案.md):401 |
| `autoshop_SBR_001.txt` | [板载梯形图PLC实施方案.md](板载梯形图PLC实施方案.md):402 |
| `lvgl_app/plc/plc_screen_tree.png` | `lvgl_app/plc/README.md`:254 |

`plc_screen.png` 与 `plc_final.png` 与 `lvgl_app/plc/plc_screen.png` 三者同哈希 `f6c3a158…`，但**前两个被链接**。真要省这 100 KB，成本是改文档，不值。

### 5.2 尚未处理（需决策，非清理遗留）

| 项 | 情况 | 决策点 |
|---|---|---|
| `DXF.zip` ↔ `dxf/` | 解包单文件 `cmp` 逐字节一致 | 保留哪份 |
| `LCEDA.zip` ↔ `lceda_proj/` | 同上 | 保留哪份 |
| `archive/*/` 展开树 ↔ `.tar.gz` | v4 逐文件一致 | 是否只留 tarball |
| `my_pwm.c.bak` | 与 `my_pwm.c` 差 260 行（不是小备份） | 是否已有 git 后可弃 |

`.autoshop_unpack/`（241 MB）**不是缓存**：装着文档引用的 4 个官方帮助页原文，删了链接即失效。磁盘剩 866 GB / 1007 GB，不缺空间，不建议删。

---

## 6. 禁止的重复劳动

- 不要为"证明没动过"重跑 `md5sum`、`find -newermt`、全树 `grep`。看第 2 节基线。
- 不要重复跑已通过的测试。改动后只跑相关测试；`make sanitize` 需明确指令。
- 不要通读三份 PLC 文档对齐状态。读本文 + 第 1 节顺序表。
- 不要重新推导第 3.1 节四条缺陷——已实测复现，直接修。