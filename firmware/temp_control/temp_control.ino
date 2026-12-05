/*
六路温控系统 - 主控代码（上拉电阻接法 + 旋转编码器 + OLED，可用于爬柜等场景）

功能概述：
  通过 6 路 NTC 热敏电阻采集各通道温度，经 ADC 多次采样、滑动平均滤波后，
  与各通道自己的设定温度比较，采用带回差的开关控制驱动 SSR 加热。
  旋转编码器可在线调节每一路的设定温度与全局回差，OLED 实时显示各通道温度与加热状态，
  无操作时自动息屏，任意按键或旋转即唤醒。

【接线方式：上拉电阻】
  VCC ── 10kΩ 上拉电阻 ──┬── ADC 引脚
                          │
                         NTC
                          │
                         GND
  温度↑ → NTC阻值↓ → ADC引脚电压↓ → ADC值下降
  NTC 阻值公式：R_NTC = R_上拉 × ADC / (1023 - ADC)

引脚分配（Arduino Pro Mini 5V/16MHz）：
  NTC   ：通道1 A0 / 通道2 A1 / 通道3 A2 / 通道4 A3 / 通道5 A6 / 通道6 A7
          （A6、A7 仅作模拟输入）
  SSR   ：通道1 D5 / 通道2 D6 / 通道3 D7 / 通道4 D8 / 通道5 D9 / 通道6 D10
          （高电平导通）
  编码器：A 相 D2 / B 相 D3 / 按键 D4（按键另一端接 GND，使用内部上拉）
  OLED  ：I2C，SDA = A4 / SCL = A5，地址通常 0x3C（SSD1306 或 SH1106，按模块选择）

依赖库：U8g2（Arduino 库管理器搜索 "U8g2" by oliver）

安全机制：
  1. ADC 去极值平均            —— 剔除单点尖峰，抑制随机干扰
  2. NTC 电阻/温度合理性校验    —— 识别断线、短路、干扰
  3. 异常重读 + 连续确认        —— 偶发噪声不误报，连续异常才判故障
  4. 滑动平均滤波              —— 平滑温度曲线，防误动作
  5. 启动预热 + 中位数播种      —— 上电先稳定，再用多次读数的中位数填满缓冲
  6. 回差控制                  —— 防止 SSR 在目标温度附近频繁抖动
  7. 超温/低温软件保护          —— 温度越界立即强制关闭加热
  8. NAN 统一处理              —— 任何异常读数均视为不安全，直接关断
  9. 分路设定值掉电保存        —— 6 路设定值存于 EEPROM，带魔数/版本/CRC8 校验
 10. 按内容刷新屏幕            —— 显示内容未变时不重绘，减少 I2C 流量
*/

#include <math.h>
#include <EEPROM.h>
#include <U8g2lib.h>
#include "ui.h"

// ====================== 基础参数 ======================

#define LAYER_COUNT     6     // 温控通道数
#if UI_CHANNELS != LAYER_COUNT
#error "UI_CHANNELS must match LAYER_COUNT"
#endif
#define FILTER_SAMPLES  8     // 滑动平均滤波窗口长度（每通道独立缓冲）
#define ADC_SAMPLES     7     // 每次测温的 ADC 过采样次数：排序后丢掉最大/最小各 1 个
#if ADC_SAMPLES < 3
#error "ADC_SAMPLES must be >= 3"
#endif
#define SEED_SAMPLES    5     // 播种滤波窗口时的独立读数次数（取中位数）
#define FAULT_CONFIRM_CYCLES 3 // 连续多少个控制周期异常才判故障（异常当周期仍立即关断）

#define R_REF      10000.0    // 上拉电阻阻值（Ω），接在 VCC 与 ADC 引脚之间
#define R_NTC      10000.0    // NTC 在 25℃ 时的标称阻值（Ω）
#define T25        25.0       // NTC 标称温度（℃）
#define B_VALUE    3950.0     // NTC 的 B 值（K）
#define ADC_MAX    1023.0     // 10 位 ADC 满量程值
#define R_NTC_MIN  50.0       // NTC 电阻下限（Ω），低于视为短路/异常
#define R_NTC_MAX  200000.0   // NTC 电阻上限（Ω）：10k B3950 在 -20℃ 才 105k，
                              // 再高只能是断路/悬空（换 100k 探头时须同步修改）

// 分压方向。默认 0：VCC → 10k 上拉 → ADC 节点 → NTC → GND。
// 若接成了镜像（VCC → NTC → ADC 节点 → 10k → GND），升温时读数反而下降，
// 此时置 1 即可修正公式，不必拆焊。判断方法：手指捏热探头，温度显示变小。
#define NTC_INVERTED  0

// 1 = 串口额外输出每路原始 ADC / 引脚电压 / 反算出的 NTC 阻值（排查用，平时保持 0）
#define DEBUG_SENSOR  0

