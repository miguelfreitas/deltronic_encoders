// Deltronic DV-114 optical comparator DRO
// ESP32-2432S028R (CYD), ILI9341 320x240 + XPT2046, hardware PCNT axes.
//
// One firmware, two modes (default DRO):
//   DRO   - X/Y 4x quadrature, radius/angle, zero buttons, triangle widget
//   PROBE - each encoder line as its own edge counter + logic level
// Switch with a double-tap in the top-left 48x48 corner (works in both modes).
//
// Sections: 1) PCNT, 2) geometry, 3) UI, 4) touch, 5) setup/loop.

#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <driver/pcnt.h>
#include <math.h>

// FreeSansBold{12,18,24}pt7b come in through TFT_eSPI's gfxfont.h (LOAD_GFXFF).

#include "config.h"

// =========================================================== 1. PCNT encoders

enum RunMode : uint8_t { MODE_DRO = 0, MODE_PROBE = 1 };
static RunMode s_mode = MODE_DRO;

static portMUX_TYPE s_encMux = portMUX_INITIALIZER_UNLOCKED;
static volatile int64_t s_total[4] = {0, 0, 0, 0};
static const pcnt_unit_t s_unit[4] = {PCNT_UNIT_0, PCNT_UNIT_1, PCNT_UNIT_2,
                                      PCNT_UNIT_3};
// Order: X_A, X_B, Y_A, Y_B. In DRO mode each adjacent pair is one axis.
static const int s_pin[4] = {PIN_ENC_X_A, PIN_ENC_X_B, PIN_ENC_Y_A, PIN_ENC_Y_B};
static const bool s_invert[2] = {X_INVERT, Y_INVERT};

// Fires when the 16-bit counter reaches +/-PCNT_LIMIT. The live counter value
// is folded into the 64-bit total before clearing, so nothing that happened
// between the threshold and this ISR is discarded.
static void IRAM_ATTR pcntIsr(void *) {
  for (int i = 0; i < 4; ++i) {
    uint32_t status = 0;
    pcnt_get_event_status(s_unit[i], &status);
    if (!status) continue;
    int16_t c = 0;
    pcnt_get_counter_value(s_unit[i], &c);
    portENTER_CRITICAL_ISR(&s_encMux);
    s_total[i] += c;
    pcnt_counter_clear(s_unit[i]);
    portEXIT_CRITICAL_ISR(&s_encMux);
  }
}

// No internal pull on any encoder pin. The external network (divider or buffer)
// defines the level; the ESP32's ~45k internal pulls are comparable to a
// high-value divider and shift the levels by up to 1.1 V. pcnt_unit_config()
// forces PULLUP_ONLY on every routed pin, so this must run after it.
static void configEncoderInput(int pin) {
  pinMode(pin, INPUT);
  gpio_set_pull_mode((gpio_num_t)pin, GPIO_FLOATING);
}

static int64_t counterRead(int i) {
  portENTER_CRITICAL(&s_encMux);
  int16_t c = 0;
  pcnt_get_counter_value(s_unit[i], &c);
  int64_t v = s_total[i] + c;
  portEXIT_CRITICAL(&s_encMux);
  return v;
}

static int64_t encoderRead(int axis) {
  int64_t v = counterRead(axis);
  return s_invert[axis] ? -v : v;
}

static int64_t probeCount(int i) { return counterRead(i); }

static void encoderZero(int axis) {
  portENTER_CRITICAL(&s_encMux);
  s_total[axis] = 0;
  pcnt_counter_clear(s_unit[axis]);
  portEXIT_CRITICAL(&s_encMux);
}

// Common tail: glitch filter, overflow events, and start counting.
// pcnt_unit_config() leaves events and filter disabled on every call.
static void pcntArmUnit(int i) {
  pcnt_set_filter_value(s_unit[i], PCNT_FILTER_CYCLES);
  pcnt_filter_enable(s_unit[i]);
  pcnt_event_enable(s_unit[i], PCNT_EVT_H_LIM);
  pcnt_event_enable(s_unit[i], PCNT_EVT_L_LIM);
  pcnt_counter_pause(s_unit[i]);
  pcnt_counter_clear(s_unit[i]);
  pcnt_intr_enable(s_unit[i]);
  pcnt_counter_resume(s_unit[i]);
}

