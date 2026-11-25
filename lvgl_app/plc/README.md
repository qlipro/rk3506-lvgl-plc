# PLC 继电器内核

纯 C99、无 LVGL/GPIO/串口依赖的软 PLC 继电器内核。当前目标是先把扫描顺序、触点、线圈、内部继电器和输出映像做正确。

## 已支持

| 类别 | 指令 |
|---|---|
| 触点 | `LD`、`LDI`、`AND`、`ANI`、`OR`、`ORI` |
| 块连接 | `ANB`、`ORB` |
| 分支 | `MPS`、`MRD`、`MPP` |
| 线圈 | `OUT`、`SET`、`RST` |
| 定时器 | `TON`（`TMR` 作为别名） |
| 其他 | `NOP`、`END`、`MAINEND` |
| 软元件 | `X`、`Y`、`M`、`T` |
| 系统继电器 | `M8000`、`M8001`、`M8002`、`M8003`、`M8013` |

`X/Y` 按八进制解析，`M` 按十进制解析，与 H5U/三菱习惯一致。

## 地址范围

```text
X0～X1777    1024 点
Y0～Y1777    1024 点
M0～M8191    8192 点（含 M8013）
T0～T31      32 点（接通延时定时器）
```

板载实际只使用 `X0～X3`、`Y0～Y4`，其余地址先保留给导入程序和后续扩展。未映射的物理 I/O 不会自动动作，由上层 I/O 层决定。

## 扫描规则

每次 `plc_scan()`：

1. 根据调用者传入的 `now_ms` 更新 `M8000/M8002/M8013` 等系统继电器；
2. 清空本次扫描的临时逻辑栈；
3. 从第一条指令执行到 `END`；
4. 直接更新 `Y`/`M` 映像；
5. 调用者扫描结束后读取 `Y`，再提交到 GPIO。

`M8013` 是 1 秒周期时钟，500 ms 低、500 ms 高。`M8002` 只在第一次扫描为 ON。

`OUT`/`SET`/`RST` 之后，必须用新的 `LD` 开始下一条梯级；同一条梯级可以连续写多个线圈。

## 已实现的语义

```text
LD X0
OR Y0
ANI X1
OUT Y0
```

表示自锁：

```text
Y0 = (X0 OR Y0) AND NOT X1
```

并联：

```text
LD X0
OR X1
OUT Y0
```

块或：

```text
LD X0
AND X1
LD X2
AND X3
ORB
OUT Y0
```

块与：

```text
LD X0
OR X1
LD X2
OR X3
ANB
OUT Y0
```

多输出：

```text
LD X0
MPS
AND X1
OUT Y0
MRD
AND X2
OUT Y1
MPP
AND X3
OUT Y2
```

## 定时器（TON）

`TON` 是接通延时定时器，操作数为 `T` 地址和延时时间（毫秒）：

```text
LD X0
TON T0 1000
LD T0
OUT Y4
```

含义：`X0` 为 ON 时 `T0` 开始计时，累计到 1000 ms 后 `T0` 触点闭合，`Y4` 得电；`X0` 断开则 `T0` 复位，触点断开。

实现要点：

- 时间基准为 **1 ms**，设定值单位就是毫秒，范围 `0～2147483647`；
- 定时器按 `now_ms` 的真实经过时间累计，**不按扫描次数累计**，扫描间隔变化不影响定时精度；
- `T0～T31` 的“完成位”存放在 `PlcMemory.t[]`，可像普通触点一样用 `LD T0`/`LDI T0` 读取；
- 定时值在每次执行 `TON` 时刷新，可在运行中修改；
- 输入为 OFF 时定时器复位，`ET`（已计时时间）归零；
- `TMR` 是 `TON` 的别名，两者编译结果相同。

定时器当前值可通过 `plc_timer_get_et_ms()` 读取，设定值通过 `plc_timer_get_preset_ms()` 读取。

## 使用方式

```c
#include "plc.h"

PlcProgram program;
PlcMemory memory;
PlcRuntime runtime;
PlcDiagnostic diag;

plc_program_init(&program);
if (plc_program_parse(&program, source, &diag) != PLC_OK) {
    /* diag.line / diag.message */
}

plc_memory_init(&memory);
plc_runtime_init(&runtime);

plc_memory_set_bit(&memory, PLC_DEV_X, 0, 1);
if (plc_scan(&program, &memory, &runtime, monotonic_ms(), &diag) != PLC_OK) {
    /* 进入故障态，关闭实际输出 */
}

uint8_t y0 = plc_memory_get_bit(&memory, PLC_DEV_Y, 0);
```

