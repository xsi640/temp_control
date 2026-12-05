# temp_control

六路温控系统：6 路 NTC 热敏电阻测温 + 6 路 SSR 开关加热 + 旋转编码器设定 + OLED 显示。
可用于爬柜、孵化箱、恒温箱等需要多点独立控温的场景。

## 功能

- 6 路 NTC 独立测温，每路可设独立目标温度，带回差开关控制与软件超温 / 低温保护
- 旋转编码器在线调节「各通道设定温度」与「回差」，长按进入编辑、短按逐路切换、再长按保存返回
- 0.96"/1.3" OLED 实时显示各通道温度与加热状态（SSD1306 / SH1106 可选）
- 无操作 1 分钟自动息屏，操作即唤醒；编辑中 10 秒无操作自动退出
- 6 路设定值与回差保存在 EEPROM，掉电不丢失
- 串口每秒输出一行状态，便于联调

## 文档

| 文档 | 内容 |
| ---- | ---- |
| [物料清单](docs/bom/README.md) | 完整 BOM、选型建议与清单截图 |
| [烧录指南](docs/flashing/README.md) | USB-TTL 接线、Arduino IDE / arduino-cli、常见烧录错误 |
| [调试指南](docs/debugging/README.md) | 上电顺序、NTC 校验表、串口日志、故障排查 |
| [OLED 操作说明](docs/oled/README.md) | 界面说明、状态机与各状态截图 |
| [洞洞板焊接图](docs/wiring/README.md) | 10×15cm 洞洞板布局、两页焊接图与逐条接线表 |

## 目录结构

```text
temp_control/                       仓库根目录
├── README.md
├── .gitignore
├── docs/
│   ├── bom/
│   │   ├── README.md               物料清单说明
│   │   ├── bom-list.svg            BOM 矢量图
│   │   ├── bom-list.png            BOM 截图
│   │   └── generate.py             BOM 生成脚本
│   ├── flashing/
│   │   └── README.md               烧录指南
│   ├── debugging/
│   │   └── README.md               调试指南
│   ├── wiring/
│   │   ├── wiring-diagram.svg      六路温控接线图
│   │   ├── pro-mini-pin-map.svg    Pro Mini 引脚位置图
│   │   ├── perfboard-layout.svg    洞洞板焊接图（矢量）
│   │   ├── perfboard-layout.png    洞洞板焊接图（截图）
│   │   ├── perfboard.py            洞洞板图生成脚本
│   │   ├── README.md               洞洞板焊接说明
│   │   └── generate.py             接线图生成脚本
│   └── oled/
│       ├── README.md               OLED 操作说明
│       ├── screen-*.png            各状态界面截图
│       └── render.py               界面图生成脚本
└── firmware/
    └── temp_control/               Arduino sketch 目录
        └── temp_control.ino        主程序
```

Arduino 要求 sketch 目录名与 `.ino` 文件名一致，因此必须打开
`firmware/temp_control/`，而不是仓库根目录。

编译目标为 **Arduino Pro Mini（5V / 16MHz）**，依赖库 `U8g2`。
OLED 默认按 SSD1306 编译；如果模块是 SH1106，把 `temp_control.ino` 顶部的
`OLED_USE_SH1106` 改为 `1` 后重新烧录，接线和界面不变。少数模块的 I2C 地址是
`0x3D`，此时再把 `OLED_I2C_ADDR` 改为 `0x3D`。

## 物料清单

![六路温控系统物料清单](docs/bom/bom-list.png)

清单按 **6 路 NTC + 6 路 SSR** 配置，包含主控、OLED、编码器、探头、上拉电阻、
去耦 / 储能电容、SSR、5V 电源、USB-TTL、保险丝和接线辅料。完整规格、选型计算和安全件说明见
[docs/bom/README.md](docs/bom/README.md)。

核心配置：

| 类别 | 物料 | 数量 |
| ---- | ---- | ---: |
| 主控 | Arduino Pro Mini（ATmega328P，5V/16MHz） | 1 |
| 显示 | OLED 128×64 I2C，SSD1306 或 SH1106（0x3C） | 1 |
| 输入 | EC11 旋转编码器（带按键） | 1 |
| 传感 | NTC 10kΩ B3950 防水探头 + 10kΩ 1% 上拉电阻 | 6 + 6 |
| 去耦 / 储能 | 100nF 陶瓷 ×11、470–1000µF 电解 ×1、10nF 陶瓷 ×2 | 1 套 |
| 执行 | SSR（DC 3–32V 输入，AC 输出） | 6 |
| 电源 / 烧录 | 5V/1A 电源、5V USB-TTL | 各 1 |