// DRO: full 4x quadrature on one PCNT unit per axis.
static void pcntConfigDroUnit(int axis) {
  const int a = s_pin[2 * axis];
  const int b = s_pin[2 * axis + 1];
  pcnt_config_t cfg = {};
  cfg.unit = s_unit[axis];
  cfg.counter_h_lim = PCNT_LIMIT;
  cfg.counter_l_lim = -PCNT_LIMIT;

  // Channel 0: count A edges, B selects direction.
  cfg.pulse_gpio_num = a;
  cfg.ctrl_gpio_num  = b;
  cfg.pos_mode       = PCNT_COUNT_DEC;
  cfg.neg_mode       = PCNT_COUNT_INC;
  cfg.lctrl_mode     = PCNT_MODE_KEEP;
  cfg.hctrl_mode     = PCNT_MODE_REVERSE;
  cfg.channel        = PCNT_CHANNEL_0;
  pcnt_unit_config(&cfg);

  // Channel 1: mirrored, gives the other two edges -> 4x.
  cfg.pulse_gpio_num = b;
  cfg.ctrl_gpio_num  = a;
  cfg.pos_mode       = PCNT_COUNT_DEC;
  cfg.neg_mode       = PCNT_COUNT_INC;
  cfg.lctrl_mode     = PCNT_MODE_REVERSE;
  cfg.hctrl_mode     = PCNT_MODE_KEEP;
  cfg.channel        = PCNT_CHANNEL_1;
  pcnt_unit_config(&cfg);

  configEncoderInput(a);
  configEncoderInput(b);
  pcntArmUnit(axis);
}

// PROBE: one unit per line, both flanks counted, no control input.
static void pcntConfigProbeUnit(int i) {
  const int pin = s_pin[i];
  pcnt_config_t cfg = {};
  cfg.unit = s_unit[i];
  cfg.counter_h_lim = PCNT_LIMIT;
  cfg.counter_l_lim = -PCNT_LIMIT;

  cfg.pulse_gpio_num = pin;
  cfg.ctrl_gpio_num  = -1;
  cfg.pos_mode       = PCNT_COUNT_INC;
  cfg.neg_mode       = PCNT_COUNT_INC;
  cfg.lctrl_mode     = PCNT_MODE_KEEP;
  cfg.hctrl_mode     = PCNT_MODE_KEEP;
  cfg.channel        = PCNT_CHANNEL_0;
  pcnt_unit_config(&cfg);

  // Units 0/1 carried quadrature config on channel 1 in DRO mode; disable it.
  cfg.pulse_gpio_num = -1;
  cfg.ctrl_gpio_num  = -1;
  cfg.pos_mode       = PCNT_COUNT_DIS;
  cfg.neg_mode       = PCNT_COUNT_DIS;
  cfg.lctrl_mode     = PCNT_MODE_DISABLE;
  cfg.hctrl_mode     = PCNT_MODE_DISABLE;
  cfg.channel        = PCNT_CHANNEL_1;
  pcnt_unit_config(&cfg);

  configEncoderInput(pin);
  pcntArmUnit(i);
}

// ISR service and handlers are installed once; both modes use the same
// handler, which folds whichever units have latched an overflow event.
static void pcntSetup() {
  // IDF 4.4's pcnt_isr_service_install()/pcnt_isr_handler_add() require the
  // driver object created lazily by pcnt_unit_config() (via pcnt_init()).
  // Put all four units in a harmless disabled state first; setMode() then
  // configures the ones the active mode uses.
  pcnt_config_t cfg = {};
  cfg.channel = PCNT_CHANNEL_0;
  cfg.pulse_gpio_num = -1;
  cfg.ctrl_gpio_num = -1;
  cfg.pos_mode = PCNT_COUNT_DIS;
  cfg.neg_mode = PCNT_COUNT_DIS;
  cfg.lctrl_mode = PCNT_MODE_DISABLE;
  cfg.hctrl_mode = PCNT_MODE_DISABLE;
  cfg.counter_h_lim = PCNT_LIMIT;
  cfg.counter_l_lim = -PCNT_LIMIT;
  for (int i = 0; i < 4; ++i) {
    cfg.unit = s_unit[i];
    pcnt_unit_config(&cfg);
  }

  esp_err_t err = pcnt_isr_service_install(0);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    Serial.printf("[enc] isr service install failed: %d\n", (int)err);
  }
  for (int i = 0; i < 4; ++i) {
    err = pcnt_isr_handler_add(s_unit[i], pcntIsr, nullptr);
    if (err != ESP_OK) {
      Serial.printf("[enc] handler add failed on unit %d: %d\n", i, (int)err);
    }
  }
}

