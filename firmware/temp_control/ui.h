/*
 * OLED 界面绘制（固件与离线预览共用）。
 *
 * 布局（128x64）：
 *   0–11   顶部：运行显示 HY + HEAT；编辑显示 SET TEMP / HY + HOLD SAVE
 *   12     分隔线
 *   13–63  六路信息，2 列 × 3 行
 *          运行界面：每格只显示实测温度和加热状态；故障格显示 --，故障数汇总到顶部
 *          编辑界面：每格只显示自己的目标温度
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
  float   target;
  bool    valid;
  bool    on;
};

struct UiFrameState {
  uint8_t        mode;
  uint8_t        editChannel;   // 当前编辑通道，0..UI_CHANNELS-1
  float          hyst;
  uint8_t        heatCount;
  UiChannelState ch[UI_CHANNELS];
};

/*
 * 顶部（0–11）：
 *   运行界面：左侧 HY 回差，右侧 HEAT 加热路数
 *   编辑界面：左侧 SET TEMP 或 HY，右侧 HOLD SAVE
 */
static inline void uiDrawHeader(U8G2 &g, const UiFrameState &st) {
  char leftBuf[16];
  char rightBuf[16];

  char tmp[12];
  const bool editing = (st.mode != UI_RUN);
  const bool editHy  = (st.mode == UI_SET_HYST);
  uint8_t faults = 0;
  for (uint8_t i = 0; i < UI_CHANNELS; i++) {
    if (!st.ch[i].valid) faults++;
  }

  if (editing) {
    if (st.mode == UI_SET_TEMP) {
      snprintf(leftBuf, sizeof(leftBuf), "SET TEMP");
    } else {
      dtostrf(st.hyst, 3, 1, tmp);
      snprintf(leftBuf, sizeof(leftBuf), "HY %sC", tmp);
    }
    snprintf(rightBuf, sizeof(rightBuf), "HOLD SAVE");
  } else {
    dtostrf(st.hyst, 3, 1, tmp);
    snprintf(leftBuf, sizeof(leftBuf), "HY %sC", tmp);
    if (faults > 0) {
      snprintf(rightBuf, sizeof(rightBuf), "HEAT %u ERR%u",
               (unsigned)st.heatCount, (unsigned)faults);
    } else {
      snprintf(rightBuf, sizeof(rightBuf), "HEAT %u/%u", (unsigned)st.heatCount,
               (unsigned)UI_CHANNELS);
    }
  }

  g.setFont(u8g2_font_6x10_tf);
  const int leftW = g.getStrWidth(leftBuf);

  if (editHy) {
    g.drawRBox(0, 0, leftW + 6, 12, 2);
    g.setDrawColor(0);
  }
  g.drawStr(0, 9, leftBuf);
  if (editHy) g.setDrawColor(1);

  const int rightW = g.getStrWidth(rightBuf);
  g.drawStr(127 - rightW, 9, rightBuf);
}

static inline void uiDrawChannelBadge(U8G2 &g, uint8_t i, int cellX, int base) {
  char num[2] = {(char)('1' + i), '\0'};

  g.setFont(u8g2_font_5x7_tf);
  g.drawRBox(cellX, base - 6, 8, 7, 1);
  g.setDrawColor(0);
  g.drawStr(cellX + 2, base, num);
  g.setDrawColor(1);
}

/*
 * 运行界面单通道：反色通道号 + 8x13B 实测温度 + 状态方块。
 * 实心方块 = 正在加热；空心方块 = 已到温 / 待机。
 */
static inline void uiDrawRunChannel(U8G2 &g, uint8_t i, int cellX, int base,
                                    const UiChannelState &ch) {
  char buf[16];

  uiDrawChannelBadge(g, i, cellX, base);

  if (!ch.valid) {
    /* 故障详情集中在顶部 ERRn，通道内只画 --，避免整屏重复 ERR。 */
    g.setFont(u8g2_font_8x13B_tn);
    g.drawStr(cellX + 11, base, "--");
  } else {
    g.setFont(u8g2_font_8x13B_tn);
    dtostrf(ch.temp, 4, 1, buf);
    const int tempW = g.getStrWidth(buf);
    g.drawStr(cellX + 11, base, buf);

    /* 状态点紧跟温度最后一位，避免落在两列之间被误认为通道标记。 */
    const int stateX = cellX + 11 + tempW + 4;
    const int stateY = base - 10;
    if (ch.on) {
      g.drawBox(stateX, stateY, 5, 5);
    } else {
      g.drawFrame(stateX, stateY, 5, 5);
    }
  }
}

/*
 * 编辑界面单通道：只显示该路目标温度，不显示实测温度。
 * 当前选中项用反色圆角框高亮。
 */
static inline void uiDrawSetChannel(U8G2 &g, uint8_t i, int cellX, int base,
                                    const UiChannelState &ch, bool selected) {
  char buf[16];

  uiDrawChannelBadge(g, i, cellX, base);

  dtostrf(ch.target, 4, 1, buf);
  g.setFont(u8g2_font_8x13B_tn);
  const int textX = cellX + 11;
  const int textW = g.getStrWidth(buf);

  if (selected) {
    g.drawRBox(textX - 2, base - 11, textW + 4, 14, 2);
    g.setDrawColor(0);
  }
  g.drawStr(textX, base, buf);
  if (selected) g.setDrawColor(1);
}

static inline void uiDrawFrame(U8G2 &g, const UiFrameState &st) {
  uiDrawHeader(g, st);
  g.drawHLine(0, 12, 128);
  for (uint8_t i = 0; i < UI_CHANNELS; i++) {
    /* 行优先：1 2 / 3 4 / 5 6，每行 17px。 */
    const int row = i / 2;
    const int col = i % 2;
    const int cellX = (col == 0) ? 0 : 64;
    const int base = 26 + row * 17;

    if (st.mode == UI_RUN) {
      uiDrawRunChannel(g, i, cellX, base, st.ch[i]);
    } else {
      const bool selected = (st.mode == UI_SET_TEMP && st.editChannel == i);
      uiDrawSetChannel(g, i, cellX, base, st.ch[i], selected);
    }
  }
}

#endif