// OLED 控制器：0 = SSD1306（默认），1 = SH1106。
// 两者外观和接线相同，但初始化指令不同；型号选错会黑屏、花屏或只显示部分内容。
// 常见对应关系：0.96" 多为 SSD1306，1.3" 多为 SH1106，最终以模块丝印/卖家型号为准。
#ifndef OLED_USE_SH1106
#define OLED_USE_SH1106 0
#endif

// OLED I2C 7 位地址。绝大多数模块是 0x3C，少数是 0x3D；不确定时先用 I2C 扫描确认。
#ifndef OLED_I2C_ADDR
#define OLED_I2C_ADDR 0x3C
#endif

// 悬空检测：临时打开引脚内部上拉再读一次 ADC。真实分压里外部 10k 上拉与内部
// 上拉（20–50k）并联，即使探头到 -20℃（约 100k）节点也只到 4.7V 左右；
// 而引脚上什么都没接时会被直接拉到 VCC（≥1010）。阈值取 1000 既不会把低温
// 探头误判成断路，又能识别完全悬空的引脚。
// 注意：A6 / A7 只能做模拟输入、没有内部上拉，无法这样检测；
// 通道 5 / 6 的断路/悬空只能靠 R_NTC_MAX 与硬件 10k 上拉识别（上拉必须装齐）。
#define FLOAT_TEST_ADC        1000
#define FLOAT_TEST_SETTLE_MS   20

#define TEMP_MAX_LIMIT  45.0  // 软件超温保护上限（℃）
#define TEMP_MIN_LIMIT  (-20.0) // 软件低温保护下限（℃），须低于预期最低环境温度

#define TARGET_MIN      10.0  // 设定温度可调下限（℃）
#define TARGET_MAX      40.0  // 设定温度可调上限（℃）
#define TARGET_STEP     0.1   // 设定温度调节步进（℃）
#define HYST_MIN        0.2   // 回差可调下限（℃）
#define HYST_MAX        5.0   // 回差可调上限（℃）
#define HYST_STEP       0.1   // 回差调节步进（℃）

#define DEFAULT_HYST    0.8   // 上电默认回差（℃）

// 每一路上电默认设定温度（℃）。EEPROM 中没有有效配置时使用这些值。
// 也可以通过 setChannelTarget(layer, tempC, true) 在代码里动态修改。
static const float DEFAULT_TARGET_TEMPS[LAYER_COUNT] = {
  28.0f,  // 通道 1
  28.0f,  // 通道 2
  28.0f,  // 通道 3
  28.0f,  // 通道 4
  28.0f,  // 通道 5
  28.0f,  // 通道 6
};

// ====================== 引脚定义 ======================

// NTC 模拟输入：通道1→A0，通道2→A1，通道3→A2，通道4→A3，通道5→A6，通道6→A7
const uint8_t NTC_PINS[LAYER_COUNT] = {A0, A1, A2, A3, A6, A7};

// SSR 控制：通道1→D5 … 通道5→D9，通道6→D10（高电平导通）
const uint8_t SSR_PINS[LAYER_COUNT] = {5, 6, 7, 8, 9, 10};

#define ENC_A_PIN    2   // 编码器 A 相（INT0）
#define ENC_B_PIN    3   // 编码器 B 相（INT1）
#define ENC_BTN_PIN  4   // 编码器按键（内部上拉，按下为低）
#if ENC_BTN_PIN != 4
#error "PCINT button handler below assumes D4 = PD4 = PCINT20"
#endif

// ====================== 时间参数 ======================

#define CONTROL_INTERVAL_MS  1000UL  // 测温 + 控制周期
#define STARTUP_SETTLE_MS     500UL  // 上电后等待电源/ADC/分压点稳定的时间
#define SCREEN_SLEEP_MS     60000UL  // 无操作息屏时间
#define EDIT_TIMEOUT_MS     10000UL  // 编辑模式无操作退回时间
#define LONG_PRESS_MS         800UL  // 长按判定
#define BTN_DEBOUNCE_MS        15UL  // 按键消抖（引脚中断内使用）
#define ENC_COUNTS_PER_STEP     4    // 编码器每档对应的正交计数

// ====================== 全局状态 ======================

static float   filterBuf[LAYER_COUNT][FILTER_SAMPLES];
static uint8_t filterIdx[LAYER_COUNT];
static bool    filterSeeded[LAYER_COUNT];

static float layerTemp[LAYER_COUNT];
static bool  layerValid[LAYER_COUNT];
static bool  ssrOn[LAYER_COUNT];
static uint8_t faultStreak[LAYER_COUNT];   // 连续异常周期数，用于屏蔽偶发干扰

static float   targetTemps[LAYER_COUNT];
static float   hysteresis = DEFAULT_HYST;
static uint8_t heatCount  = 0;
static uint8_t faultCount = 0;

// 编码器（中断内更新）
static volatile int32_t encRaw  = 0;
static volatile uint8_t encPrev = 0;
static int32_t encLastRaw   = 0;
static int32_t encRemainder = 0;