// Stop every unit and clear the software totals, so a mode switch starts clean.
static void pcntStopAll() {
  for (int i = 0; i < 4; ++i) {
    pcnt_counter_pause(s_unit[i]);
    pcnt_intr_disable(s_unit[i]);
    pcnt_event_disable(s_unit[i], PCNT_EVT_H_LIM);
    pcnt_event_disable(s_unit[i], PCNT_EVT_L_LIM);
    pcnt_counter_clear(s_unit[i]);
  }
  portENTER_CRITICAL(&s_encMux);
  for (int i = 0; i < 4; ++i) s_total[i] = 0;
  portEXIT_CRITICAL(&s_encMux);
}

// ================================================================ 2. geometry

struct Geometry {
  double x_mm;
  double y_mm;
  double radius;
  double angle_deg;
};

static Geometry computeGeometry(int64_t xp, int64_t yp) {
  Geometry g;
  g.x_mm = (double)xp * X_MM_PER_PULSE;
  g.y_mm = (double)yp * Y_MM_PER_PULSE;
  g.radius = hypot(g.x_mm, g.y_mm);
  g.angle_deg = (xp == 0 && yp == 0) ? 0.0 : atan2(g.y_mm, g.x_mm) * (180.0 / M_PI);
  if (fabs(g.radius) < 0.005) g.radius = 0.0;
  if (fabs(g.angle_deg) < 0.005) g.angle_deg = 0.0;
  return g;
}

// ====================================================================== 3. UI

TFT_eSPI tft;
TFT_eSprite s_big(&tft);
TFT_eSprite s_sml(&tft);
TFT_eSprite s_wgt(&tft);

static bool s_spritesOk = false;

// Free-font metrics. TFT_eSPI's drawString() adds the font ascent to y before
// drawing (poY += glyph_ab), so any absolute placement must subtract it or the
// text lands ascent pixels too low. We recompute it the same way TFT_eSPI does.
static int16_t fontAscent(const GFXfont *f) {
  const GFXglyph *tbl = (const GFXglyph *)f->glyph;
  uint16_t n = (uint16_t)(f->last - f->first);
  int16_t ab = 0;
  for (uint16_t i = 0; i <= n; ++i) {
    int16_t v = -(int8_t)tbl[i].yOffset;
    if (v > ab) ab = v;
  }
  return ab;
}

static const GFXglyph *glyphOf(const GFXfont *f, char c) {
  const GFXglyph *tbl = (const GFXglyph *)f->glyph;
  return &tbl[c - f->first];
}

// y coordinate that puts the glyph's ink box centred on centerY.
static int16_t inkTop(const GFXfont *f, int16_t asc, char c, int16_t centerY) {
  const GFXglyph *g = glyphOf(f, c);
  return centerY - (int16_t)g->height / 2 - asc - (int8_t)g->yOffset;
}

static int16_t s_asc12 = 0;
static int16_t s_asc18 = 0;
static int16_t s_asc24 = 0;

struct RowDef {
  const char *label;
  uint16_t accent;
  int16_t y;
  int16_t h;
  const GFXfont *font;
  int16_t ascent;
  char last[24];
};

