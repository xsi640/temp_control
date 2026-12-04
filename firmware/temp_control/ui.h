/*
 * OLED 界面绘制（固件与离线预览共用）。
 *
 * 布局（128x64）：
 *   0–23   顶部：SET 大号设定值 + 回差 + 加热路数
 *   24     分隔线
 *   24–63  六路温度 / 状态，2 列 × 3 行大字号网格
 *
 * 坐标与字体度量按 U8g2 实测值固定，docs/oled 的截图由同一份代码渲染。
 */
#ifndef TEMP_CONTROL_UI_H
#define TEMP_CONTROL_UI_H

#include <U8g2lib.h>
#include <stdio.h>
#include <string.h>

/*
 * Arduino AVR 的 printf 默认不支持 %f，固件统一用 dtostrf 做定点转换。
 * 离线仿真（主机 g++）没有 dtostrf，这里补一个等价实现。
 */
#ifndef ARDUINO
static inline char *dtostrf(double val, signed char width, unsigned char prec, char *sout) {
  char fmt[16];
  snprintf(fmt, sizeof(fmt), "%%%d.%df", (int)width, (int)prec);
  sprintf(sout, fmt, val);
  return sout;
}
#endif

#define UI_CHANNELS 6

enum UiMode : uint8_t { UI_RUN = 0, UI_SET_TEMP = 1, UI_SET_HYST = 2 };

struct UiChannelState {
  float   temp;
  bool    valid;
  bool    on;
};

struct UiFrameState {
  uint8_t        mode;
  float          target;
  float          hyst;
  uint8_t        heatCount;
  UiChannelState ch[UI_CHANNELS];
};

/*
 * 顶部（0–23）：
 *   左侧：SET 小标签 + 大号设定值
 *   右侧：HY 一行、HEAT 一行，标签与数值同为 6x10，右对齐
 */
static inline void uiDrawHeader(U8G2 &g, const UiFrameState &st) {
  char setBuf[12];
  char hyBuf[16];
  char heatBuf[12];

  char tmp[12];
  dtostrf(st.target, 4, 1, setBuf);
  dtostrf(st.hyst, 3, 1, tmp);
  snprintf(hyBuf, sizeof(hyBuf), "%sC", tmp);
  snprintf(heatBuf, sizeof(heatBuf), "%u/%u", (unsigned)st.heatCount,
           (unsigned)UI_CHANNELS);

  const bool editSet = (st.mode == UI_SET_TEMP);
  const bool editHy  = (st.mode == UI_SET_HYST);

  /* 左：SET 标签 + 大号数值 */
  g.setFont(u8g2_font_5x7_tf);
  g.drawStr(2, 6, "SET");

  /* 与通道温度同号的 8x13 粗体，单位 C 紧跟在数字后面。 */
  g.setFont(u8g2_font_8x13B_tn);
  const int setW  = g.getStrWidth(setBuf);
  const int setCX = setW + 2;
  const int setBoxW = setCX + 6;

  if (editSet) {
    g.drawRBox(0, 8, setBoxW, 15, 2);
    g.setDrawColor(0);
  }
  g.drawStr(0, 21, setBuf);
  g.setFont(u8g2_font_6x10_tf);
  g.drawStr(setCX, 21, "C");
  if (editSet) g.setDrawColor(1);

  /* 右：HY / HEAT 两行，标签和数值都用 6x10，避免上一版 5x7 标签过小。 */
  g.setFont(u8g2_font_6x10_tf);
  const int hyW = g.getStrWidth(hyBuf);
  const int hyLabelW = g.getStrWidth("HY");
  const int hyLabelX = 127 - hyW - hyLabelW - 4;

  if (editHy) {
    /* 只高亮 HY 这一项，不铺满整个右上角。 */
    g.drawRBox(hyLabelX - 3, 0, 128 - (hyLabelX - 3), 12, 2);
    g.setDrawColor(0);
  }
  g.drawStr(127 - hyW, 9, hyBuf);
  g.drawStr(hyLabelX, 9, "HY");
  if (editHy) g.setDrawColor(1);

  const int heatW = g.getStrWidth(heatBuf);
  const int heatLabelW = g.getStrWidth("HEAT");
  g.drawStr(127 - heatW, 21, heatBuf);
  g.drawStr(127 - heatW - heatLabelW - 4, 21, "HEAT");
}

/*
 * 单通道：左侧反色通道号 + 8x13 粗体温度 + 右下状态方块。
 * 实心方块 = 正在加热；空心方块 = 已到温 / 待机。
 * 通道温度不再带 C（顶部 SET 已标明单位），把宽度留给负温度。
 */
static inline void uiDrawChannel(U8G2 &g, uint8_t i, int cellX, int base,
                                 const UiChannelState &ch) {
  char buf[16];
  char num[2] = {(char)('1' + i), '\0'};

  /* 通道号小徽标，与右侧大号温度留出 2px 空隙。 */
  g.setFont(u8g2_font_5x7_tf);
  g.drawRBox(cellX, base - 6, 8, 7, 1);
  g.setDrawColor(0);
  g.drawStr(cellX + 2, base, num);
  g.setDrawColor(1);

  if (!ch.valid) {
    /* 故障通道不画状态方块，直接用 ERR + OFF。 */
    g.setFont(u8g2_font_6x10_tf);
    g.drawStr(cellX + 11, base, "ERR");
    const int offW = g.getStrWidth("OFF");
    g.drawStr(cellX + 58 - offW, base, "OFF");
    return;
  }

  g.setFont(u8g2_font_8x13B_tn);
  dtostrf(ch.temp, 4, 1, buf);
  const int tempW = g.getStrWidth(buf);
  g.drawStr(cellX + 11, base, buf);

  /* 状态点紧跟温度最后一位，避免落在两列之间被误认为通道标记。 */
  const int stateX = cellX + 11 + tempW + 4;
  const int stateY = base - 8;
  if (ch.on) {
    g.drawBox(stateX, stateY, 5, 5);
  } else {
    g.drawFrame(stateX, stateY, 5, 5);
  }
}

static inline void uiDrawFrame(U8G2 &g, const UiFrameState &st) {
  uiDrawHeader(g, st);
  g.drawHLine(0, 24, 128);
  for (uint8_t i = 0; i < UI_CHANNELS; i++) {
    /* 行优先：1 2 / 3 4 / 5 6，每行 13px。 */
    const int row = i / 2;
    const int col = i % 2;
    const int cellX = (col == 0) ? 0 : 64;
    uiDrawChannel(g, i, cellX, 36 + row * 13, st.ch[i]);
  }
}

#endif
