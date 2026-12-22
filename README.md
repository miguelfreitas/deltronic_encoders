# Deltronic DV-114 DRO

Replacement readout for a Deltronic DV-114 optical comparator, built on an
ESP32-2432S028R ("Cheap Yellow Display"): two glass scales read by the ESP32's
hardware pulse counters, 320x240 landscape display, touch zero buttons.

```
X, Y   raw 4x quadrature pulse counts (signed)
R      sqrt((X*mm/pulse)^2 + (Y*mm/pulse)^2), 2 decimals
ANG    atan2(Y, X) in degrees, -180.00 .. +180.00
```

One firmware, two runtime modes. It boots into **DRO** (the readout above); a
**double-tap in the top-left 48×48 px corner** switches to **PROBE** (per-line
edge counters for wiring bring-up), and another double-tap returns to the DRO.
Every mode switch resets both the hardware and software counters.

## Wiring

### DB15 encoder connector (confirmed on the machine)

The DB15 is the **encoder output** connector (replaces the old PC104-side
pinout, which was the reader's input side).

| DB15 pin | Signal | Notes |
|---|---|---|
| 1, 7, 9, 15 | GND | connect all four to the board ground |
| 5 | +5 V in | feed through its **own** series resistor (10 Ω) |
| 6 | +5 V in | feed through its **own** series resistor (10 Ω) |
| 13 | Xa (grey) | via divider/buffer to GPIO 4 |
| 14 | Xb (blue) | via divider/buffer to GPIO 22 |
| 3 | Ya (green) | via divider/buffer to GPIO 27 |
| 4 | Yb (white) | via divider/buffer to GPIO 35 |
| 2, 8, 10, 11, 12 | NC | leave open |

Xa/Ya are assumed to be the "A" phase and Xb/Yb the "B" phase. If an axis
counts backwards, flip `X_INVERT` / `Y_INVERT` in `include/config.h`; no
rewiring is needed.

### ESP32 side

| Signal | ESP32 | Notes |
|---|---|---|
| X A | GPIO 4 | RGB-LED bodge pad (red channel), see caveat below |
| X B | GPIO 22 | CN1 / P3 |
| Y A | GPIO 27 | CN1 header |
| Y B | GPIO 35 | P3 header, input-only pin; no internal pull exists |
| TFT SCK / MOSI / MISO / CS / DC | 14 / 13 / 12 / 15 / 2 | display bus (SPI3) |
| TFT backlight | GPIO 21 | active HIGH — not available as a spare pin |
| Touch SCK / MOSI / MISO / CS / IRQ | 25 / 32 / 39 / 33 / 36 | separate SPI2 bus |
| GND | GND | common ground with the encoders |

No pin is shared between the display and the touch controller: the display runs
on SPI3 (14/13/12/15), the touch on SPI2 (25/32/33/39). The touch IRQ is not used;
the firmware polls at 100 Hz.

### Powering the encoders: pins 5 and 6 need separate series resistors

Pins 5 and 6 are two separate supply feeds, one per encoder section: **5 V →
its own series resistor → pin 5**, and **5 V → its own series resistor → pin 6**,
with ground on pins 1, 7, 9, 15. The current build uses **10 Ω** per pin (the
PC104 side used 100 Ω, which dropped the rail to 3.7 V at ≈13 mA).

- **Never share one resistor between pins 5 and 6.** With a shared 100 Ω the
  rail sagged to 2.7 V and Xa/Xb began oscillating instead of failing cleanly.
- **Both pins and all four grounds must be connected.** A missing ground
  (pin 7) leaves that section's outputs parked near 3.6 V and not switching.
- With 10 Ω the loaded rail is ≈4.9 V, so the encoder outputs swing to
  ≈4.5–4.8 V — the divider/buffer below is mandatory.

### Signal levels: 33k/68k divider now, 74LVC245A is the robust option

The ESP32 absolute maximum is **3.6 V**; the outputs at ≈4.8 V would exceed it.
Current bench wiring uses a **33 kΩ series / 68 kΩ shunt** divider per line
(ratio 0.673), bringing the high level to ≈3.2 V at the pin. That is correct
statically, but the divider presents a **22 kΩ source**:

- 22 kΩ into ~100–150 pF of cable/pin capacitance gives a 2–3 µs time constant
  (~50–70 kHz), so fast edges never reach the threshold and pulses are lost;
- the 45 kΩ internal pulls become comparable to the source, which is why the
  firmware sets all encoder pins to `GPIO_FLOATING` (no pull), applied after
  `pcnt_unit_config()` because that call forces `PULLUP_ONLY`.

The robust fix is a **74LVC245A powered at 3.3 V** (inputs 5 V-tolerant, V_IH
2.0 V, low-impedance 3.3 V outputs; `/OE` to GND, `DIR` to 3V3, 100 nF at VCC),
one chip for all four lines.

### GPIO 4 caveat (Xa)

GPIO 4 is also the red channel of the onboard RGB LED (3V3 → resistor → LED →
pin). Used as an input it works with a buffer, but the LED sources current into
the pin when the line is low; against a 22 kΩ divider source that current can
hold the pin above V_IL, so the line may read permanently high. The LED path is
the reason no internal pull is used here. If Xa behaves stuck high, move it to
GPIO 23 on the microSD pads and change `PIN_ENC_X_A` in `include/config.h` (the
SD slot is unused). GPIO 16/17 are the green/blue LEDs and are not used.

## Build and flash

```bash
pio run                 # build
pio run -t upload       # flash (CH340: 460800 baud)
pio device monitor      # 115200
```

### Flashing from a machine without PlatformIO

`dist/` holds full flash images (bootloader + partitions + app merged into one
file), buildable with:

```bash
python3 ~/.platformio/packages/tool-esptoolpy/esptool.py --chip esp32 \
  merge_bin -o dist/dro_full.bin --flash_mode dio --flash_freq 40m --flash_size 4MB \
  0x1000 .pio/build/esp32dev/bootloader.bin \
  0x8000 .pio/build/esp32dev/partitions.bin \
  0xe000 ~/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin \
  0x10000 .pio/build/esp32dev/firmware.bin
```

On a Windows box without Python or PlatformIO, `esptool.exe` alone flashes them
(`esptool.exe --port COM7 write-flash 0x0 dro_full.bin`). Step-by-step,
including the CH340 driver: **`FLASH_WINDOWS.md`**.

The platform is pinned to `espressif32@6.12.0` (Arduino core 2.0.17 / IDF 4.4.7)
because the legacy `driver/pcnt.h` API used here is deprecated and moved in
core 3.x.

Boot output:

```
[dro] boot, TFT id=0x9341
[mode] DRO
[dro] ready, heap=...
[dro] double-tap top-left corner to switch DRO <-> PROBE
```

If the ID reads `0x8552` (or the screen is blank/garbled), the board is a v3 CYD
with an ST7789 panel: replace `-DILI9341_2_DRIVER=1` with
`-DST7789_DRIVER=1 -DTFT_RGB_ORDER=TFT_BGR` in `platformio.ini`.

## Calibration

### Touch

1. Add `-DTOUCH_DEBUG=1` to `build_flags`, flash, open the monitor.
2. Touch each corner of the screen in turn. The log shows
   `[ts] raw= 512,3601 z= 412 -> ...`.
3. Put the min/max raw values into `TS_X_MIN/TS_X_MAX/TS_Y_MIN/TS_Y_MAX` in
   `include/config.h`. If the axes are swapped, change `TOUCH_ROTATION`.
4. Remove the debug flag and reflash.

### Scales

Set `X_MM_PER_PULSE` / `Y_MM_PER_PULSE` once the real resolution is known
(0.01 mm scale at 4x ⇒ 0.0025 mm per count). Move the stage a known distance
against a gauge block or the machine's own dial and adjust until the count
matches. If an axis counts the wrong way, flip `X_INVERT` / `Y_INVERT` — no
rewiring needed.

## Bench checks

1. Display shows X=Y=0, R=0.00, ANG=0.00.
2. Slide one axis: only that number changes, sign follows direction, the
   triangle follows into all four quadrants.
3. One 0.01 mm step on the scale must move the readout by 4 counts (4x decode).
4. Both ZERO buttons clear their axis on the first tap (200 ms debounce, so a
   second tap inside 200 ms is ignored) and show inverted colours while pressed.
5. **Overflow test:** temporarily set `PCNT_LIMIT = 100` in `config.h`, flash,
   and move an axis across several hundred counts. The readout must stay
   monotonic with no jumps — that exercises the H_LIM/L_LIM ISR path every 100
   counts instead of every 30000. Set it back to 30000 afterwards.
6. Long travel: run the stage to both extremes and back; the count must return
   to the same value (no lost pulses).

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Blank screen, ID is not `0x9341` | v3 CYD with an ST7789 panel: swap the driver flag as described above |
| Image upside down | `DISPLAY_ROTATION = 3` in `config.h` and set `TOUCH_ROTATION` to the same value |
| Colours look swapped (red↔blue) | add `-DTFT_RGB_ORDER=TFT_BGR` to `build_flags` |
| Touch lands somewhere else | redo the touch calibration; check `TOUCH_ROTATION` matches `DISPLAY_ROTATION` |
| Touch reports taps while untouched | raise `TOUCH_Z_MIN`; some CYDs leak noise into the panel |
| Double-tap does not switch DRO/PROBE | tap twice within 0.5 s inside the top-left 48×48 px corner; touch must be calibrated |
| An axis counts backwards | flip `X_INVERT` / `Y_INVERT` |
| Counts jitter or double-count | lower `PCNT_FILTER_CYCLES`; check the encoder ground and the 74LVC245 inputs |
| Encoder outputs stuck near 3.6 V | one of the DB15 grounds is missing (pin 7 was the culprit) |
| Supply pin sags / Xa,Xb oscillating | pins 5 and 6 share one series resistor — give each its own |
| Dimensions drift with cable movement | high-impedance divider instead of a 74LVC245 buffer |
| Readout jumps by 65536 after long travel | `PCNT_LIMIT`/ISR path — rerun the overflow test above |
| Upload fails with `Permission denied` on `/dev/ttyUSB0` | host permissions or a `nodev` mount, not the firmware |

## Probe mode (built in)

When the encoders behave oddly (counting by ±1, missing direction) switch to the
probe instead of reflashing anything. It is the same firmware: **double-tap the
top-left 48×48 px corner** of the screen to enter probe mode, and double-tap
again to return to the DRO. The board always boots into the DRO. Probe mode
drops quadrature entirely and shows **each line as its own counter plus its live
logic level**:

```
PIN PROBE  edges, both flanks
line  gpio  lvl       count
X_A   GPIO4    1         340
X_B   GPIO22   0         339
Y_A   GPIO27   1           0
Y_B   GPIO35   0           0
```

What the screen means:

| Observation | Likely cause |
|---|---|
| both X_A and X_B increment alternately while turning | lines are alive; problem is phase/PCNT config |
| one line never moves | dead line, broken buffer or wiring, wrong pin |
| a line races with no motion | floating input or noise pickup |
| level stuck at 1 or 0 | line shorted/unpowered, missing ground, wrong pin |
| both lines increment together on every step | both pins see the same signal (wiring bridge) |

Probe mode has no touch zero buttons; the double-tap gesture still works. The
counters refresh at 10 Hz on screen, and the probe also streams a CSV line every
500 ms (serial optional; screen works standalone):

```
t=12 XA=340(1) XB=339(0) YA=0(0) YB=0(0)
```

The probe counts both flanks of each line, so its numbers are not comparable with
the DRO's 4x counts.

## Fixed vs tunable

- Pins, scale factors, filters, touch calibration, layout, colours:
  `include/config.h`.
- TFT driver, bus speed, fonts, touch debug: `build_flags` in `platformio.ini`.
- 4x quadrature, 16-bit → 64-bit accumulation, 30 fps render, 100 Hz touch poll:
  `src/main.cpp`.