`now_ms` 应来自单调时钟。扫描线程不要调用 LVGL、文件 I/O、`printf` 或阻塞串口。

## 扫描线程（plc_runtime）

直接调用 `plc_scan()` 是单次扫描，适合测试。板载运行时用 [plc_runtime.h](plc_runtime.h) 提供的 `PlcService` 把扫描放进独立线程：

```c
#include "plc_runtime.h"

PlcService *service = plc_service_create(20u);   /* 20 ms 扫描周期 */
plc_service_start_thread(service);

plc_service_set_program(service, &program);      /* 编译在界面线程完成 */
plc_service_command(service, PLC_CMD_START);

uint8_t x[4] = {1, 0, 0, 0};
plc_service_set_inputs(service, x, sizeof(x));

PlcSnapshot snap;
plc_service_get_snapshot(service, &snap);        /* 双缓冲快照，界面只读它 */
/* snap.x / snap.y / snap.m / snap.t / snap.scan_count / snap.running */

plc_service_command(service, PLC_CMD_STOP);
plc_service_destroy(service);
```

线程约定：

- 扫描线程只调用 `plc_scan()`、更新统计和发布快照，**不调用 LVGL、文件 I/O、`printf`、阻塞串口**；
- 界面线程只写输入映像、发命令、读快照，**不直接碰运行中的 `PlcMemory`**；
- 快照双缓冲，界面读到的永远是一份完整快照，不会看到扫描中途的中间态；
- `PlcScanStats` 记录扫描次数、周期、最大周期、执行耗时和 overrun 次数；
- 扫描出错时服务自动进入 STOP 并清空输出映像，快照里的 `fault` 与 `fault_diag` 给出原因。

## 工程保存/加载（plc_store）

工程以带版本号的 JSON 持久化，默认写到 `/userdata/plc/projects/<name>.json`（可用环境变量 `PLC_PROJECT_DIR` 覆盖基目录）。模型与序列化在 [plc_program.h](plc_program.h)，文件读写在 [plc_store.h](plc_store.h)。

```c
#include "plc_store.h"

PlcStorePaths paths;
plc_store_paths_init(&paths, NULL);          /* 默认 /userdata/plc */

PlcProject project;
plc_project_init(&project);
/* ... 填入梯级 ... */

PlcDiagnostic diag;
plc_store_save_project(&paths, "demo", &project, &diag);   /* 原子写 */
plc_store_load_project(&paths, "demo", &project, &diag);   /* 解析+校验+校验和 */
plc_store_list_projects(&paths, buf, sizeof(buf), &diag);  /* 列出工程名 */
plc_store_delete_project(&paths, "demo", &diag);
```

保存与加载约定：

- **原子写**：先写 `<name>.json.tmp`，`fsync` 后 `rename` 覆盖 `<name>.json`，并保留上一版为 `<name>.json.bak`；目录也 `fsync`，掉电不会留下半截文件；
- **校验和**：JSON 内含 FNV-1a 校验和，加载时重新计算并比对，不一致直接拒绝；
- **校验和只覆盖落盘字段**：空触点不写入 JSON，也不参与校验和，因此“放置触点后又删除”留下的空单元不会让保存的文件无法加载；
- **版本兼容**：当前格式版本为 4（梯级改为串联链 + 可嵌套并联块）。版本 1～3 的旧文件仍可加载并按原语义转成新模型，SAVE 后写成版本 4；版本 1 的校验和把未序列化的空单元字段也算进去了，无法从文件本身复算，读取时以解析和结构校验为准；
- **启动校验**：校验格式名、版本号、地址范围、线圈/设备组合，任一不合法都拒绝加载，不做“尽量加载”；
- **空间检查**：保存前用 `statfs` 检查剩余空间，不足明确报错，不静默截断；
- **路径安全**：工程名只允许字母、数字、`_`、`-`，长度受限（最多 31 个字符），拒绝 `..`、`/` 等，防止越出 `projects/` 目录；
- **名称一致性**：写盘时工程名与文件名取同一个值，加载后以文件名为准，避免文件内部旧名字改变后续 SAVE/DELETE 的目标；
- **校准与保持量**：预留了独立文件的位置，当前尚未实现，后续与程序分开保存。

## 编译和测试

```sh
cd lvgl_app/plc
make test        # 继电器内核 + 扫描线程主机测试
make sanitize    # ASan + UBSan
make plc_check   # IL 语法检查器
./plc_check ../../autoshop_MAIN.txt
```

板端工程持久化自测（交叉编译后拷到板子上跑，不依赖 LVGL）：

