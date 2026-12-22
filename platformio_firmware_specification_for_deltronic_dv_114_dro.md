# Project Specification: Deltronic DV-114 Optical Comparator Digital Readout (DRO)

## 1. Objective & Context
Build a complete, production-ready PlatformIO (Arduino framework) firmware project located at `~/hg/deltronic_encoders` for an **ESP32-2432S028R ("Cheap Yellow Display" / CYD)** board. 

The firmware replaces the dead host computer on a **Deltronic DV-114 optical comparator**, reading raw quadrature signals from two linear glass scales (X and Y axes) via the ESP32's hardware Pulse Counter (`PCNT`) peripherals and rendering a real-time 2D metrology readout on the 2.8" ILI9341 TFT touchscreen.

---

## 2. Target Hardware & Pinout Allocation

### Board Specifications
* **MCU:** ESP32-WROOM-32 (Xtensa Dual-Core 32-bit LX6)
* **Display:** 2.8" TFT LCD, 320x240 resolution, **ILI9341** driver (SPI)
* **Touch Controller:** **XPT2046** resistive touch controller (Separate SPI bus on CYD boards)
* **Backlight Control:** `GPIO 21` (Active HIGH)

### Display & Touch SPI Pinout (Standard ESP32-2432S028R)
* **TFT Display (HSPI / VSPI via `TFT_eSPI` build flags):**
  * `TFT_MISO`: `12`
  * `TFT_MOSI`: `13`
  * `TFT_SCLK`: `14`
  * `TFT_CS`: `15`
  * `TFT_DC`: `2`
  * `TFT_RST`: `-1` (Connected to board EN/RST)
  * `TFT_BL`: `21` (`TFT_BACKLIGHT_ON = HIGH`)
* **XPT2046 Touchscreen (Dedicated Bit-Banged / Second SPI Bus):**
  * `TOUCH_CS`: `33`
  * `TOUCH_IRQ`: `36`
  * `TOUCH_MOSI`: `32`
  * `TOUCH_MISO`: `39`
  * `TOUCH_CLK`: `25`

### Encoder Input Pinout (Hardware `PCNT` Units)
* **X-Axis Quadrature Encoder (PCNT_UNIT_0):**
  * `ENC_X_A`: `GPIO 27` (from `CN1` header)
  * `ENC_X_B`: `GPIO 35` (from `P3` header — Note: Input-only pin, external 2.2kΩ pull-down installed)
* **Y-Axis Quadrature Encoder (PCNT_UNIT_1):**
  * `ENC_Y_A`: `GPIO 22` (from `CN1`/`P3` header)
  * `ENC_Y_B`: `GPIO 4` (tapped from back RGB LED pad)
* *(Optional/Future Z-Index Pins: `GPIO 16` for $X_Z$, `GPIO 17` for $Y_Z$)*

---

## 3. Functional & Mathematical Requirements

### A. Hardware Quadrature Counting (`driver/pcnt.h`)
* Configure **full 4x quadrature decoding** using the ESP-IDF `driver/pcnt.h` API directly (or `ESP32Encoder` library backed by hardware PCNT) on `PCNT_UNIT_0` (X-axis) and `PCNT_UNIT_1` (Y-axis).
* **No CPU polling or GPIO software interrupts** for quadrature pulses—must handle up to 100 kHz+ edge rates without missing pulses while the screen redraws.
* **Overflow Handling:** PCNT hardware counters are 16-bit signed (`-32768` to `32767`). Implement PCNT high/low limit watchpoint interrupts (`PCNT_EVT_H_LIM` / `PCNT_EVT_L_LIM` at `±30000`) to accumulate into `int64_t` total pulse variables (`total_x_pulses`, `total_y_pulses`) so long stage travels never overflow.
* **Scaling:** Output raw integer pulse counts for now, structured cleanly with compile-time scale constants (`constexpr double X_MM_PER_PULSE = 1.0;`, `constexpr double Y_MM_PER_PULSE = 1.0;`) so calibration factors can be plugged in later.

### B. Geometric Calculations
Compute and update at ~20–30 FPS (only redrawing changed regions or using sprites to eliminate flicker):
* **X Displacement ($X$):** Raw pulse count (signed integer)
* **Y Displacement ($Y$):** Raw pulse count (signed integer)
* **Hypotenuse ($R$):** Euclidean distance from current zero origin:
  $$R = \sqrt{X^2 + Y^2}$$
  *(Display formatted to 2 decimal places, e.g., `1234.56`)*