## 烧录

Pro Mini 没有 USB 接口，需要 **5V USB-TTL** 通过 FTDI 6P 排针烧录。
烧录时先断开 220V，只给主板接 5V。

使用 Arduino IDE 2.x：安装 **Arduino AVR Boards** 和 **U8g2 by oliver**，
开发板选择 **Arduino Pro or Pro Mini → ATmega328P (5V, 16 MHz)**，选择 COM 口后上传。

使用 `arduino-cli`：

```bash
arduino-cli core install arduino:avr
arduino-cli lib install U8g2
arduino-cli compile --fqbn arduino:avr:pro:cpu=16MHzatmega328 -u -p COM3 firmware/temp_control
```

把 `COM3` 换成实际端口。完整的 USB-TTL 接线、自动/手动复位、
avrdude 直烧和常见错误处理见 [烧录指南](docs/flashing/README.md)。

## 接线

控制器为 **Arduino Pro Mini（ATmega328P，5V/16MHz）**，NTC 采用上拉接法：
`VCC → 10kΩ → ADC 引脚 → NTC → GND`。

| 通道 | NTC 模拟输入 | SSR 控制 | AVR 端口 |
| ---- | ------------ | -------- | -------- |
| 通道 1 | A0 | D5 | PC0 / PD5 |
| 通道 2 | A1 | D6 | PC1 / PD6 |
| 通道 3 | A2 | D7 | PC2 / PD7 |
| 通道 4 | A3 | D8 | PC3 / PB0 |
| 通道 5 | A6 | D9 | ADC6 / PB1 |
| 通道 6 | A7 | D10 | ADC7 / PB2 |

其余外设：

| 外设 | 引脚 | 说明 |
| ---- | ---- | ---- |
| 编码器 A 相 | D2 (INT0) | 内部上拉，另一端接 GND |
| 编码器 B 相 | D3 (INT1) | 内部上拉，另一端接 GND |
| 编码器按键 | D4 | 内部上拉，另一脚接 GND |
| OLED SDA | A4 | I2C 数据 |
| OLED SCL | A5 | I2C 时钟 |
| OLED 地址 | 0x3C / 0x3D | SSD1306 / SH1106 128×64；由 `OLED_I2C_ADDR` 选择 |

SSR 高电平导通，上电时所有 SSR 引脚先置低，避免误加热。
**通道 5 / 6 使用 A6 / A7（ADC6 / ADC7），这两个脚只能做模拟输入，不能当数字口使用。**
因此它们无法用内部上拉做悬空检测，断路/悬空靠 10 kΩ 上拉 + 阻值上限识别，**上拉必装**。

### 接线图

![六路温控接线图](docs/wiring/wiring-diagram.svg)

![Arduino Pro Mini 引脚位置图](docs/wiring/pro-mini-pin-map.svg)

两张图由 `docs/wiring/generate.py` 生成，零依赖，改完参数重跑即可：

```bash
python3 docs/wiring/generate.py
```

### 接线要点

- NTC 与 10kΩ 上拉电阻串联分压，中点接 `A0 / A1 / A2 / A3 / A6 / A7`，NTC 另一端接 GND。
- SSR 输入正极接 `D5`–`D10`，输入负极接 GND。
- 编码器 A/B/SW 接 `D2 / D3 / D4`，公共脚（COM）接 GND。
- OLED：`SDA→A4`、`SCL→A5`、`VCC→5V`、`GND→GND`。
- OLED 控制器默认是 SSD1306；SH1106 模块需在固件顶部把 `OLED_USE_SH1106` 置 `1` 后重烧。
  地址不是 `0x3C` 时再改 `OLED_I2C_ADDR`。