// 按键状态。D4 没有外部中断，使用 PCINT2（PD4 / PCINT20）捕获边沿，
// 这样即使主循环被测温或串口输出阻塞，短按也不会整个丢失。
static volatile bool     btnIsrStable     = false;
static volatile uint32_t btnIsrChangedAt  = 0;
static volatile uint32_t btnIsrPressedAt  = 0;
static volatile bool     btnIsrLongFired  = false;
static volatile uint8_t  btnShortPending  = 0;
static volatile uint8_t  btnLongPending   = 0;
static bool              btnHeld          = false;

// 界面状态
static UiMode   uiMode = UI_RUN;
static bool     displayOn = true;
static uint8_t  editChannel = 0;   // 当前编辑/显示设定值的通道

// 上次绘制的内容快照。新一帧文本与之完全相同时跳过整屏刷新。
struct DisplaySnapshot {
  uint8_t mode;
  uint8_t editChannel;
  int16_t targetC10[LAYER_COUNT];
  int16_t hystC10;
  int16_t layerC10[LAYER_COUNT];
  uint8_t flags[LAYER_COUNT];   // bit0 = 该通道读数有效，bit1 = 正在加热
};
#define DISPLAY_INVALID (-32768)
static DisplaySnapshot shownSnapshot;
static bool shownValid = false;   // false = 需要强制重绘（唤醒后/首帧）
static uint32_t lastActivity = 0;
static uint32_t lastEditAt = 0;
static uint32_t lastControlAt = 0;

// OLED：128x64，硬件 I2C，页缓冲模式（省 RAM）。
// SSD1306 与 SH1106 二选一，切换顶部的 OLED_USE_SH1106 即可，界面代码无需改动。
#if OLED_USE_SH1106
U8G2_SH1106_128X64_NONAME_1_HW_I2C oled(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);
#else
U8G2_SSD1306_128X64_NONAME_1_HW_I2C oled(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);
#endif

// ====================== 设定值持久化（EEPROM） ======================

#define CFG_ADDR      0
#define CFG_MAGIC     0x5443   // 'TC'
#define CFG_VERSION   2

// 落盘格式：魔数 + 版本 + CRC8，任一不符即视为无效数据，回退默认值。
// 温度以 0.1℃ 为单位的整数存储，避免浮点表示差异导致读回值抖动。
struct PersistConfig {
  uint16_t magic;
  uint8_t  version;
  int16_t  targetC10[LAYER_COUNT];   // 每路设定温度 x 10
  int16_t  hystC10;     // 回差 x 10
  uint8_t  crc;         // 前面各字节的 CRC8
};

static bool     configDirty   = false;   // 有未落盘改动，退出编辑模式时写入

static uint8_t crc8(const uint8_t *data, size_t len) {
  uint8_t crc = 0x00;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (uint8_t b = 0; b < 8; b++) {
      crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
    }
  }
  return crc;
}

// 从 EEPROM 读取设定值。数据无效或超出可调范围时返回 false。
static bool loadConfig() {
  PersistConfig cfg;
  EEPROM.get(CFG_ADDR, cfg);

  if (cfg.magic != CFG_MAGIC || cfg.version != CFG_VERSION) return false;
  if (crc8((const uint8_t *)&cfg, offsetof(PersistConfig, crc)) != cfg.crc) return false;

  float targets[LAYER_COUNT];
  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    float t = cfg.targetC10[i] / 10.0f;
    if (t < TARGET_MIN || t > TARGET_MAX) return false;
    targets[i] = t;
  }

  float h = cfg.hystC10 / 10.0f;
  if (h < HYST_MIN || h > HYST_MAX) return false;

  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    targetTemps[i] = targets[i];
  }
  hysteresis = h;
  return true;
}

// 6 路设定值和回差写入 EEPROM。UI 编辑只在退出时调用，避免频繁擦写缩短寿命。
static void saveConfig() {
  PersistConfig cfg = {};
  cfg.magic     = CFG_MAGIC;
  cfg.version   = CFG_VERSION;
  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    cfg.targetC10[i] = (int16_t)lroundf(targetTemps[i] * 10.0f);
  }
  cfg.hystC10   = (int16_t)lroundf(hysteresis * 10.0f);
  cfg.crc       = crc8((const uint8_t *)&cfg, offsetof(PersistConfig, crc));

  EEPROM.put(CFG_ADDR, cfg);
  configDirty = false;
}

// 有改动才写入。退出编辑模式时调用，一次编辑只擦写一次 EEPROM。
static void flushConfig() {
  if (configDirty) {
    saveConfig();
  }
}

/*
 * 代码控制接口：设置指定通道的设定温度（℃）。
 *   layer      0..LAYER_COUNT-1，对应通道 1..6
 *   tempC      超出 TARGET_MIN..TARGET_MAX 时自动夹到边界
 *   persistNow true = 立即写 EEPROM；false = 等下一次 flushConfig()
 * 返回 false 表示通道号无效或温度不是有限数。
 */
static bool setChannelTarget(uint8_t layer, float tempC, bool persistNow = false) {
  if (layer >= LAYER_COUNT || !isfinite(tempC)) return false;

  if (tempC < TARGET_MIN) tempC = TARGET_MIN;
  if (tempC > TARGET_MAX) tempC = TARGET_MAX;
  tempC = roundf(tempC * 10.0f) / 10.0f;

  if (tempC == targetTemps[layer]) return true;
  targetTemps[layer] = tempC;
  configDirty = true;

  if (persistNow) {
    saveConfig();
  }
  return true;
}

