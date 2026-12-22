# Flashing the DRO from a Windows machine

No PlatformIO, no Python, no toolchain. You need three things: the CH340 driver,
`esptool.exe`, and `dro_full.bin` (built into `dist/` by the command in
`README.md`).

## The file

`dro_full.bin` is the complete firmware (DRO + built-in probe mode): bootloader +
partition table + application merged into one image. Flash it at address `0x0`.

The board boots into the DRO. **Double-tap the top-left 48×48 px corner of the
screen** to switch to the per-line PROBE display, and double-tap again to return.
No reflash is needed to change modes.

`SHA256SUMS.txt` holds the checksum. On Windows:

```
certutil -hashfile dro_full.bin SHA256
```

## 1. USB serial driver

Plug the board in and open **Device Manager → Ports (COM & LPT)**. You want a
line like `USB-SERIAL CH340 (COM7)`. Note the number.

If no port appears, Windows is missing the CH340 driver. Windows 10/11 often
installs it through Windows Update once the board is connected; otherwise
install the CH340 driver from WCH (search "WCH CH340 driver", the package is
`CH341SER`). Re-plug after installing.

## 2. esptool (standalone, no installer)

Download the current Windows build (~64 MB, no Python required):

```
https://github.com/espressif/esptool/releases/download/v5.7.0/esptool-v5.7.0-windows-amd64.zip
```

Extract it, e.g. to `%USERPROFILE%\Downloads\esptool-windows-amd64`.
It contains `esptool.exe` and its DLLs — keep them together.

Copy `dro_full.bin` into that same folder, or use an absolute path below.

## 3. Flash

Open **Command Prompt** and go to the folder:

```
cd %USERPROFILE%\Downloads\esptool-windows-amd64
```

Then, with `COM7` replaced by the port you saw in Device Manager:

```
esptool.exe --port COM7 write-flash 0x0 dro_full.bin
```

Expected output:

```
esptool v5.x
Connecting....
Chip is ESP32-D0WD (revision 3)
...
Writing at 0x00010000... (100 %)
Wrote 435328 bytes ...
Hash of data verified.
Hard resetting via RTS pin...
```

The board reboots into DRO mode by itself. Nothing else to do.

Options worth knowing:

- add `--erase-all` before `write-flash` for a completely clean chip
  (wipes Wi-Fi/NVS too; the DRO stores nothing there, so it is safe),
- add `--baud 921600` for a faster transfer if `460800` is unstable,
- `esptool.exe flash-id` tells you what the chip and flash really are, without
  writing anything.

## If it fails to connect

`Failed to connect to ESP32: No serial data received` means the chip is not in
download mode:

1. hold the **BOOT** button,
2. tap **RST**,
3. release **BOOT**,
4. re-run the command.

Also check that no serial monitor (Arduino IDE, PuTTY, another esptool) still
has the port open — Windows allows only one program per COM port.

## Notes

- The firmware needs no serial connection at runtime; it boots standalone. In
  probe mode the serial port outputs a CSV line every 500 ms, but the screen is
  self-sufficient.
- Only one image is needed: DRO and probe are runtime modes of the same firmware.