static RowDef s_rows[4] = {
    {"X", COL_X, ROW_X_Y, ROW_BIG_H, &FreeSansBold24pt7b, 0, "\x01"},
    {"Y", COL_Y, ROW_Y_Y, ROW_BIG_H, &FreeSansBold24pt7b, 0, "\x01"},
    {"R", COL_R, ROW_R_Y, ROW_SML_H, &FreeSansBold18pt7b, 0, "\x01"},
    {"ANG", COL_ANG, ROW_A_Y, ROW_SML_H, &FreeSansBold18pt7b, 0, "\x01"},
};

static int64_t s_lastX = INT64_MIN;
static int64_t s_lastY = INT64_MIN;

static void renderRow(int idx, const char *value, bool degree) {
  RowDef &r = s_rows[idx];
  TFT_eSprite &sp = (r.h == ROW_BIG_H) ? s_big : s_sml;
  const int16_t cy = r.h / 2;

  sp.fillSprite(COL_BG);

  sp.setTextDatum(TL_DATUM);
  sp.setFreeFont(&FreeSansBold12pt7b);
  sp.setTextColor(r.accent, COL_BG);
  sp.drawString(r.label, 3, inkTop(&FreeSansBold12pt7b, s_asc12, r.label[0], cy));
  const int16_t valueMaxW = (ROW_W - 4) - (3 + sp.textWidth(r.label) + 6);

  // 24 pt digits are 35 px tall; a 7-character value is 172 px wide and would
  // collide with the label, so fall back to 18 pt only when it does not fit.
  const GFXfont *vf = r.font;
  int16_t asc = r.ascent;
  sp.setFreeFont(vf);
  if (sp.textWidth(value) > valueMaxW) {
    vf = &FreeSansBold18pt7b;
    asc = s_asc18;
    sp.setFreeFont(vf);
  }

  sp.setTextColor(COL_VAL, COL_BG);
  sp.setTextDatum(TR_DATUM);
  const int16_t yTop = inkTop(vf, asc, '0', cy);
  const int16_t xr = degree ? (ROW_W - 16) : (ROW_W - 4);
  sp.drawString(value, xr, yTop);

  if (degree) {
    sp.drawCircle(ROW_W - 8, yTop - 1, 2, r.accent);
  }

  sp.pushSprite(0, r.y);
}

static void updateRow(int idx, const char *value, bool degree) {
  if (!s_spritesOk) return;
  if (strcmp(value, s_rows[idx].last) == 0) return;
  strncpy(s_rows[idx].last, value, sizeof(s_rows[idx].last) - 1);
  s_rows[idx].last[sizeof(s_rows[idx].last) - 1] = '\0';
  renderRow(idx, value, degree);
}