static float getChannelTarget(uint8_t layer) {
  return (layer < LAYER_COUNT) ? targetTemps[layer] : NAN;
}

// ====================== ADC 稳定读取 ======================

/*
 * 连续采样 ADC_SAMPLES 次，排序后去掉最小值和最大值各 1 个，再对中间样本求平均。
 * 2ms 间隔让采样点落在不同的电源/开关噪声相位上；去极值可挡住单次静电、
 * SSR 通断或射频尖峰，避免一个坏点把整次测温判成故障。
 */
static int readAdcStable(uint8_t pin) {
  int samples[ADC_SAMPLES];
  for (uint8_t i = 0; i < ADC_SAMPLES; i++) {
    samples[i] = analogRead(pin);
    delay(2);
  }

  // 插入排序（样本数很小，直接排在栈上，不引入额外库）
  for (uint8_t i = 1; i < ADC_SAMPLES; i++) {
    int key = samples[i];
    int8_t j = (int8_t)(i - 1);
    while (j >= 0 && samples[j] > key) {
      samples[j + 1] = samples[j];
      j--;
    }
    samples[j + 1] = key;
  }

  long sum = 0;
  for (uint8_t i = 1; i < ADC_SAMPLES - 1; i++) {
    sum += samples[i];
  }
  return (int)((sum + (ADC_SAMPLES - 2) / 2) / (ADC_SAMPLES - 2));
}

// ====================== NTC 测温（上拉接法） ======================

/*
 * 引脚悬空检测：把引脚临时切成「输入 + 内部上拉」再读一次 ADC。
 * 真实分压里内部上拉（20–50k）与外部上拉并联，只能把节点稍稍抬高：即使是
 * 45℃ 的 4.6k 探头也读不到 610；而引脚上没有外部电路时会被直接拉到 VCC，
 * 读数 >1000。这样就能把「探头/上拉没接上」和「温度真的偏低」区分开，
 * 避免把悬空引脚的中间电压当成一个看着合理的温度去控制加热。
 * 返回 true = 该引脚悬空（或仅有电容）。
 */
static bool pinFloating(uint8_t pin) {
  if (pin >= A6) return false;     // A6/A7 无数字输入，测不了

  pinMode(pin, INPUT_PULLUP);
  delay(FLOAT_TEST_SETTLE_MS);     // 等内部上拉把节点（含 100nF）充上去
  int adc = analogRead(pin);
  pinMode(pin, INPUT);             // 撤销上拉，恢复模拟输入
  delay(2);                        // 等 100nF 上的电压退回去再读正常值

  return adc > FLOAT_TEST_ADC;
}

/*
 * 读取 NTC 温度（℃）。
 *   V_adc = VCC × R_NTC / (R_上拉 + R_NTC)
 *   → R_NTC = R_上拉 × ADC / (1023 - ADC)
 * 异常（断线/短路/超范围/非有限数）返回 NAN。
 */
static float readNtcTemp(uint8_t pin) {
  int adcValue = readAdcStable(pin);

  // ADC 接近 0 或接近满量程都说明分压异常：断路、短路或上拉缺失
  if (adcValue < 5 || adcValue > 1018) {
    return NAN;
  }

  float ntcResistance;
#if NTC_INVERTED
  // 镜像接法：V_adc = VCC × R_REF / (R_ntc + R_REF) → R_ntc = R_REF × (满量程 - ADC) / ADC
  ntcResistance = R_REF * (ADC_MAX - (float)adcValue) / (float)adcValue;
#else
  ntcResistance = R_REF * (float)adcValue / (ADC_MAX - (float)adcValue);
#endif

  if (!isfinite(ntcResistance) || ntcResistance < R_NTC_MIN ||
      ntcResistance > R_NTC_MAX) {
    return NAN;
  }

  // B 值公式：1/T = 1/T25 + ln(R/R25)/B
  float tempK = 1.0 / (1.0 / (T25 + 273.15) + log(ntcResistance / R_NTC) / B_VALUE);

  if (!isfinite(tempK) || tempK < 100.0 || tempK > 500.0) {
    return NAN;
  }

  return tempK - 273.15;
}

// ====================== 温度有效性 ======================

static bool isTempValid(float t) {
  if (isnan(t)) return false;
  if (t < TEMP_MIN_LIMIT || t > TEMP_MAX_LIMIT) return false;
  return true;
}

// ====================== 采样 + 滑动平均 ======================

/*
 * 播种滤波窗口：连续读取 SEED_SAMPLES 次，用中位数填满整个缓冲区。
 *
 * 上电（或故障恢复）后的第一次读数最不可靠：5V 刚建立、ADC 刚使能、
 * 探头与滤波电容还在建立工作点。以前直接拿这一次读数填满窗口，一旦它偏了，
 * 前 FILTER_SAMPLES 个控制周期（8 秒）的显示和加热判断都会跟着偏。
 * 改成多次独立读数取中位数后，个别异常值被剔除，起始温度更接近真实值。
 * 有效读数少于 3 次时返回 false，由调用方标记该通道无效（强制关断加热）。
 */