* **Angle ($\theta$):** Polar angle in degrees using `atan2(Y, X) * (180.0 / M_PI)`:
  * Range: `-180.00°` to `+180.00°` (or `0.00°` to `360.00°`—display clearly with degree symbol).
  * When $X = 0$ and $Y = 0$, angle should safely display `0.00°`.

### C. User Interface & Visual Layout (320x240 Landscape)
Design a high-contrast, shop-floor-readable dark-mode UI (dark slate/black background, crisp white/cyan/amber typography):
1. **Left/Center-Left Panel — Numeric Readouts:**
   * Large, prominent readout for **X** (e.g., Cyan label, large white/bright numbers)
   * Large, prominent readout for **Y** (e.g., Green/Yellow label, large white/bright numbers)
   * Clear secondary readouts for **HYP ($R$)** and **ANG ($\theta$)**
2. **Right/Center-Right Panel — Dynamic Right-Triangle Graphic:**
   * Draw a bounding box / coordinate widget that dynamically sketches a right triangle representing the current $(X, Y)$ vector relative to the origin $(0,0)$.
   * Normalize/clamp the triangle leg lengths proportionally to fit neatly inside the widget box regardless of whether $X$ or $Y$ is 10 pulses or 50,000 pulses (preserving aspect ratio down to a minimum visible leg size, and handling negative X/Y quadrants gracefully or showing quadrant indicator axes).
   * Label the triangle legs (`X`, `Y`), hypotenuse (`R`), and interior angle arc (`θ`) directly on the diagram.
3. **Bottom/Corner Touch Controls — Two Large Reset Buttons:**
   * **`[ ZERO X ]`** button: Resets X pulse accumulator and hardware PCNT_UNIT_0 to `0` immediately upon touch.
   * **`[ ZERO Y ]`** button: Resets Y pulse accumulator and hardware PCNT_UNIT_1 to `0` immediately upon touch.
   * Make buttons large (at least `110px × 45px`), well-spaced, with visual press feedback (color inversion/border flash) and touch debouncing (~200 ms) so gloved or quick finger taps register reliably.

---

## 4. PlatformIO Project Setup (`~/hg/deltronic_encoders`)

Generate the complete directory structure and files:
1. **`platformio.ini`**:
   * Target: `esp32dev`, `framework = arduino`, `monitor_speed = 115200`
   * Libraries: `bodmer/TFT_eSPI` and `paulstoffregen/XPT2046_Touchscreen` (or `TFT_eSPI` built-in touch if configured for separate SPI, though `XPT2046_Touchscreen` on a dedicated `SPIClass` instance is recommended for CYD boards since touch is on pins 25/32/33/39 rather than the TFT SPI bus).
   * Configure all `TFT_eSPI` macros directly via `build_flags` in `platformio.ini` (`-DUSER_SETUP_LOADED=1`, `-DILI9341_2_DRIVER=1`, pin definitions, fonts) so the project compiles out-of-the-box without editing global library headers.
2. **`src/main.cpp`**:
   * Clean, modular C++ code separating:
     * Hardware `PCNT` quadrature initialization & 64-bit overflow ISR handling
     * XPT2046 touchscreen calibration mapping (landscape `320x240`) & button hit-testing
     * Flicker-free `TFT_eSprite` or targeted-region UI rendering (numeric readouts + dynamic triangle visualization + touch buttons)
3. **`README.md`**:
   * Quick wiring checklist (including the $2.2\text{ k}\Omega$ pull-down resistor voltage divider reminder for 5V-to-3.3V protection), build/upload CLI commands (`pio run -t upload`), and instructions on how to adjust touch calibration bounds and `MM_PER_PULSE` constants.

---

## 5. Implementation Instructions for the Assistant
* Create all project files inside `~/hg/deltronic_encoders`.
* Ensure `platformio.ini` compiles cleanly with `pio run` using standard PlatformIO CLI.
* Pay special attention to the **ESP32-2432S028R dual-SPI quirk**: the ILI9341 display uses HSPI (`CLK=14, MOSI=13, MISO=12, CS=15`), whereas the XPT2046 touch controller uses separate pins (`CLK=25, MOSI=32, MISO=39, CS=33, IRQ=36`). Instantiate a dedicated `SPIClass touchSpi(VSPI);` initialized with `touchSpi.begin(25, 39, 32, 33);` and pass it to `XPT2046_Touchscreen ts(33, 36); ts.begin(touchSpi);` so display and touch transactions never collide.
* Avoid putting blocking delays (`delay()`) in `loop()` that could starve UI responsiveness; use `millis()` timers for 30 Hz screen updates and touch debounce.