static void drawWidget(const Geometry &g) {
  TFT_eSprite &sp = s_wgt;
  sp.fillSprite(COL_BG);

  const int16_t ox = 58, oy = 86;   // origin at widget centre
  const int16_t HX = 50, HY = 78;   // axis half-lengths

  sp.drawLine(ox - HX, oy, ox + HX, oy, COL_AXIS);
  sp.drawLine(ox, oy - HY, ox, oy + HY, COL_AXIS);
  sp.drawLine(ox + HX, oy, ox + HX - 4, oy - 3, COL_AXIS);
  sp.drawLine(ox + HX, oy, ox + HX - 4, oy + 3, COL_AXIS);
  sp.drawLine(ox, oy - HY, ox - 3, oy - HY + 4, COL_AXIS);
  sp.drawLine(ox, oy - HY, ox + 3, oy - HY + 4, COL_AXIS);

  const double mag = fmax(fabs(g.x_mm), fabs(g.y_mm));
  if (mag < 1e-12) {
    sp.fillCircle(ox, oy, 2, COL_R);
    sp.pushSprite(WIDGET_X, WIDGET_Y);
    return;
  }

  int16_t px = (int16_t)lround(g.x_mm / mag * 44.0);
  int16_t py = (int16_t)lround(g.y_mm / mag * 70.0);
  if (px == 0) px = (g.x_mm >= 0) ? 3 : -3;   // keep a degenerate leg visible
  if (py == 0) py = (g.y_mm >= 0) ? 3 : -3;

  const int16_t ax = ox + px, ay = oy;          // X leg end
  const int16_t bx = ox + px, by = oy - py;     // right-angle vertex

  sp.fillTriangle(ox, oy, ax, ay, bx, by, COL_TRI);
  sp.drawLine(ox, oy, ax, ay, COL_X);
  sp.drawLine(ax, ay, bx, by, COL_Y);
  sp.drawLine(ox, oy, bx, by, COL_VAL);

  // Angle arc at the origin, swept in math space (screen Y is flipped).
  const double leg = hypot((double)px, (double)py);
  if (leg > 14.0) {
    const double ang = atan2((double)py, (double)px);
    int16_t ar = (int16_t)fmin(22.0, leg - 3.0);
    if (ar >= 6) {
      const int seg = 16;
      int16_t lx = ox + ar, ly = oy;
      for (int i = 1; i <= seg; ++i) {
        double a = ang * i / seg;
        int16_t qx = ox + (int16_t)lround(ar * cos(a));
        int16_t qy = oy - (int16_t)lround(ar * sin(a));
        sp.drawLine(lx, ly, qx, qy, COL_R);
        lx = qx;
        ly = qy;
      }
    }
  }

  sp.setFreeFont(&FreeSansBold12pt7b);

  auto label = [&sp](const char *s, int16_t cx, int16_t cy, uint16_t col) {
    sp.setTextDatum(TL_DATUM);
    sp.setTextColor(col, COL_BG);
    const int16_t w = sp.textWidth(s);
    sp.drawString(s, cx - w / 2, inkTop(&FreeSansBold12pt7b, s_asc12, s[0], cy));
  };

  label("X", (ox + ax) / 2, ay + 10, COL_X);
  label("Y", ax + (px >= 0 ? 9 : -9), (ay + by) / 2, COL_Y);

  int16_t rx = (ox + bx) / 2 + (bx >= ox ? 11 : -11);
  int16_t ry = (oy + by) / 2 + (by >= oy ? 11 : -11);
  rx = constrain(rx, 12, WIDGET_W - 12);
  ry = constrain(ry, 12, WIDGET_H - 12);
  label("R", rx, ry, COL_VAL);

  sp.pushSprite(WIDGET_X, WIDGET_Y);
}

enum ButtonId { BTN_NONE = 0, BTN_ZERO_X = 1, BTN_ZERO_Y = 2 };

static void drawButton(ButtonId id, bool pressed) {
  const int16_t x = (id == BTN_ZERO_X) ? BTN_X_X : BTN_Y_X;
  const uint16_t fill = pressed ? COL_BTN_P : COL_BTN;

  tft.fillRoundRect(x, BTN_Y, BTN_W, BTN_H, 8, fill);
  tft.drawRoundRect(x, BTN_Y, BTN_W, BTN_H, 8, pressed ? TFT_WHITE : COL_BTN_BR);
  tft.drawRoundRect(x + 2, BTN_Y + 2, BTN_W - 4, BTN_H - 4, 6,
                    pressed ? TFT_WHITE : COL_BTN_BR);

  tft.setTextDatum(MC_DATUM);
  tft.setTextFont(4);
  tft.setTextColor(pressed ? COL_BG : TFT_WHITE, fill);
  tft.drawString(id == BTN_ZERO_X ? "ZERO X" : "ZERO Y",
                 x + BTN_W / 2, BTN_Y + BTN_H / 2);
}

// Probe screen: each encoder line as its own edge counter + live logic level.

constexpr int16_t PROBE_ROW_Y0 = 44;
constexpr int16_t PROBE_ROW_H = 48;
constexpr int16_t PROBE_COUNT_X = 314;

static const char *const kProbeName[4] = {"X_A", "X_B", "Y_A", "Y_B"};
static int64_t s_lastProbeCount[4];
static int8_t s_lastProbeLevel[4];