static bool seedFilter(uint8_t layer) {
  // 先排除“引脚上压根没接东西”：悬空引脚会被 ADC 读成一个看似合理的中间电压，
  // 不能当作温度参与控制。接好探头后下一周期会自动恢复。
  if (pinFloating(NTC_PINS[layer])) return false;

  float v[SEED_SAMPLES];
  uint8_t n = 0;

  for (uint8_t i = 0; i < SEED_SAMPLES; i++) {
    float t = readNtcTemp(NTC_PINS[layer]);
    if (isTempValid(t)) v[n++] = t;
  }
  if (n < 3) return false;

  // 插入排序取中位数（n <= SEED_SAMPLES，开销可忽略）
  for (uint8_t i = 1; i < n; i++) {
    float key = v[i];
    int8_t j = (int8_t)(i - 1);
    while (j >= 0 && v[j] > key) {
      v[j + 1] = v[j];
      j--;
    }
    v[j + 1] = key;
  }
  float t = v[n / 2];

  for (uint8_t i = 0; i < FILTER_SAMPLES; i++) {
    filterBuf[layer][i] = t;
  }
  filterIdx[layer]    = 0;
  filterSeeded[layer] = true;
  return true;
}

/*
 * 记录一次无效读数。先立即关断该路 SSR，但暂不把界面改成 ERR：
 * 连续 FAULT_CONFIRM_CYCLES 个控制周期都异常才正式判故障并清空滤波窗口。
 * 这样偶发的静电/SSR 尖峰只会让该路短暂停热，不会在屏幕上闪故障；
 * 真正的断线、短路仍会在约 3 秒内被确认。
 */
static void noteSensorFault(uint8_t layer) {
  ssrOn[layer] = false;
  digitalWrite(SSR_PINS[layer], LOW);

  if (faultStreak[layer] < FAULT_CONFIRM_CYCLES) {
    faultStreak[layer]++;
  }
  if (faultStreak[layer] >= FAULT_CONFIRM_CYCLES) {
    layerTemp[layer]    = NAN;
    layerValid[layer]   = false;
    filterSeeded[layer] = false;
  }
}

// 采样单通道并更新滤波值。
// 未播种（上电或刚恢复）时先播种再发布，保证首个可用值就是窗口的值。
// 异常读数先立即关断并间隔 5ms 重读一次；仍异常才累计一次待确认故障。
// 确认故障后清除播种标志，恢复时重新填满缓冲区，避免残留故障前的旧温度
// 拉偏均值（可能导致实际已超温仍在加热）。
static void sampleLayer(uint8_t layer) {
  if (!filterSeeded[layer]) {
    if (!seedFilter(layer)) {
      noteSensorFault(layer);
      return;
    }
  } else {
    float t = readNtcTemp(NTC_PINS[layer]);
    if (!isTempValid(t)) {
      // 第一次异常立即停热，等 5ms 再独立采样一次，避开瞬时尖峰。
      ssrOn[layer] = false;
      digitalWrite(SSR_PINS[layer], LOW);
      delay(5);
      t = readNtcTemp(NTC_PINS[layer]);
      if (!isTempValid(t)) {
        noteSensorFault(layer);
        return;
      }
    }
    filterBuf[layer][filterIdx[layer]] = t;
    filterIdx[layer] = (uint8_t)((filterIdx[layer] + 1) % FILTER_SAMPLES);
  }

  faultStreak[layer] = 0;

  float sum = 0;
  for (uint8_t i = 0; i < FILTER_SAMPLES; i++) {
    sum += filterBuf[layer][i];
  }
  float avg = sum / FILTER_SAMPLES;

  layerTemp[layer]  = avg;
  layerValid[layer] = isTempValid(avg);
}

// ====================== 单通道温控 ======================

/*
 * 带回差的开关控制：异常强制关断；加热中升到 目标+回差 才停；
 * 停止中降到 目标-回差 才开。
 */
static void controlLayer(uint8_t layer) {
  bool on = ssrOn[layer];
  const float target = targetTemps[layer];

  if (!layerValid[layer] || faultStreak[layer] > 0) {
    on = false;
  } else if (on) {
    if (layerTemp[layer] > target + hysteresis) on = false;
  } else {
    if (layerTemp[layer] < target - hysteresis) on = true;
  }

  ssrOn[layer] = on;
  digitalWrite(SSR_PINS[layer], on ? HIGH : LOW);
}

// ====================== 编码器 ======================

// 正交解码真值表，索引 = (上一状态 << 2) | 当前状态
static const int8_t ENC_TABLE[16] = {
   0,  1, -1,  0,
  -1,  0,  0,  1,
   1,  0,  0, -1,
   0, -1,  1,  0
};