- 每路 ADC 节点（`A0`–`A3`、`A6`、`A7`）对 GND 加 **100nF** 陶瓷电容，与 10kΩ 上拉组成低通滤波。
- 5V 入口并 **470–1000µF** 电解 + **100nF** 陶瓷，吸收 6 路 SSR 同时通断的冲击；Pro Mini / OLED 的 `VCC` 各加 100nF，`AREF` 加 100nF。
- 编码器 A / B 对 GND 各加 **10nF**，消抖抗扰；不要用 100nF，否则快转会丢步。
- `D5`–`D10` 各加 **10k 下拉**到 GND，确保复位、烧录、上电瞬间 SSR 不会误导通。
- NTC 长线或强电干扰场景，在板端加 **1kΩ 串联 + 100nF 到 GND** 做 RC 滤波。
- SSR 输出侧串在 220V 加热器回路中，强电与弱电分区走线。
- Pro Mini 无 USB 口，需用 FTDI 或 ISP 烧录；外部供电可接 `RAW`（7–12V），也可用稳压 5V 直接接 `VCC`，两者不要同时接。
- 单 I/O 最大 20mA，6 路 SSR 输入电流需分别核算，超限加三极管 / MOS 管驱动。

## 操作说明

上电即进入运行界面，只显示回差、加热路数与 6 路实测温度，目标温度默认隐藏。
长按进入编辑界面后切换为只显示 6 路目标温度，不再显示实测温度。

| 操作 | 效果 |
| ---- | ---- |
| 旋转 | 编辑模式下调节当前项；运行界面下无效 |
| 短按 | 运行界面只唤醒屏幕；编辑中切换下一项（SET1→…→SET6→HY→SET1） |
| 长按 ≥0.8 秒 | 运行界面进入编辑模式；编辑界面保存并返回运行界面 |
| 1 分钟无操作 | 息屏（控制继续运行） |
| 任意操作 | 唤醒屏幕 |

编辑界面中当前通道的目标温度会反色高亮；编辑回差时顶部 `HY` 反色高亮。
界面预览与细节见下方 OLED 文档。

6 路设定值与回差在**退出编辑模式时**立即写入 EEPROM（编辑中长按保存退出，或超时 10 秒自动退出），
一次编辑会话只擦写一次；掉电重启自动恢复。

每路上电默认值由 `DEFAULT_TARGET_TEMPS[]` 指定；EEPROM 中有有效配置时以 EEPROM 为准。
运行中也可以在 `setup()` / `loop()` 里直接调用：

```cpp
setChannelTarget(0, 30.0f, true);  // 通道 1 设为 30.0℃，立即写 EEPROM
float t = getChannelTarget(0);     // 读取通道 1 的目标温度
```

第三个参数为 `false` 时只改内存，等下一次退出编辑模式再落盘，适合 `loop()` 中频繁更新。
如果之前已保存过配置，修改 `DEFAULT_TARGET_TEMPS[]` 不会覆盖 EEPROM；需要擦除 EEPROM
或提升 `CFG_VERSION` 后重新烧录。

![OLED 运行界面](docs/oled/screen-run-heat.png)

完整的界面说明、各状态截图与状态机见 [docs/oled/README.md](docs/oled/README.md)。

## 关键参数

均在 `temp_control.ino` 顶部配置区调整：

| 参数 | 值 | 说明 |
| ---- | -- | ---- |
| `R_REF` | 10 kΩ | 上拉电阻 |
| `R_NTC` / `T25` | 10 kΩ / 25 ℃ | NTC 标称值 |
| `B_VALUE` | 3950 | NTC B 值 |
| `R_NTC_MIN` / `R_NTC_MAX` | 50 Ω / 200 kΩ | 判短路 / 断路（换 100k 探头时须同步改） |
| `TARGET_MIN` / `TARGET_MAX` | 10 / 40 ℃ | 设定温度可调范围 |
| `HYST_MIN` / `HYST_MAX` | 0.2 / 5 ℃ | 回差可调范围 |
| `DEFAULT_TARGET_TEMPS` | `{28,28,28,28,28,28}` ℃ | 上电默认的 6 路设定温度 |
| `DEFAULT_HYST` | 0.8 ℃ | 上电默认回差 |
| `TEMP_MAX_LIMIT` | 45 ℃ | 超温保护上限 |
| `TEMP_MIN_LIMIT` | -20 ℃ | 低温保护下限 |
| `NTC_INVERTED` | 0 | NTC 与上拉位置接反时置 1 |
| `DEBUG_SENSOR` | 0 | 置 1 时串口额外输出原始 ADC（排查用） |
| `FILTER_SAMPLES` | 8 | 滑动平均窗口 |
| `ADC_SAMPLES` | 7 | 单次测温 ADC 采样次数；排序后去掉最大/最小各 1 个 |
| `FAULT_CONFIRM_CYCLES` | 3 | 连续异常多少个控制周期后判故障 |
| `SEED_SAMPLES` | 5 | 启动播种的独立读数次数（取中位数） |
| `STARTUP_SETTLE_MS` | 500 | 上电后等待电源/ADC 稳定的时间 |
| `CONTROL_INTERVAL_MS` | 1000 | 测温/控制周期 |
| `SCREEN_SLEEP_MS` | 60000 | 息屏时间（1 分钟） |
| `EDIT_TIMEOUT_MS` | 10000 | 编辑超时退出 |
| `CFG_ADDR` | 0 | 设定值在 EEPROM 中的起始地址 |

