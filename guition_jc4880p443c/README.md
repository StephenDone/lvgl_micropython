# Guition JC4880P443C

This branch of lvgl_micropython (MicroPython 1.27 + LVGL 9.4) runs on the Guition JC4880P443C:

- ESP32-P4 (rev v1.3), with an ESP32-C6 for Wi-Fi and Bluetooth
- 4.3" 480x800 IPS panel with an ST7701S controller on 2-lane MIPI-DSI
- GT911 touch controller

Upstream lvgl_micropython builds for the ESP32-P4, but it cannot drive a MIPI-DSI panel. Its `dsi_bus.c` is an unfinished draft that is not compiled, and it has no ST7701 driver for DSI (upstream issue [#518](https://github.com/lvgl-micropython/lvgl_micropython/issues/518)). This branch adds both and fixes the other problems found on the way.

This folder holds:

| File | What it is |
|---|---|
| [build.sh](build.sh) | Builds the firmware from this checkout |
| [manifest.py](manifest.py) | Freezes the board file into the firmware |
| [guition_jc4880p443c.py](guition_jc4880p443c.py) | Board file: display, touch and backlight setup |
| [demo.py](demo.py) | Test screen: a button, a slider, the last touch position, and a spinner, run by `board.VsyncHandler` |
| [hosted/](hosted/) | The `hosted` C module (ESP32-C6 firmware version and update), built in by build.sh |
| [PERIPHERALS.md](PERIPHERALS.md) | Checklist of the board's peripherals: what works, how to use it, and the pins |
| [tests/](tests/) | Test scripts; see [Tests](#tests) |

## Changes from upstream

The branch starts at upstream `main` (`d2d2646`, June 2026). The commits come in this order.

**Fixes to upstream code:**

1. **builder:** a missing comma in the 8 MB flash board list. It gave the ESP32-P4 a default flash size of 4 MB.
2. **builder:** frozen native code now links on RISC-V. This fix is by Bitcoin3us, applied as a builder step that patches `lib/micropython`.
3. **lcd_bus:** flush-ready is signalled from C in the DMA-done interrupt, and the Python ISR callback path is hardened (`lcd_bus.FlushReadyCallback`). By Bitcoin3us, cherry-picked from MicroPythonOS.
4. **task_handler:** LVGL time now comes from a single elapsed-time source. Before, it ran up to 2x fast. By Bitcoin3us.
5. **task_handler:** the main thread keeps a share of the CPU under heavy UI load. By Bitcoin3us.
6. **lvgl:** LVGL's global state is reset on soft reset. Without this, LVGL crashed after Ctrl-D. The reset also clears the callback depth count, which could stop `TaskHandler` for good.
7. **gt911:** the touch resolution is read from the configuration block. The registers used before do not hold it on this controller.

**MIPI-DSI support:**

8. **lcd_bus:** `DSIBus`, a MIPI-DSI video-mode bus. By Bitcoin3us, cherry-picked from MicroPythonOS, as are 9 to 11.
9. **lcd_bus:** DSIBus rotation through the PPA. By Bitcoin3us.
10. **lcd_bus:** `dsi_bus.h` is included only on ESP-IDF builds. By Bitcoin3us.
11. **lcd_bus:** ESP-IDF picks the MIPI-DSI PHY PLL reference clock. By Thomas Farstrike.
12. Credit lines for the DSIBus authors.
13. **builder:** the TOML reader recognises `DSIBus`.
14. **lcd_bus:** the DSI bus is released on soft reset, so `DSIBus()` works again after Ctrl-D.
15. **st7701_dsi:** a new display driver, adapted from MicroPythonOS. Type 1 is the Waveshare ESP32-P4 4.3" panel.
16. **st7701_dsi:** type 2, the Guition JC4880P443C panel (register values from ESPHome).
17. **DSIBus:** partial (smaller than screen) frame buffers.
18. **DSIBus:** LVGL's DIRECT render mode.
19. **DSIBus:** the last flush of an update returns only after the buffer swap. This fixes corruption in FULL mode.
20. **DSIBus:** triple buffering.
21. **This folder:** board file, build script, demo and tests (version 1, tag `guition-p4-v1`).

**Performance:**

22. **lvgl:** `lib/lvgl` now points at a fork of LVGL 9.4.0 ([StephenDone/lvgl](https://github.com/StephenDone/lvgl), branch `guition-p4`), which fixes the ESP32-P4's PPA fill unit. `lv_conf.h` turns the unit on for chips with a PPA, so large opaque fills, such as screen backgrounds, are done by the PPA instead of the CPU.
23. **lvgl:** LVGL renders with two software draw threads, one per core, on dual-core ESP-IDF chips (`LV_OS_FREERTOS`, `LV_DRAW_SW_DRAW_UNIT_CNT` 2). A busy 480x800 screen draws in 22 ms instead of 34. The threads run at the priority of MicroPython's task: at LVGL's default, higher priority, all the drawing ended up on one thread. Allocations made by the threads go to the C heap, not MicroPython's, and a soft reset stops the threads. The LVGL fork gains a fix so that the PPA does not fill while a draw thread is drawing into the same layer: that left stripes of stale pixels.
24. **DSIBus:** a panel refresh counter and frame-swap log, to measure frame pacing at the panel instead of inferring it from LVGL's render times. `get_refresh_count()` returns the number of refreshes, the `ticks_us` time of the latest one, and the number of frames flushed. `refresh_log(n)` logs the next `n` buffer swaps, and `refresh_log()` returns them.
25. **This folder:** build.sh uses a fixed app partition, so firmware updates keep the filesystem.
26. **This folder:** `board.VsyncHandler` runs LVGL once per panel refresh, and `board.init(refresh_hz=...)` sets the panel's refresh rate.
27. **This folder:** new defaults: DIRECT render mode, double buffering, 50 Hz (version 2, tag `guition-p4-v2`).

**Later fixes:**

28. **lvgl:** LVGL's mutexes are deleted on soft reset. Before, each soft reset lost 444 bytes of internal RAM.
29. **SDCard:** `machine.SDCard` uses the SD/MMC slot it is given; before, it always used slot 1, which on this board is the C6's Wi-Fi link. A new `ldo=` argument powers the card from one of the chip's on-chip LDO channels. Both follow upstream MicroPython.
30. **SPI:** `machine.SPI.Bus` works on the ESP32-P4. Three fixes: the P4 gets an automatically chosen DMA channel; transfers longer than 4 bytes no longer hang; and the buses are released on soft reset, so a second `SPI.Bus()` after Ctrl-D no longer crashes.
31. **This folder:** peripheral checklist and test scripts for the SD card, SPI, audio, Wi-Fi, header I/O and soft-reset RAM.
32. **This folder:** the `hosted` module, built in with `USER_C_MODULE`: the C6's firmware version, and updating the C6 over the esp-hosted link. By Bitcoin3us, from MicroPythonOS.
33. **Build:** no REPL on UART0 (`--enable-uart-repl=n`). The upstream P4 board runs one at 115200 baud, and all REPL output waited for it, so both USB ports were held to about 11 KB/s. Writes to an `mpremote mount` now reach 577 KB/s on the USB-Serial/JTAG port and 1.3 MB/s on the high-speed USB port.

## Building

You need Linux or WSL (Ubuntu), and ESP-IDF **v5.5.1** at `~/esp-idf` with the ESP32-P4 tools installed (`./install.sh esp32p4`). If ESP-IDF is somewhere else, set `IDF_PATH`. With any other version, or none, `make.py` downloads and installs its own copy, which takes a long time.

```
git clone -b guition-p4 https://github.com/StephenDone/lvgl_micropython
bash lvgl_micropython/guition_jc4880p443c/build.sh
```

Keep the checkout on the Linux filesystem. Under `/mnt/c` the build is many times slower.

build.sh fetches the `lib/micropython`, `lib/lvgl` and `lib/pycparser` submodules (`lib/lvgl` from the LVGL fork; build.sh also updates the URL in a clone made before the switch), sources ESP-IDF, runs `make.py`, and copies the results into `firmware/` in this folder:

```
python3 make.py esp32 \
    BOARD=ESP32_GENERIC_P4 BOARD_VARIANT=C6_WIFI \
    --flash-size=16 \
    --partition-size=$((0x37A000)) \
    --enable-uart-repl=n \
    DISPLAY=st7701_dsi INDEV=gt911 \
    FROZEN_MANIFEST=guition_jc4880p443c/manifest.py \
    USER_C_MODULE=$PWD/guition_jc4880p443c/hosted/micropython.cmake \
    CONFIG_IDF_EXPERIMENTAL_FEATURES=y \
    CONFIG_SPIRAM_SPEED_200M=y \
    CONFIG_CACHE_L2_CACHE_256KB=y \
    CONFIG_CACHE_L2_CACHE_LINE_128B=y
```

| Option | Why |
|---|---|
| `BOARD=ESP32_GENERIC_P4 BOARD_VARIANT=C6_WIFI` | Wi-Fi and Bluetooth through the C6 over SDIO, using esp-hosted 2.7.0 |
| `--flash-size=16` | The module has 16 MB of flash. `make.py` makes one app partition and a FAT `vfs` partition that fills the rest. |
| `--enable-uart-repl=n` | No REPL on UART0 (CN2). The upstream P4 board turns one on at 115200 baud, and every byte of REPL output then waits for that UART, which holds both USB ports to about 11 KB/s. The REPLs on the two USB ports stay, and UART0 is free for `machine.UART(0)`. |
| `--partition-size` | A fixed app partition of 0x37A000 bytes, about 100 KB more than the firmware needs. Without it, `make.py` fits the partition to the app, and every change in size moves the filesystem behind it, which wipes the filesystem. A build that outgrows the partition fails with "app partition is too small"; raise the size then. |
| `DISPLAY=st7701_dsi INDEV=gt911` | Freezes the display and touch drivers |
| `FROZEN_MANIFEST` | Freezes the board file |
| `USER_C_MODULE` | Builds in the `hosted` module. `make.py` writes this path into `ext_mod/esp32_components.cmake`, a tracked file; build.sh restores that file afterwards. |
| `CONFIG_SPIRAM_SPEED_200M`, `CONFIG_IDF_EXPERIMENTAL_FEATURES` | The DPI DMA reads 480x800 RGB565 from PSRAM continuously (about 46 MB/s at 60 Hz). PSRAM at the default 20 MHz cannot keep up. ESP-IDF 5.5 marks 200 MHz as experimental, so the experimental option must be on too. |
| `CONFIG_CACHE_L2_CACHE_256KB`, `CONFIG_CACHE_L2_CACHE_LINE_128B` | The same cache setup as Espressif's and Waveshare's P4 display examples |

The build has worked if build.sh ends with "Firmware copied to ...".

The build patches `lib/micropython` (the `update_*` steps in `builder/esp32.py`), so that submodule shows as modified afterwards. This happens on every lvgl_micropython build.

## Flashing

> **Warning:** `erase-flash` wipes the whole flash, including any previous firmware and its filesystem. The C6 is not touched.

From `firmware/`:

```
python -m esptool --chip esp32p4 --port COM10 erase-flash
python -m esptool --chip esp32p4 --port COM10 -b 921600 write-flash 0x0 lvgl_micropy_ESP32_GENERIC_P4-C6_WIFI-16.bin
```

The merged image holds the bootloader, the partition table and the app. On first boot MicroPython formats the `vfs` partition. The REPL is on both USB ports, not on UART0. The P4's USB-Serial/JTAG port showed up as COM10 here, and the high-speed USB port as COM13. COM13 is faster for `mpremote mount` (reads up to 450 KB/s against 30 KB/s), but it disappears on every reset and cannot flash.

To update without erasing, write only the merged image. The app partition has a fixed size, so the filesystem is kept. Coming from firmware with a different partition table, such as version 1 of this branch, the `vfs` partition moves and is formatted on the next boot; copy your files to the board again then.

## Using it

The board file is frozen into the firmware, so `import guition_jc4880p443c` works straight away.

```python
import lvgl as lv
import guition_jc4880p443c as board

display, indev = board.init()          # portrait 480x800; rotation=90 for landscape 800x480
lv.label(lv.screen_active()).set_text('hello')
h = board.VsyncHandler()               # one LVGL pass per panel refresh
```

To run the demo:

```
python -m mpremote connect COM10 cp demo.py :
python -m mpremote connect COM10 exec "import demo" repl
```

To start it on every boot, copy it as `main.py` instead. To try changes to the board file without rebuilding, copy it to the board: a file on the filesystem is imported in place of the frozen one.

`board.init()` takes these arguments:

| Argument | Default | Meaning |
|---|---|---|
| `rotation` | `0` | 0 or 180 for portrait, 90 or 270 for landscape |
| `touch` | `True` | Set up the GT911 |
| `buffers` | `'direct'` | `'full'`, `'direct'` or `'partial'`. See [Frame buffers](#frame-buffers). |
| `triple` | `False` | Add a third screen-sized buffer (with `'full'` or `'direct'` at rotation 0) |
| `refresh_ms` | `10` | Period of LVGL's display refresh timer and animation timer |
| `refresh_hz` | `50` | The panel's refresh rate in Hz, 10 to 61. `None` gives the native 61 Hz. See [Running LVGL](#running-lvgl). |

`board.init()` runs once per boot. To run it again, soft reset first (Ctrl-D, or `mpremote soft-reset`): the soft reset releases the DSI bus. `mpremote exec` and `run` also soft-reset first, which stops a running UI. Use `mpremote resume exec ...` to talk to a running UI without stopping it.

`refresh_ms` defaults to 10 because LVGL's default of 33 ms (`LV_DEF_REFR_PERIOD`) caps animation at 30 fps.

### Running LVGL

`board.VsyncHandler()` runs LVGL once per panel refresh, in place of `task_handler.TaskHandler`. It uses the DSI bus's refresh counter. After each refresh it advances LVGL's clock by the measured time since the previous refresh, then runs one LVGL pass. So every frame starts just after a refresh, and animations move by the same amount on every refresh. LVGL runs from a timer callback between Python bytecodes, as with `TaskHandler`, so application code can call LVGL directly.

A screen that LVGL cannot draw within one refresh would show some frames for one refresh and others for two, which looks like judder. There are two remedies:

- **`refresh_hz`:** run the panel a little slower than the frame rate LVGL can sustain. The board default of 50 Hz leaves 20 ms per frame. The pixel clock and the visible picture timing stay the same; the board file adds blank lines to the vertical front porch.
- **`refreshes_per_frame`:** start a frame only on every n-th refresh. For example, `VsyncHandler(refreshes_per_frame=2)` gives a steady 25 fps at 50 Hz. The setting can be changed at any time, also from LVGL callbacks, for example to 2 for a full-screen slide only. The `VsyncHandler` docstring has an example.

At 50 Hz, simple screens such as the demo run at 50 fps. A busy screen (4 buttons, 20 labels and 4 sliders, `tear.run(busy=True)`) sliding across the whole screen needs 2 refreshes per frame, a steady 25 fps.

`task_handler.TaskHandler(duration=2)` still works, but its passes drift against the panel's refreshes, so animations judder. Use a short `duration`: with the default 33 ms, the 10 ms refresh timer always runs late.

### Frame buffers

| `buffers=` | LVGL buffers | How the panel gets the picture |
|---|---|---|
| `'full'` | 2 screen-sized buffers in PSRAM (2 x 768000 bytes), FULL render mode | At rotation 0, LVGL draws straight into the panel's frame buffers and they swap at the next frame: no copy and no tearing. Every update redraws the whole screen. |
| `'direct'` (default) | The same buffers, DIRECT render mode | The same as `'full'`, but LVGL redraws only the changed areas, then copies them to the other buffer after the swap |
| `'partial'` | The display framework's default: 2 buffers of 1/10 screen (76800 bytes each) | The panel keeps one frame buffer of its own. Each changed area is copied into it while it is being scanned out, so fast changes can tear. Uses about 0.6 MB less PSRAM, but takes internal RAM. |

With `triple=True`, a third screen-sized buffer lets LVGL render the next update while the last one waits for the panel's next frame. A full-screen update takes longer than one panel frame, so with two buffers and TaskHandler a full-screen animation reaches 30 fps at most. It is off by default: with `VsyncHandler` pacing LVGL, double buffering is as smooth, with less latency.

Rotated (90, 180 or 270), the P4's PPA rotates the picture into the panel's frame buffer: the whole frame with `'full'`/`'direct'`, or each changed area with `'partial'`. The rotation is fixed for the session, and `triple` is ignored.

### DSI settings

| Setting | Value |
|---|---|
| Lanes, lane rate | 2 lanes, `freq=500` Mbps |
| Pixel clock | `dpi_clock_freq=34` MHz. ESP-IDF divides 240 MHz by 7, giving 34.29 MHz. |
| Horizontal sync pulse / back porch / front porch | 12 / 42 / 42 |
| Vertical sync pulse / back porch / front porch | 2 / 8 / 166 for the native 61 Hz. A lower `refresh_hz` lengthens the front porch. |
| DSI PHY power | `phy_ldo_channel=3`, `phy_ldo_voltage_mv=2500` |
| Panel reset | GPIO5, active low |
| Backlight | GPIO23, active high, on/off only |
| Touch | GT911 on I2C0 (SDA 7, SCL 8), address 0x5D |

The GT911 also answers at 0x14 with the same identity, so it is one chip at two addresses. The board file creates the GT911 without `startup_rotation`, because LVGL already rotates pointer input to match the display. Passing it too would rotate every touch twice.

## Wi-Fi and Bluetooth

`network.WLAN` and `bluetooth.BLE` come from MicroPython's stock `C6_WIFI` variant and work through the C6 over esp-hosted 2.7.0. The esp-hosted firmware on the C6 must be the same version.

MicroPython's host never asks the C6 to start its Bluetooth controller, so BLE also needs C6 firmware that starts the controller at boot. Right after the first `active(True)`, a Wi-Fi scan returns an empty list; wait about 2 s first.

The `hosted` module (from MicroPythonOS, in [hosted/](hosted/)) reads the versions on both sides of the link and can update the C6's firmware over it, with no wiring:

| Function | What it does |
|---|---|
| `hosted.host_version()` | The esp-hosted version built into this firmware: `(2, 7, 0)` |
| `hosted.coprocessor_version()` | The version the C6 reports. The link must be up: call `network.WLAN(network.STA_IF).active(True)` first, or it raises `OSError` (ESP_FAIL). |
| `hosted.ota_begin()`, `ota_write(buf)`, `ota_end()`, `ota_activate()` | Stream a new C6 firmware image and switch to it; `ota_activate()` restarts the C6 |

## SD card

The microSD slot is on the SD controller's slot 0, and the card is powered by the chip's on-chip LDO channel 4:

```python
import machine, os
sd = machine.SDCard(slot=0, width=4, freq=40_000_000, ldo=4)
os.mount(sd, '/sd')
```

Never use `slot=1`: that slot is the C6's SDIO link, and using it cuts off Wi-Fi and Bluetooth until a power cycle. 4-bit at 40 MHz reads at about 2.1 MB/s and writes at about 0.65 MB/s through the FAT filesystem.

## SPI

lvgl_micropython has its own SPI API: `machine.SPI.Bus` and `machine.SPI.Device`, not `machine.SPI(...)`. Hosts 1 and 2 (SPI2 and SPI3) are both free; the JP1 header has spare GPIOs for them.

```python
bus = machine.SPI.Bus(host=1, sck=51, mosi=49, miso=50)
dev = machine.SPI.Device(spi_bus=bus, freq=10_000_000, cs=52)
dev.write_readinto(tx, rx)
dev.deinit()    # the last device going also releases the bus
```

## Audio

The ES8311 codec is on the touch I2C bus at 0x18. The NS4150 amplifier drives the speaker connector (CN1), and the onboard microphone feeds the codec. [tests/audio.py](tests/audio.py) sets up the codec in Python and plays a tone or a WAV file, or records from the microphone. Pins: I2S MCLK 13, BCLK 12, LRCK 10, data to the codec 9, data from the codec 48, amplifier enable 11. MicroPython's `machine.I2S` cannot drive an MCLK pin on the ESP32, so the script makes MCLK with PWM at 256 times the sample rate.

## Tests

Copy a script to the board and run it, for example:

```
python -m mpremote connect COM10 cp tests/sdtest.py :
python -m mpremote connect COM10 exec "import sdtest; sdtest.run()"
```

Each script's header gives its options.

| Script | What it tests |
|---|---|
| `tear.py` | Tearing, with moving vertical edges |
| `bench.py` | Update benchmark |
| `prof.py` | Frame-time profile |
| `jitter.py` | Animation smoothness, measured at the panel |
| `leak.py` | Internal RAM across soft resets |
| `wifi.py` | Wi-Fi scan, BLE scan, and connecting and downloading. Reads the network name and password from `wifi_config.py` on the board |
| `sdtest.py` | SD card: mount, list, and timed 1 MB write and read-back |
| `spi.py` | SPI loopback on both hosts; needs a jumper from JP1 pin 13 to pin 11 |
| `header_io.py` | GPIO, UART, PWM and ADC loopback; the same jumper |
| `board_io.py` | I2C scan, BOOT button and battery voltage |
| `audio.py` | Tone, WAV playback and microphone recording |

## Board configuration in TOML

lvgl_micropython can describe a board in a TOML file (`make.py --toml=...`, see `custom_board_and_toml_examples/`) instead of a board file. The TOML reader now recognises `DSIBus`. However, a TOML file cannot keep the result of a call such as `bus.allocate_framebuffer(...)`. Without that, it can only use the framework's default (partial) buffers, not the zero-copy ones. This build uses the board file.

## Not covered

- **Audio in the board file.** The ES8311 setup is in a test script ([tests/audio.py](tests/audio.py)), not yet in the board file.
- **Backlight dimming.** GPIO23 is a plain enable, so `board.backlight()` is on or off.
- See [PERIPHERALS.md](PERIPHERALS.md) for the peripherals not yet tested.

## Credits

- lvgl_micropython: Kevin Schlosser and contributors, https://github.com/lvgl-micropython/lvgl_micropython
- DSIBus, the flush-ready callback, the task_handler fixes and the RISC-V frozen-code fix: Bitcoin3us and Thomas Farstrike, in MicroPythonOS's fork, https://github.com/MicroPythonOS/lvgl_micropython
- The `hosted` module: Bitcoin3us, in MicroPythonOS, https://github.com/MicroPythonOS/MicroPythonOS (MIT licence)
- st7701_dsi driver: adapted from MicroPythonOS
- LVGL PPA fill fixes: in the LVGL fork, https://github.com/StephenDone/lvgl (branch `guition-p4`)
- Guition panel register values and timing: ESPHome's `JC4880P443` model, https://github.com/esphome/esphome/blob/dev/esphome/components/mipi_dsi/models/guition.py (MIT licence)
- Waveshare panel register values (type 1): Waveshare's ESP32-P4-WIFI6-Touch-LCD-4.3 BSP, as used by MicroPythonOS
