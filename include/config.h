// Build-time configuration: pins, scale factors, calibration, layout, colours.
// Everything a user is expected to tune lives here.
#pragma once

#include <stdint.h>

// ---------------------------------------------------------------- encoders
// DB15 encoder output side: GND 1/7/9/15, +5V 5/6 (each via its own 10R),
// Xa 13 (grey), Xb 14 (blue), Ya 3 (green), Yb 4 (white).
// Current bench wiring: 33k/68k divider per line (22k source). A 74LVC245A
// buffer at 3.3V is the robust replacement for the divider.
// ESP32: Xa=4 (RGB LED pad), Xb=22 (CN1/P3), Ya=27 (CN1), Yb=35 (P3, input-only).
#define PIN_ENC_X_A 4
#define PIN_ENC_X_B 22
#define PIN_ENC_Y_A 27
#define PIN_ENC_Y_B 35

// Pulse counts per millimetre of travel. 1.0 == report raw 4x pulse counts.
constexpr double   X_MM_PER_PULSE = 1.0;
constexpr double   Y_MM_PER_PULSE = 1.0;

// Flip sign if the axis counts backwards relative to the physical handwheel.
constexpr bool     X_INVERT = false;
constexpr bool     Y_INVERT = false;

// PCNT watch points. The 16-bit hardware counter is folded into an int64
// accumulator every time it crosses one of these thresholds.
constexpr int32_t  PCNT_LIMIT = 30000;
// Glitch filter in APB cycles (1 cycle = 12.5 ns). 80 == 1 us, which still
// passes 400 k edges/s while rejecting contact noise.
constexpr uint16_t PCNT_FILTER_CYCLES = 80;

// ---------------------------------------------------------------- display
#define PIN_TFT_BL 21

// ---------------------------------------------------------------- touch
// XPT2046 sits on its own SPI bus (SPI2/HSPI) on this board revision.
#define PIN_TOUCH_CS   33
#define PIN_TOUCH_IRQ  36
#define PIN_TOUCH_MOSI 32
#define PIN_TOUCH_MISO 39
#define PIN_TOUCH_SCLK 25

// 0..3, must match the panel orientation. If touch axes are swapped, move this
// by one; if a corner reads mirrored, swap the matching MIN/MAX pair below.
constexpr uint8_t DISPLAY_ROTATION = 1;
constexpr uint8_t TOUCH_ROTATION   = 1;   // keep equal to DISPLAY_ROTATION

// Raw XPT2046 bounds, measured with -DTOUCH_DEBUG=1 (touch each screen corner).
// MIN may be larger than MAX to invert an axis.
constexpr int16_t TS_X_MIN = 200;
constexpr int16_t TS_X_MAX = 3700;
constexpr int16_t TS_Y_MIN = 240;
constexpr int16_t TS_Y_MAX = 3720;

constexpr int16_t TOUCH_Z_MIN       = 300;  // library pressure threshold
constexpr uint32_t TOUCH_DEBOUNCE_MS = 200;
constexpr uint32_t TOUCH_FEEDBACK_MS = 120;

// ---------------------------------------------------------------- layout
constexpr int16_t SCREEN_W = 320;
constexpr int16_t SCREEN_H = 240;

constexpr int16_t ROW_W      = 192;
constexpr int16_t ROW_BIG_H  = 46;
constexpr int16_t ROW_SML_H  = 34;
constexpr int16_t ROW_X_Y    = 0;
constexpr int16_t ROW_Y_Y    = 46;
constexpr int16_t ROW_R_Y    = 94;
constexpr int16_t ROW_A_Y    = 128;

constexpr int16_t WIDGET_X = 202;
constexpr int16_t WIDGET_Y = 4;
constexpr int16_t WIDGET_W = 116;
constexpr int16_t WIDGET_H = 172;

constexpr int16_t BTN_Y   = 186;
constexpr int16_t BTN_H   = 46;
constexpr int16_t BTN_W   = 142;
constexpr int16_t BTN_X_X = 8;
constexpr int16_t BTN_Y_X = 168;

// ---------------------------------------------------------------- colours (RGB565)
constexpr uint16_t COL_BG      = 0x0841;  // near-black slate
constexpr uint16_t COL_AXIS    = 0x39E7;
constexpr uint16_t COL_X       = 0x07FF;  // cyan
constexpr uint16_t COL_Y       = 0x07E0;  // green
constexpr uint16_t COL_R       = 0xFD20;  // amber
constexpr uint16_t COL_ANG     = 0xFFE0;  // yellow
constexpr uint16_t COL_VAL     = 0xFFFF;
constexpr uint16_t COL_TRI     = 0x0320;  // dark teal fill
constexpr uint16_t COL_BTN     = 0x2965;
constexpr uint16_t COL_BTN_P   = 0x5AEB;
constexpr uint16_t COL_BTN_BR  = 0x7BEF;