void encoderISR() {
  uint8_t a = (uint8_t)digitalRead(ENC_A_PIN);
  uint8_t b = (uint8_t)digitalRead(ENC_B_PIN);
  uint8_t cur = (uint8_t)((a << 1) | b);
  uint8_t idx = (uint8_t)((encPrev << 2) | cur);
  encRaw = (int32_t)(encRaw + ENC_TABLE[idx]);
  encPrev = cur;
}

/*
 * 取出自上次调用以来的档位变化（正=顺时针）。
 */
static int readEncoderSteps() {
  int32_t raw;
  uint8_t sreg = SREG;          // 保存并恢复中断状态，避免误开全局中断
  cli();
  raw = encRaw;
  SREG = sreg;

  encRemainder += raw - encLastRaw;
  encLastRaw = raw;

  int steps = (int)(encRemainder / ENC_COUNTS_PER_STEP);
  encRemainder -= (int32_t)steps * ENC_COUNTS_PER_STEP;
  return steps;
}

// ====================== 界面 ======================

static void wakeDisplay(uint32_t now) {
  lastActivity = now;
  if (!displayOn) {
    displayOn = true;
    oled.setPowerSave(0);
    shownValid = false;        // 屏幕刚恢复供电，内容需重画
  }
}

static void onShortPress(uint32_t now) {
  wakeDisplay(now);

  // 运行界面短按只唤醒屏幕，不进入编辑；修改必须先长按。
  if (uiMode == UI_RUN) return;

  lastEditAt = now;

  if (uiMode == UI_SET_TEMP) {
    if (editChannel + 1 < LAYER_COUNT) {
      editChannel++;
    } else {
      uiMode = UI_SET_HYST;
    }
  } else {
    uiMode = UI_SET_TEMP;
    editChannel = 0;
  }
}

static void onLongPress(uint32_t now) {
  wakeDisplay(now);

  if (uiMode == UI_RUN) {
    // 长按进入编辑模式，之后旋转才会修改当前项。
    uiMode = UI_SET_TEMP;
    editChannel = 0;
    lastEditAt = now;
  } else {
    // 编辑中再长按：保存并返回运行界面。
    flushConfig();
    uiMode = UI_RUN;
  }
}

static void onRotate(int steps, uint32_t now) {
  wakeDisplay(now);
  if (steps == 0 || uiMode == UI_RUN) return;

  if (uiMode == UI_SET_TEMP) {
    float v = targetTemps[editChannel] + steps * TARGET_STEP;
    setChannelTarget(editChannel, v);
  } else {
    float v = hysteresis + steps * HYST_STEP;
    if (v < HYST_MIN) v = HYST_MIN;
    if (v > HYST_MAX) v = HYST_MAX;
    hysteresis = roundf(v * 10.0f) / 10.0f;
  }

  lastEditAt  = now;
  configDirty   = true;
}

/*
 * D4 = PD4 = PCINT20。引脚变化中断只负责记录消抖后的状态和“已完成的点击”，
 * 主循环再处理短按/长按。这样主循环被测温、播种或串口输出阻塞时，短按边沿
 * 仍会被保存下来，不会像纯轮询那样整个漏掉。
 */
ISR(PCINT2_vect) {
  bool raw = (PIND & _BV(PD4)) == 0;   // 按下为低
  if (raw == btnIsrStable) return;

  uint32_t now = millis();
  if (now - btnIsrChangedAt < BTN_DEBOUNCE_MS) return;

  btnIsrChangedAt = now;
  btnIsrStable    = raw;

  if (raw) {
    btnIsrPressedAt = now;
    btnIsrLongFired = false;
  } else if (!btnIsrLongFired) {
    if ((now - btnIsrPressedAt) >= LONG_PRESS_MS) {
      if (btnLongPending < 255) btnLongPending++;
    } else {
      if (btnShortPending < 255) btnShortPending++;
    }
  }
}

static void pollButton(uint32_t now) {
  uint8_t shorts;
  uint8_t longs;
  bool pressed;
  bool longFired;
  uint32_t pressedAt;

  uint8_t sreg = SREG;
  cli();
  shorts = btnShortPending;
  longs  = btnLongPending;
  btnShortPending = 0;
  btnLongPending  = 0;
  pressed   = btnIsrStable;
  longFired = btnIsrLongFired;
  pressedAt = btnIsrPressedAt;
  SREG = sreg;

  for (uint8_t i = 0; i < shorts; i++) onShortPress(now);
  for (uint8_t i = 0; i < longs; i++) onLongPress(now);

  if (pressed != btnHeld) {
    btnHeld = pressed;
    if (pressed) {
      wakeDisplay(now);
      if (uiMode != UI_RUN) lastEditAt = now;
    }
  }

  if (pressed && !longFired && (now - pressedAt) >= LONG_PRESS_MS) {
    sreg = SREG;
    cli();
    bool canFire = btnIsrStable && !btnIsrLongFired &&
                   btnShortPending == 0 && btnLongPending == 0;
    if (canFire) btnIsrLongFired = true;
    SREG = sreg;

    if (canFire) onLongPress(now);
  }
}

// ====================== 显示 ======================

