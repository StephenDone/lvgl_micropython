# Guition JC4880P443C: peripheral checklist

What works with this firmware, peripheral by peripheral. Pins and wiring come from the board schematic; see [Pins](#pins).

| # | Peripheral | Status | How to use it, or what is missing |
|---|---|---|---|
| 1 | Display (ST7701S, 480x800, MIPI-DSI) | Working | `board.init()` |
| 2 | Backlight | Working | `board.backlight(on)`. On/off only: GPIO23 is a plain enable, no dimming in hardware |
| 3 | Touch (GT911) | Working | `board.init()` sets up the LVGL input device |
| 4 | Wi-Fi (ESP32-C6, esp-hosted) | Working | `network.WLAN`. Needs the patched C6 firmware. Connects in 3.6 to 6.6 s, downloads at 1.5 to 2.8 MB/s on the LAN (-70 dBm) |
| 5 | Bluetooth LE (ESP32-C6) | Working | `bluetooth.BLE`. Scan finds 16 to 18 devices in 5 s |
| 5a | ESP32-C6 firmware version and update | Working | `hosted.coprocessor_version()` reads (2, 7, 0), with Wi-Fi active first. `hosted.ota_*()` can update the C6 over the link (not yet used with this firmware) |
| 6 | microSD card | Working | `machine.SDCard(slot=0, width=4, freq=40_000_000, ldo=4)`. 4-bit at 40 MHz: read 2.1 MB/s, write 0.6 to 0.7 MB/s (32 KB writes through FAT). Never slot=1: that is the C6 link. Test: `tests/sdtest.py` |
| 7 | Speaker (ES8311 codec, NS4150 amplifier) | Working | Tone and WAV playback (16-bit PCM, mono or stereo). MCLK from PWM on GPIO13, since this firmware's I2S has no MCLK pin. Test: `tests/audio.py` |
| 8 | Microphone (onboard, into the ES8311) | Working | Recorded on I2S RX, data on GPIO48; mono, the same on both channels. Quiet at the default codec gain (peak about 2000 of 32767 for speech nearby). Test: `tests/audio.py` `record()` |
| 9 | Battery voltage | Needs a battery | ADC on GPIO53 through a 68K/100K divider. With no battery it reads anything from 2.9 to 4.2 V. Test: `tests/board_io.py` |
| 10 | BOOT button | Working | GPIO35, reads 0 when pressed (needs the internal pull-up). Test: `tests/board_io.py` `boot_button()` |
| 11 | UART1: J5 (TTL) and J4 (RS-485) | To do | GPIO26/27 according to third-party notes, not on the schematic sheets we have |
| 12 | UART0 on CN2 | To do | GPIO37/38. Carries the boot log only: the firmware has no REPL on it (`--enable-uart-repl=n`), so it is free for `machine.UART(0)` |
| 13 | External I2C (CN3, JP1) | Working | The board's own bus (GPIO7/8), shared with touch and the codec. Scan finds 0x14/0x5D (touch) and 0x18 (codec). Test: `tests/board_io.py`. CN3 pins (silkscreen and schematic): GND, 3V3, SCL, SDA. **Not STEMMA QT compatible:** a STEMMA QT plug fits but goes in fully reversed (yellow on GND, black on SDA). Re-pin the board end to black, red, yellow, blue, left to right |
| 14 | Hardware SPI (JP1) | Working | `machine.SPI.Bus(host=1 or 2, ...)` and `machine.SPI.Device(...)`. Loopback OK on both hosts at 10 and 20 MHz, and across soft resets. Needed three driver fixes (DMA channel, transfers over 4 bytes, soft reset). Test: `tests/spi.py` |
| 15 | GPIO, UART, PWM, ADC on JP1 | Working | Loopback with JP1 pin 13 (GPIO49) jumpered to pin 11 (GPIO50): GPIO, UART1 and UART2 at 115200, PWM 10 kHz at 25%, ADC 0.00/3.40 V. Test: `tests/header_io.py` |
| 16 | USB high-speed OTG (USB3 port) | Partly | As a device it gives MicroPython's REPL (TinyUSB CDC, `303A:4001`). mpremote works on it and is the faster port for `mpremote mount`: reads up to 450 KB/s, writes up to 1.3 MB/s. But the port disappears on every reset, so it cannot be used for flashing. Host mode not tried |
| 17 | Camera (MIPI-CSI) | To do | No driver. Pinout and sensors unknown |
| 18 | JPEG and H.264 hardware codecs | Optional | Not looked at yet |

## Pins

| GPIOs | Used by |
|---|---|
| 5 | LCD reset |
| 7, 8 | I2C (touch 0x5D, codec 0x18) |
| 9, 10, 12, 13, 48 | I2S to the codec |
| 11 | Amplifier enable |
| 14 to 19 | ESP32-C6 SDIO (SD controller slot 1) |
| 23 | Backlight |
| 24, 25 | USB-Serial/JTAG |
| 26, 27 | UART1 / RS-485 (unverified) |
| 35 | BOOT button |
| 37, 38 | UART0 |
| 39 to 44 | microSD (SD controller slot 0), powered by on-chip LDO channel 4 |
| 53 | Battery voltage |
| 54 | ESP32-C6 reset |