## 保护机制

- **每路完全独立**：各自采样、判定与控制，一路故障只关那一路，不连带其它通道
- ADC 去极值平均：每次采样 7 点，排序后去掉最大/最小各 1 点，抑制单次尖峰
- 异常读数立即关断该路加热并重读一次；连续 3 个控制周期仍异常才标记故障，
  OLED 顶部汇总为 `ERRn`、故障格显示 `--`，串口仍保留具体 `ERR` 方便排查
- A0–A3 引脚悬空检测：没接探头/上拉时判 `ERR`，不再把悬空引脚的中间电压当成温度
- NTC 阻值超出 50 Ω–200 kΩ 判为短路/断路；悬空节点被 ADC 采样拉到 1005 左右也能识别
- 通道 5 / 6 接在 A6 / A7，这两个脚只能做模拟输入（无内部上拉），无法做上面那个悬空检测，
  断路/悬空靠 `R_NTC_MAX` 识别——**前提是对应 10 kΩ 上拉已安装，属必装件**
- NTC 断线 / 短路 / 阻值异常 / 非有限数统一返回 `NAN`，并强制关闭对应通道加热
- 8 点滑动平均滤波，异常读数不写入缓冲区
- 上电先等待 500ms 让 5V 与 ADC 稳定，并丢弃首次转换，期间 SSR 保持关闭
- 启动（及故障恢复）时连续多次读数取中位数填满缓冲区，避免首个偏掉的读数被放大成 8 秒偏差
- 每路独立目标温度 + 全局回差控制，避免 SSR 在目标温度附近频繁通断
- 读数超出 -20–45 ℃ 范围会立即关断加热；连续 3 个周期仍越界才标记故障
- 息屏只由按键 / 旋转打断：故障不会唤醒屏幕，也不会延长亮屏时间
- 6 路设定值与回差保存在 EEPROM，掉电不丢失；校验失败时回退默认值

> 这些是软件保护，不能替代独立硬件保护。长期无人值守时，建议外加机械温控器、
> 热熔断器或独立超温保护器，并确保 220V 侧有保险丝、接地和可靠绝缘。

## 串口

波特率 `9600`，每秒输出一行：

```text
SET L1=32.0 L2=30.0 L3=32.0 L4=32.0 L5=32.0 L6=32.0 HY 0.8 HEAT 2 | L1 31.4 H | L2 30.9 H | L3 32.1 - | L4 ERR | L5 31.8 - | L6 32.0 -
```

`H` 表示该路正在加热，`-` 表示关闭，`ERR` 表示连续 3 个周期读数无效且已强制关断。
字段含义和日志排查见 [调试指南](docs/debugging/README.md)。

## 快速排查

- 六路全部故障（OLED 顶部 `ERR 6`、串口多路 `ERR`）：优先查 5V、GND 共地和 NTC 公共地。
- 单路故障：查该路 NTC、上拉电阻和 ADC 引脚；通道 5 / 6 重点查 A6 / A7。
- 该加热不加热：先确认温度低于该路 `SETn - HY`，再查 SSR 输入极性和 D5–D10 电压。
- 一直加热：立即断开 220V，查 SSR 是否击穿或输出侧短路。
- OLED 黑屏：先操作唤醒，再查 5V、A4/A5 和地址（通常 `0x3C`）；SH1106 模块还要确认
  `OLED_USE_SH1106` 已置 `1`，地址不是 `0x3C` 时确认 `OLED_I2C_ADDR`。
- 设定值不保存：确认编辑后已长按保存退出，或等待超时自动退出。

完整步骤见 [调试指南](docs/debugging/README.md)。