// 把「屏幕将要显示的内容」压缩成快照，用于判断是否需要重绘。
// 温度按 0.1℃ 量化，与 dtostrf(x, 4, 1) 的显示精度一致。
static void captureSnapshot(DisplaySnapshot &snap) {
  snap.mode      = (uint8_t)uiMode;
  snap.editChannel = editChannel;
  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    snap.targetC10[i] = (int16_t)lroundf(targetTemps[i] * 10.0f);
  }
  snap.hystC10   = (int16_t)lroundf(hysteresis * 10.0f);

  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    if (layerValid[i]) {
      snap.layerC10[i] = (int16_t)lroundf(layerTemp[i] * 10.0f);
      snap.flags[i]    = (uint8_t)(0x01u | (ssrOn[i] ? 0x02u : 0x00u));
    } else {
      snap.layerC10[i] = DISPLAY_INVALID;
      snap.flags[i]    = 0;
    }
  }
}

static bool snapshotEquals(const DisplaySnapshot &a, const DisplaySnapshot &b) {
  if (a.mode != b.mode || a.editChannel != b.editChannel || a.hystC10 != b.hystC10) {
    return false;
  }
  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    if (a.targetC10[i] != b.targetC10[i]) return false;
    if (a.layerC10[i] != b.layerC10[i] || a.flags[i] != b.flags[i]) return false;
  }
  return true;
}

static void buildUiState(UiFrameState &st) {
  st.mode = (uint8_t)uiMode;
  st.editChannel = editChannel;
  st.hyst = hysteresis;
  st.heatCount = heatCount;

  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    st.ch[i].temp = layerTemp[i];
    st.ch[i].target = getChannelTarget(i);
    st.ch[i].valid = layerValid[i];
    st.ch[i].on = ssrOn[i];
  }
}

/*
 * 刷新屏幕：界面绘制在 ui.h 中，离线截图使用同一份代码。
 * 与上次绘制内容完全相同则直接返回，避免无意义的整屏 I2C 传输。
 */
static void refreshDisplay() {
  DisplaySnapshot cur;
  captureSnapshot(cur);

  if (shownValid && snapshotEquals(cur, shownSnapshot)) {
    return;
  }

  UiFrameState st;
  buildUiState(st);

  oled.firstPage();
  do {
    uiDrawFrame(oled, st);
  } while (oled.nextPage());

  shownSnapshot = cur;
  shownValid    = true;
}

// ====================== 串口日志 ======================

static void logStatus() {
  Serial.print(F("SET"));
  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    Serial.print(F(" L"));
    Serial.print((int)(i + 1));
    Serial.print('=');
    Serial.print(targetTemps[i], 1);
  }
  Serial.print(F(" HY "));
  Serial.print(hysteresis, 1);
  Serial.print(F(" HEAT "));
  Serial.print(heatCount);

  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    Serial.print(F(" | L"));
    Serial.print((int)(i + 1));
    if (layerValid[i]) {
      Serial.print(F(" "));
      Serial.print(layerTemp[i], 1);
      Serial.print(ssrOn[i] ? F(" H") : F(" -"));
    } else {
      Serial.print(F(" ERR"));
    }
  }
  Serial.println();
}

/*
 * 排查用：每路原始 ADC、ADC 引脚电压（按 5.00V 参考估算）和反算出的 NTC 阻值。
 * 只在 DEBUG_SENSOR = 1 时编译进来；把这里的阻值和万用表实测的探头阻值对比，
 * 就能分清是“分压/接线问题”还是“探头参数问题”：
 *   · 阻值≈万用表实测值，但温度仍不对   → 探头不是 10k/B3950，改 R_NTC / B_VALUE
 *   · 阻值差很多、电压接近 0V 或 5V     → 分压接错：上拉缺失、上拉到 RAW/3.3V、串了别的电阻
 *   · 手捏热探头时温度反而下降         → 分压接反，把 NTC_INVERTED 置 1
 */
#if DEBUG_SENSOR
static void logSensors() {
  Serial.print(F("ADC"));
  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    int adc = readAdcStable(NTC_PINS[i]);
    Serial.print(F(" L"));
    Serial.print((int)(i + 1));
    Serial.print('=');
    Serial.print(adc);
    if (adc < 5 || adc > 1018) {
      Serial.print(adc < 5 ? F("(GND)") : F("(OPEN)"));
      continue;
    }
    Serial.print('(');
    Serial.print(adc * 5.0 / ADC_MAX, 2);
    Serial.print(F("V,"));
#if NTC_INVERTED
    Serial.print(R_REF * (ADC_MAX - (float)adc) / (float)adc, 0);
#else
    Serial.print(R_REF * (float)adc / (ADC_MAX - (float)adc), 0);
#endif
    Serial.print(F("R"));
    // 先读完 ADC 再做上拉测试，避免上拉抬高节点影响上面这个读数
    if (pinFloating(NTC_PINS[i])) Serial.print(F(" FLOAT"));
    // T = 本控制周期实际发布的值（滤波后），V = 该路是否有效；
    // 上位 ADC 好看但 T=-- / V0 时，通常是连续 3 个周期异常（虚接/干扰）。
    Serial.print(F(" T"));
    if (layerValid[i]) {
      Serial.print(layerTemp[i], 1);
    } else {
      Serial.print(F("--"));
    }
    Serial.print(F(" V"));
    Serial.print(layerValid[i] ? 1 : 0);
    Serial.print(')');
  }
  Serial.println();
}
#endif   // DEBUG_SENSOR