static void drawProbeStaticUi() {
  tft.fillScreen(COL_BG);

  tft.setTextDatum(TL_DATUM);
  tft.setTextFont(2);
  tft.setTextColor(COL_X, COL_BG);
  tft.drawString("PIN PROBE  edges, both flanks", 6, 4);

  tft.setTextColor(COL_AXIS, COL_BG);
  tft.drawString("line", 6, 24);
  tft.drawString("gpio", 60, 24);
  tft.drawString("lvl", 116, 24);
  tft.setTextDatum(TR_DATUM);
  tft.drawString("count", PROBE_COUNT_X, 24);

  tft.setTextDatum(TL_DATUM);
  tft.setTextFont(4);
  for (int i = 0; i < 4; ++i) {
    const int16_t y = PROBE_ROW_Y0 + i * PROBE_ROW_H;
    tft.setTextColor(COL_VAL, COL_BG);
    tft.drawString(kProbeName[i], 6, y + 10);
    tft.setTextFont(2);
    tft.setTextColor(COL_AXIS, COL_BG);
    tft.drawString(String("GPIO") + s_pin[i], 60, y + 18);
    tft.setTextFont(4);
  }
}

static void renderProbe() {
  for (int i = 0; i < 4; ++i) {
    const int16_t y = PROBE_ROW_Y0 + i * PROBE_ROW_H;

    const int64_t c = probeCount(i);
    if (c != s_lastProbeCount[i]) {
      s_lastProbeCount[i] = c;
      tft.fillRect(168, y + 6, 152, 36, COL_BG);
      tft.setTextDatum(TR_DATUM);
      tft.setTextFont(4);
      tft.setTextColor(COL_VAL, COL_BG);
      char buf[24];
      snprintf(buf, sizeof(buf), "%lld", (long long)c);
      tft.drawString(buf, PROBE_COUNT_X, y + 10);
    }

    const int8_t lvl = digitalRead(s_pin[i]) ? 1 : 0;
    if (lvl != s_lastProbeLevel[i]) {
      s_lastProbeLevel[i] = lvl;
      tft.fillRect(114, y + 10, 22, 30, COL_BG);
      tft.setTextDatum(TL_DATUM);
      tft.setTextFont(4);
      tft.setTextColor(lvl ? COL_Y : COL_AXIS, COL_BG);
      tft.drawString(lvl ? "1" : "0", 116, y + 10);
    }
  }
}

static void printProbeCsv() {
  Serial.printf("t=%lu XA=%lld(%d) XB=%lld(%d) YA=%lld(%d) YB=%lld(%d)\n",
                (unsigned long)(millis() / 1000), (long long)probeCount(0),
                (int)digitalRead(s_pin[0]), (long long)probeCount(1),
                (int)digitalRead(s_pin[1]), (long long)probeCount(2),
                (int)digitalRead(s_pin[2]), (long long)probeCount(3),
                (int)digitalRead(s_pin[3]));
}

// =================================================================== 4. touch

SPIClass touchSpi(HSPI);
// IRQ is deliberately not handed to the library (255): polling stays valid even
// if the board's IRQ trace is absent, and ghost edges cannot freeze the scanner.
XPT2046_Touchscreen ts(PIN_TOUCH_CS, 255);

static bool s_armed = true;
static uint8_t s_hitCount = 0;
static ButtonId s_pressed = BTN_NONE;
static uint32_t s_lastActionMs = 0;

// Hidden mode switch: double-tap the top-left corner of the screen.
constexpr int16_t HOT_ZONE_W = 48;
constexpr int16_t HOT_ZONE_H = 48;
constexpr uint32_t HOT_DOUBLE_TAP_MS = 500;

static bool s_hotDown = false;
static uint8_t s_hotSamples = 0;
static bool s_haveHotTap = false;
static uint32_t s_lastHotTapMs = 0;

static void toggleMode();

static ButtonId hitTest(int16_t sx, int16_t sy) {
  if (sy < BTN_Y || sy >= BTN_Y + BTN_H) return BTN_NONE;
  if (sx >= BTN_X_X && sx < BTN_X_X + BTN_W) return BTN_ZERO_X;
  if (sx >= BTN_Y_X && sx < BTN_Y_X + BTN_W) return BTN_ZERO_Y;
  return BTN_NONE;
}