```sh
PLC_PROJECT_DIR=/userdata/plc ./board_selftest        # 加载、重存、新建往返
PLC_PROJECT_DIR=/userdata/plc ./board_selftest demo   # 只探测指定工程
```

交叉编译对象：

```sh
/opt/arm-buildroot-linux-gnueabihf_sdk-buildroot/bin/arm-buildroot-linux-gnueabihf-gcc \
  -std=c99 -O2 -Wall -Wextra -Wpedantic -Werror -I. -c plc_il.c
```

## LVGL 编辑器

入口在 [../plc_ui.c](../plc_ui.c) 和 [../plc_ui.h](../plc_ui.h)，主页新增 `plc` 按钮，也可用：

```sh
./my_lvgl_app plc
```

![PLC editor](plc_screen_tree.png)

界面按 AutoShop 分区：

- 顶部：返回、标题、SIM 标识、RUN/STOP；
- 左侧：NO、NC、OUT、SET、RST、TON、DELETE、CLEAR ALL；
- 中间：工程栏（`OPEN` 下拉框 + 工程名输入框 + `NEW` / `SAVE` / `LOAD` / `DEL`），下方 48 条梯级；整棵与/或树一次画完，梯级高度随并联行数增长；
- 右侧：检查器、设备下拉框、TON 定时值下拉框、X0～X3 模拟开关、在线监视；
- 底部：编译/运行状态、扫描计数。

操作顺序：先点梯级单元，再选左侧元件；右侧下拉框修改 `X/Y/M/T` 地址。方向键和 `BRANCH` / `JOIN` 用于连线，见下节。RUN 后会自动编译并由独立扫描线程每 20 ms 扫描。模拟运行只更新 `X/Y/M/T` 映像，不接 GPIO。

工程保存：在工程栏用 `OPEN` 下拉框选择已有工程（会自动填入名称框），或点 `NEW` 清空名称框后用屏幕键盘输入新名字，再点 **SAVE** 写入 `/userdata/plc/projects/`；点 **LOAD** 按名称框里的文件名读回编辑器；点 **DEL** 删除该工程。保存采用原子写并保留上一版 `.bak`，加载时校验格式、校验和与地址合法性。名称只允许字母、数字、`_`、`-`，最多 31 个字符；非法或空名称会在状态栏给出原因，不会静默改成别的工程。

## 梯级布局：任意深度串并联嵌套

每条梯级是一条**串联链**，链上每个位置（槽）可以是：

- 空；
- 一个触点；
- 一个**并联块**：块内有 A/B 两条支路，每条支路本身又是一条串联链，链上的槽同样可以是触点或更深的并联块。

因此模型本身就是一棵与/或树，`X0·(X1 + X2·X3)`、`(X0+X1)·(X2+X3)·X4` 这类任意嵌套都能表示。每梯级最多 6 个并联块（也即嵌套深度上限），块号在梯级内固定，不依赖动态内存。

### 编辑方式（整树渲染）

画布不再分“层”，而是把整棵与/或树一次展开：

- 梯级 = 顶层的串联链。梯级根部的 A/B 两行是根并联块的两条支路；嵌套块直接在其所在行下方展开；
- 每行的 y 坐标、每条横线和竖轨都由 `plc_layout.c` 计算；一条梯级有几行，就占几行的高度，后面的梯级自动下移；
- 空支路显示一个可点击的 `+A` / `+B` 插入点，点它选中该空槽；空槽被选中时还会在支路末尾显示一个橙色光标格；
- 选中任意单元后，检查器按 `(block, branch, slot)` 显示位置，不再有 `OPEN` / `UP` 逐层进入。

方向键语义：

- `NEXT >`：当前空槽先落一个 NO 触点，然后右移一格；移到已有元件上就是“接回该支路”；
- `BRANCH v`：只把当前槽包成一个并联块（原元件留在 A 支路，B 支路生成一个新触点），光标立刻落在新支路第一格；
- `JOIN ^`：从块内回到父链上该块右侧的汇合槽；根块汇合到线圈；
- `< BACK`：在同一串联链内左移一格；
- `INS at cursor`：在当前位置插入空槽，右侧元件右移；`DELETE` 删除并左移闭合。
- 点空白区域：在该行对应的支路追加一个 NO 触点并选中，随后可直接改 NO/NC/地址。行尾空白是并联组之后的串联触点；下面支路的空白则加在该支路；支路已满时状态栏提示先删除。

所有编辑都先停止运行。选中单元会自动滚入可视区。板端自测：