// ====================== 控制周期 ======================

static void runControlCycle() {
  heatCount  = 0;
  faultCount = 0;

  // 每一路完全独立：各自采样、各自判定、各自控温，
  // 一路探头坏了只关那一路，不会连带其它通道。
  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    sampleLayer(i);
    controlLayer(i);
    if (ssrOn[i]) heatCount++;
    if (!layerValid[i]) faultCount++;
  }

  logStatus();
#if DEBUG_SENSOR
  logSensors();
#endif
}

// ====================== 初始化 ======================

void setup() {
  Serial.begin(9600);

  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    pinMode(SSR_PINS[i], OUTPUT);
    digitalWrite(SSR_PINS[i], LOW);   // 上电确保不误加热

    filterIdx[i]    = 0;
    filterSeeded[i] = false;
    faultStreak[i]  = 0;
    layerTemp[i]    = NAN;
    layerValid[i]   = false;
    ssrOn[i]        = false;
  }

  pinMode(ENC_A_PIN, INPUT_PULLUP);
  pinMode(ENC_B_PIN, INPUT_PULLUP);
  pinMode(ENC_BTN_PIN, INPUT_PULLUP);

  encPrev = (uint8_t)((digitalRead(ENC_A_PIN) << 1) | digitalRead(ENC_B_PIN));
  attachInterrupt(digitalPinToInterrupt(ENC_A_PIN), encoderISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(ENC_B_PIN), encoderISR, CHANGE);

  // 按键 D4 使用 PCINT2（PD4 / PCINT20）捕获边沿，避免主循环阻塞时漏按。
  uint32_t btnInitMs = millis();
  btnIsrStable    = (digitalRead(ENC_BTN_PIN) == LOW);
  btnIsrChangedAt = btnInitMs;
  btnIsrPressedAt = btnInitMs;
  btnIsrLongFired = false;
  btnShortPending = 0;
  btnLongPending  = 0;
  btnHeld         = false;
  PCIFR  = _BV(PCIF2);       // 清除可能存在的旧标志
  PCMSK2 = _BV(PCINT20);     // 只使能 PD4
  PCICR |= _BV(PCIE2);

  oled.setI2CAddress((uint8_t)(OLED_I2C_ADDR << 1));   // U8g2 使用 8 位地址
  oled.begin();
  oled.setPowerSave(0);

  // 先装入每路默认值；EEPROM 中有有效配置时再覆盖。
  // 数据无效（首次上电/校验失败/旧版本格式）时把默认值写回 EEPROM。
  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    targetTemps[i] = DEFAULT_TARGET_TEMPS[i];
  }
  hysteresis = DEFAULT_HYST;

  if (!loadConfig()) {
    saveConfig();
  }

  // 如需在代码里覆盖 EEPROM 中的分路设定，可在这里调用，例如：
  // setChannelTarget(0, 30.0f, true);   // 通道 1 = 30.0℃

  // 上电先等 5V、ADC 基准与 NTC 分压点稳定（期间 SSR 保持关闭）。
  // 复位后第一次转换、第一次播种都发生在最不可靠的瞬间，直接采信会得到
  // 偏差较大的起始温度，并被填满滤波窗口、影响前 8 秒的显示与加热判断。
  delay(STARTUP_SETTLE_MS);
  for (uint8_t i = 0; i < LAYER_COUNT; i++) {
    (void)analogRead(NTC_PINS[i]);   // 丢弃使能 ADC / 切换通道后的首次转换
  }

  uint32_t now = millis();
  lastActivity  = now;
  lastEditAt    = now;
  lastControlAt = now - CONTROL_INTERVAL_MS;   // 首次循环立即测温

  Serial.println(F("6-channel temp controller ready"));
}

// ====================== 主循环 ======================

void loop() {
  uint32_t now = millis();

  pollButton(now);

  int steps = readEncoderSteps();
  if (steps != 0) {
    onRotate(steps, now);
  }

  if (now - lastControlAt >= CONTROL_INTERVAL_MS) {
    lastControlAt = now;
    runControlCycle();
  }

  // 编辑模式超时自动退回运行界面，并立即落盘
  if (uiMode != UI_RUN && now - lastEditAt >= EDIT_TIMEOUT_MS) {
    uiMode = UI_RUN;
    flushConfig();
  }

  if (displayOn) {
    if (now - lastActivity >= SCREEN_SLEEP_MS) {
      displayOn = false;
      oled.setPowerSave(1);      // 息屏，控制继续运行
    } else {
      refreshDisplay();          // 内容无变化时内部直接返回，不刷新
    }
  }
}