static void pollTouch(uint32_t now) {
  TS_Point p = ts.getPoint();

  const bool down = (p.z >= TOUCH_Z_MIN);
  ButtonId id = BTN_NONE;
  int16_t sx = 0, sy = 0;
  bool inHot = false;

  if (down) {
    sx = (int16_t)constrain(map(constrain(p.x, 0, 4095), TS_X_MIN, TS_X_MAX,
                                0, SCREEN_W - 1),
                           0, SCREEN_W - 1);
    sy = (int16_t)constrain(map(constrain(p.y, 0, 4095), TS_Y_MIN, TS_Y_MAX,
                                0, SCREEN_H - 1),
                           0, SCREEN_H - 1);
    inHot = (sx < HOT_ZONE_W && sy < HOT_ZONE_H);
    if (!inHot && s_mode == MODE_DRO) id = hitTest(sx, sy);
  }

  // Two consecutive samples confirm a press, same as the zero buttons.
  if (inHot) {
    if (!s_hotDown && ++s_hotSamples >= 2) {
      s_hotDown = true;
      if (s_haveHotTap && (now - s_lastHotTapMs) <= HOT_DOUBLE_TAP_MS) {
        s_haveHotTap = false;
        toggleMode();
        return;
      }
      s_haveHotTap = true;
      s_lastHotTapMs = now;
    }
  } else {
    s_hotSamples = 0;
    s_hotDown = false;
  }

#ifdef TOUCH_DEBUG
  static uint8_t dbg = 0;
  if ((dbg++ % 5) == 0 && p.z > 0) {
    Serial.printf("[ts] raw=%4d,%4d z=%4d -> %3d,%3d btn=%d\n", p.x, p.y, p.z,
                  sx, sy, (int)id);
  }
#endif

  if (id == BTN_NONE) {
    s_armed = true;
    s_hitCount = 0;
    if (s_pressed != BTN_NONE) {
      drawButton(s_pressed, false);
      s_pressed = BTN_NONE;
    }
    return;
  }

  if (!s_armed) return;

  if (++s_hitCount < 2) return;               // require two consecutive samples
  if (now - s_lastActionMs < TOUCH_DEBOUNCE_MS) return;

  s_lastActionMs = now;
  s_armed = false;
  s_hitCount = 0;

  encoderZero(id == BTN_ZERO_X ? 0 : 1);
  drawButton(id, true);
  s_pressed = id;
}

// ============================================================ 5. setup / loop

static uint32_t s_lastRenderMs = 0;
static uint32_t s_lastTouchMs = 0;
static uint32_t s_lastSerialMs = 0;

static void renderFrame() {
  const int64_t xp = encoderRead(0);
  const int64_t yp = encoderRead(1);
  const Geometry g = computeGeometry(xp, yp);

  char buf[24];

  snprintf(buf, sizeof(buf), "%lld", (long long)xp);
  updateRow(0, buf, false);

  snprintf(buf, sizeof(buf), "%lld", (long long)yp);
  updateRow(1, buf, false);

  snprintf(buf, sizeof(buf), "%.2f", g.radius);
  updateRow(2, buf, false);

  snprintf(buf, sizeof(buf), "%.2f", g.angle_deg);
  updateRow(3, buf, true);

  if (xp != s_lastX || yp != s_lastY) {
    if (s_spritesOk) drawWidget(g);
    s_lastX = xp;
    s_lastY = yp;
  }
}

static void setMode(RunMode m, bool initial) {
  if (!initial) pcntStopAll();

  s_mode = m;
  if (m == MODE_DRO) {
    pcntConfigDroUnit(0);
    pcntConfigDroUnit(1);

    for (int i = 0; i < 4; ++i) {
      s_rows[i].last[0] = '\x01';
      s_rows[i].last[1] = '\0';
    }
    s_lastX = INT64_MIN;
    s_lastY = INT64_MIN;
    tft.fillScreen(COL_BG);
    drawButton(BTN_ZERO_X, false);
    drawButton(BTN_ZERO_Y, false);
    renderFrame();
  } else {
    for (int i = 0; i < 4; ++i) pcntConfigProbeUnit(i);

    for (int i = 0; i < 4; ++i) {
      s_lastProbeCount[i] = INT64_MIN;
      s_lastProbeLevel[i] = -1;
    }
    drawProbeStaticUi();
    renderProbe();
  }

  // Drop any pending zero-button press from the other mode.
  s_armed = true;
  s_hitCount = 0;
  s_pressed = BTN_NONE;

  s_lastRenderMs = millis();
  s_lastSerialMs = millis();
  Serial.printf("[mode] %s\n", m == MODE_DRO ? "DRO" : "PROBE");
}

