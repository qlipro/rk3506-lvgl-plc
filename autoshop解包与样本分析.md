# AutoShop 本地解包与样本分析

日期：2026-11-24
对象：本机 AutoShop 4.12.0.2、工程 `jj`、导出文件 `MAIN/INT_001/SBR_001`

## 1. 解包结果

| 对象 | 结果 |
|---|---|
| 安装目录 | `C:\Inovance Control\AutoShop`，实际位于 `/mnt/d/Archive/Inovance Control/AutoShop` |
| 安装包 | `AutoShop V4.12.0.2 Setup.exe`，Inno Setup 5.5.0；已有完整安装目录，无需再展开 |
| 帮助文件 | 已用 Windows `hh.exe -decompile` 展开 `AutoShop.chm` 和 `AutoShopH530.chm` |
| 工程 | `jj` 工程目录可读，含 `MAIN.LD`、`Compile/MAIN.compile`、`Export/*.txt` |
| 工程容器 `jj.hcp` | 被正在运行的 AutoShop 独占，Windows 和 WSL 都拒绝读取；不影响本次分析 |
| 导出文本 | GB18030 + CRLF，已转成 UTF-8 副本 |

关键证据：

- [SerialSR 官方帮助页](.autoshop_unpack/chm_h530/T6195109454133.html)
- [H5U 软元件/M8013 页](.autoshop_unpack/chm_h530/T7014213968017.html)
- [H5U 错误码页](.autoshop_unpack/chm_h530/T3078669014267.html)
- [CRC 指令帮助页](.autoshop_unpack/chm/指令详细说明/通讯指令/效验/CRC校验码计算指令.htm)
- [MAIN 解码副本](autoshop_MAIN.txt)

## 2. 目标机型

工程设备列表文件 `EthPLCList.ini` 明确写着 `DeviceType_Str=H5U`，且程序使用了 H5U 专用指令 `SerialSR`。

因此：

- 这不是三菱 FX 程序；
- 也不是 H1U/H2U 的 `RS` 指令程序；
- 当前样本目标为 **汇川 H5U + AutoShop 4.12**。

## 3. 主程序还原

```text
LD       M8013
MOV      H401 D100
MOV      H400 D101
MOV      H100 D102
CRC      D100 K6 D103
LD       M8013
SerialSR K0 D100 K8 D108 K7 K1000 M1 D0 D1 D2
```

`INT_001` 和 `SBR_001` 只有 15 行网络注释，没有实际逻辑。

## 4. 指令含义

| 指令/元件 | 含义 |
|---|---|
| `M8013` | H5U 的 1 秒时钟脉冲 |
| `MOV H401 D100` | 16 位十六进制常数传送到数据寄存器 |
| `CRC D100 K6 D103` | 对 `D100` 起 6 个字节计算 CRC，结果放 `D103` |
| `SerialSR` | 串口自由协议发送并接收，上升沿触发，跨扫描执行 |
| `M1` | 完成标志 `Done` |
| `D0` | 运行状态 `Status` |
| `D1` | 已发送字节数 `Sent` |
| `D2` | 已接收字节数 `Received` |

`SerialSR` 操作数对应：

| 操作数 | 样本值 | 含义 |
|---|---|---|
| S1 | `K0` | 端口 0 |
| S2 | `D100` | 发送缓冲区 |
| S3 | `K8` | 发送 8 字节 |
| S4 | `D108` | 接收缓冲区 |
| S5 | `K7` | 接收 7 字节 |
| S6 | `K1000` | 超时 1000 ms |
| D1 | `M1` | 完成标志 |
| D2 | `D0` | 状态机 |
| D3 | `D1` | 已发送字节数 |
| D4 | `D2` | 已接收字节数 |

## 5. 报文还原

H5U 发送缓冲区按低字节在前组织：

```text
D100 = H0401 -> 01 04
D101 = H0400 -> 00 04
D102 = H0100 -> 00 01
CRC            -> 70 0B
```

完整发送帧：

```text
01 04 00 04 00 01 70 0B
```

含义：

```text
站号 01
功能码 04（读输入寄存器）
起始地址 0004H
数量 1
CRC 70 0B
```

接收 7 字节的合理格式：

```text
站号 + 功能码 + 字节数 + 2 字节数据 + 2 字节 CRC
```

所以这段程序实际是：**每秒通过 COM0 自由协议，向 1 号从站读 1 个输入寄存器（地址 4），结果存到 D108。**

## 6. 对板载 PLC 的影响

如果只做触点、线圈、串并联和 TON，这份程序无法运行。至少还需要：

1. `D` 数据寄存器；
2. `MOV`；
3. `CRC`；
4. `M8013` 1 秒时钟；
5. `SerialSR` 任务层；
6. 串口配置：COM0 的波特率、数据位、校验、停止位、自由协议模式。

其中 `SerialSR` 不能在 20 ms 扫描线程里同步等待，否则一次 1000 ms 超时会阻塞整个 PLC。正确做法是：

- 扫描线程只触发任务；
- 独立串口线程执行发送/接收/超时；
- 扫描线程读取 `Done/Status/Sent/Received`；
- 同一端口同一时间只允许一个串口任务；
- 端口冲突、短帧、异常帧都要有明确状态。

## 7. 结论

1. 本地 AutoShop 已成功解包到“可读帮助 + 可读工程导出”的程度。
2. `.hcp` 被运行中的 AutoShop 锁定，不适合作为交换格式；以 `Export/*.txt` 的 H5U IL 为准。
3. 该样本把兼容目标从“三菱 FX / H1U-H2U”修正为“**H5U 优先**”。
4. 这份样本可作为一个很好的阶段 4 验收用例：能拼出 `01 04 00 04 00 01 70 0B`，并能异步收发 7 字节，就说明核心链路打通。