```sh
PLC_UI_RENDER_SMOKE=1 ./my_lvgl_app plc    # 构造 X0*(X1+(X2+X3))，校验 4 行、梯级堆叠和末行元件坐标
PLC_UI_BLANK_SMOKE=1 ./my_lvgl_app plc     # 空白区域点击：行尾串联触点 + 下方支路触点
PLC_UI_LOAD=yy PLC_UI_RUN=1 ./my_lvgl_app plc  # 台架：载入 yy 并直接进入 RUN
```

线圈的绿色状态直接取监控快照里的输出位（`Y/M/T`），不再由界面重算梯级逻辑，
因此空并联支路不会被误当成导通，SET/RST/TON 也显示真实输出。

### 编译

编译是递归的，块用 `ANB/ORB` 与串联链结合：

```text
X0·(X1 + X2)              (X0+X1)·(X2+X3)          X0·(X1 + X2·X3)
LD X0                     LD X0                     LD X0
LD X1                     LD X1                     LD X1
LD X2                     ORB                       LD X2
ORB                       LD X2                     LD X3
ANB                       LD X3                     ORB
OUT Y0                    ORB                       ORB
                          ANB                       ANB
                          OUT Y0                    OUT Y0
```

（最后一列的 `X2·X3` 是串联，所以是 `LD X2 / AND X3`；这里为了对比按块展开写。）

### 旧工程兼容

格式版本 4。版本 1～3 的文件按原语义读入并转换：

- 版本 3 的 `columns` 梯级 → 每列的 A/B 两行变成一个并联块（单行仍是普通触点）；
- 版本 3 的 `legacy` 梯级（A、B 两条完整支路并联）→ 整条梯级一个并联块，A/B 两条支路原样保留；
- 版本 1、2 按同样的两行结构读入，校验和算法按各自版本重算。

转换只在逻辑等价时进行：单行触点、或两条支路都只有一个触点且在同一列。真正交错使用 A/B 两行的旧梯级保持原状（作为整梯级的一个并联块），不会改变任何一条指令。板子上现有工程实测编译输出与改造前逐条一致。

### 空梯级与演示

启动时梯级为空（每级保留 A/B 两行插入点）。画 `(X0·X1)+(X2·X3)`：

1. 点 `1A` 的 `+`，按两次 `NEXT >`，A 行得到 X0、X1；
2. 点 `1B` 的 `+`，再按两次 `NEXT >`，B 行得到 X2、X3；
3. 点右侧线圈格，选左侧 `( ) OUT`，设备下拉选 `Y0`。

编译后的 IL 是 `LD X0 / AND X1 / LD X2 / AND X3 / ORB / OUT Y0`，与板端 `DIR` 冒烟的真值表一致。旧工程 `demo` 可以直接从工程栏 `OPEN` 下拉选择后 `LOAD`。

放置 `TON` 的方法：选中某条梯级的输出位，点左侧 `(T) TON`，右侧 `DEVICE` 下拉选 `T0～T31`，再点 `TIME (ms)` 输入框，用屏幕数字键盘输入延时毫秒数（1～2147483647），点键盘上的勾确认、叉取消。输入过程中合法数字会立即写入模型，`RUN` 用的是框里显示的值。`TON` 的定时值在编译时写成 `TON T<n> <ms>`。

## 当前边界

- 不支持 `MOV`、`CRC`、`SerialSR`、`D` 数据寄存器和 `C` 计数器；遇到会停在准确行号并返回 `PLC_ERR_UNSUPPORTED`，H5U 通信样本暂时只能通过语法检查，不能执行。
- 同一地址的 `OUT` 重复出现会编译报错，避免两个线圈争抢输出。
- 编辑器支持任意深度串并联嵌套，整树一次展开；每梯级并联块数量上限 6。布局超过 8 行或 7 列时会被裁剪（`PlcLayout.overflow`），界面暂未弹提示。
- 尚未接入 GPIO、ADC、PWM 和安全状态机。
- 尚未实现掉电保持、强制输出；校准参数也尚未单独保存。
- 扫描已在独立线程执行，界面只读双缓冲快照；但输入目前仍由界面模拟开关提供，尚未接真实 GPIO/ADC。
- 扫描运行时出错会自动清空输出映像并进入 STOP，快照里的 `fault`/`fault_diag` 记录原因；接真实输出前仍需上层确认物理输出已关闭。

## 下一步

1. 接 GPIO 输入/输出，并验证 STOP、退出、故障时的安全输出；
2. 再按需增加 `D/MOV/CRC`；
3. 最后才做 `SerialSR` 的独立串口任务层。