static void toggleMode() {
  setMode(s_mode == MODE_DRO ? MODE_PROBE : MODE_DRO, false);
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_TFT_BL, OUTPUT);
  digitalWrite(PIN_TFT_BL, LOW);   // stay dark until the first frame is painted

  tft.init();
  tft.setRotation(DISPLAY_ROTATION);
  tft.fillScreen(COL_BG);

  // RDDID (0x04); TFT_eSPI 2.5.x dropped readID(), so read it by hand.
  const uint16_t tftId = ((uint16_t)tft.readcommand8(0x04, 1) << 8) |
                         tft.readcommand8(0x04, 2);
  Serial.printf("\n[dro] boot, TFT id=0x%04X\n", (unsigned)tftId);

  s_asc12 = fontAscent(&FreeSansBold12pt7b);
  s_asc18 = fontAscent(&FreeSansBold18pt7b);
  s_asc24 = fontAscent(&FreeSansBold24pt7b);
  for (int i = 0; i < 4; ++i) s_rows[i].ascent = fontAscent(s_rows[i].font);
  Serial.printf("[ui] ascent 12/18/24 = %d/%d/%d\n", (int)s_asc12, (int)s_asc18,
                (int)s_asc24);

  s_big.setColorDepth(16);
  s_sml.setColorDepth(16);
  s_wgt.setColorDepth(16);
  s_spritesOk = s_big.createSprite(ROW_W, ROW_BIG_H) &&
                s_sml.createSprite(ROW_W, ROW_SML_H) &&
                s_wgt.createSprite(WIDGET_W, WIDGET_H);
  if (!s_spritesOk) {
    Serial.printf("[dro] sprite alloc failed, heap=%u\n", (unsigned)ESP.getFreeHeap());
  }

  pcntSetup();
  setMode(MODE_DRO, true);          // default mode

  touchSpi.begin(PIN_TOUCH_SCLK, PIN_TOUCH_MISO, PIN_TOUCH_MOSI, PIN_TOUCH_CS);
  ts.begin(touchSpi);
  ts.setRotation(TOUCH_ROTATION);

  digitalWrite(PIN_TFT_BL, HIGH);

  Serial.printf("[enc] Xa=%d Xb=%d Ya=%d Yb=%d (all inputs floating)\n",
                PIN_ENC_X_A, PIN_ENC_X_B, PIN_ENC_Y_A, PIN_ENC_Y_B);
  Serial.printf("[dro] ready, heap=%u, pcnt limits=%+d/%d\n",
                (unsigned)ESP.getFreeHeap(), (int)PCNT_LIMIT, (int)-PCNT_LIMIT);
  Serial.println("[dro] double-tap top-left corner to switch DRO <-> PROBE");
}

void loop() {
  const uint32_t now = millis();

  if (now - s_lastTouchMs >= 10) {   // 100 Hz touch scan
    s_lastTouchMs = now;
    pollTouch(now);
  }

  if (s_mode == MODE_DRO) {
    if (now - s_lastRenderMs >= 33) {  // ~30 fps readout
      s_lastRenderMs = now;
      renderFrame();
    }
  } else {
    if (now - s_lastRenderMs >= 100) { // 10 Hz line counters
      s_lastRenderMs = now;
      renderProbe();
    }
    if (now - s_lastSerialMs >= 500) { // CSV log for capture
      s_lastSerialMs = now;
      printProbeCsv();
    }
  }

  if (s_pressed != BTN_NONE && now - s_lastActionMs >= TOUCH_FEEDBACK_MS) {
    drawButton(s_pressed, false);
    s_pressed = BTN_NONE;
  }
}
