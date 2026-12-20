#!/usr/bin/env bash
# Builds this lvgl_micropython checkout for the Guition JC4880P443C
# (ESP32-P4 + ESP32-C6), with the board file frozen in. Run on Linux or in
# WSL, from anywhere:
#   bash guition_jc4880p443c/build.sh
#
# Keep the checkout on the Linux filesystem: building under /mnt/c is many
# times slower.
#
# Environment overrides:
#   IDF_PATH  ESP-IDF v5.5.1 checkout with its tools installed (default
#             ~/esp-idf). Without one, make.py downloads its own copy into
#             lib/esp-idf, which takes a long time.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$HERE")"
IDF_PATH="${IDF_PATH:-$HOME/esp-idf}"

cd "$ROOT"
# lib/lvgl comes from a fork of LVGL (.gitmodules); sync clones made before
git submodule sync --quiet lib/lvgl
git submodule update --init --depth 50 lib/micropython lib/lvgl lib/pycparser

# --- ESP-IDF ---------------------------------------------------------------
# make.py reuses an exported ESP-IDF when its version is 5.5.1.
if [ -f "$IDF_PATH/export.sh" ]; then
    # shellcheck disable=SC1091
    . "$IDF_PATH/export.sh" > /dev/null
fi

# --- build -----------------------------------------------------------------
# BOARD_VARIANT=C6_WIFI  Wi-Fi/BLE via the ESP32-C6 over SDIO (esp-hosted
#                        2.7.0; the C6 must run the same version)
# --flash-size=16        the module has 16 MB
# --partition-size       a fixed app partition (0x37A000, about 100 KB more than
#                        the firmware needs) instead of make.py fitting it to the
#                        binary: every change of its size moves the filesystem
#                        behind it, which wipes it. A build that outgrows it fails
#                        with "app partition is too small"; raise it then.
# --enable-uart-repl=n   no REPL on UART0 (CN2). The upstream P4 board turns it
#                        on at 115200 baud, and every byte of REPL output then
#                        waits for that UART: about 11 KB/s on both USB ports.
#                        The USB-Serial/JTAG and USB CDC REPLs stay.
# DISPLAY, INDEV         freeze the st7701_dsi and gt911 drivers
# FROZEN_MANIFEST        freezes the board file (manifest.py)
# USER_C_MODULE          the `hosted` module (hosted/): the C6's firmware
#                        version, and updating the C6 over the esp-hosted link
# CONFIG_* (as MicroPythonOS's P4 build; needed for the MIPI-DSI scan-out):
#   PSRAM at 200 MHz and the 256 KB L2 cache with 128-byte lines. The DPI
#   DMA streams 480x800 RGB565 at ~60 Hz out of PSRAM, which the default
#   20 MHz PSRAM cannot feed. 200 MHz PSRAM is "experimental" in ESP-IDF 5.5.
python3 make.py esp32 \
    BOARD=ESP32_GENERIC_P4 BOARD_VARIANT=C6_WIFI \
    --flash-size=16 \
    --partition-size=$((0x37A000)) \
    --enable-uart-repl=n \
    DISPLAY=st7701_dsi INDEV=gt911 \
    FROZEN_MANIFEST="$HERE/manifest.py" \
    USER_C_MODULE="$HERE/hosted/micropython.cmake" \
    CONFIG_IDF_EXPERIMENTAL_FEATURES=y \
    CONFIG_SPIRAM_SPEED_200M=y \
    CONFIG_CACHE_L2_CACHE_256KB=y \
    CONFIG_CACHE_L2_CACHE_LINE_128B=y

# make.py writes the USER_C_MODULE path (absolute, so this machine's) into
# ext_mod/esp32_components.cmake, a tracked file, on every build; put it back.
git checkout -- ext_mod/esp32_components.cmake

# --- collect ---------------------------------------------------------------
BUILD_DIR="$ROOT/lib/micropython/ports/esp32/build-ESP32_GENERIC_P4-C6_WIFI"
OUT="$HERE/firmware"
mkdir -p "$OUT"
cp "$ROOT"/build/lvgl_micropy_ESP32_GENERIC_P4-C6_WIFI-16.bin "$OUT"/
cp "$BUILD_DIR/bootloader/bootloader.bin" \
   "$BUILD_DIR/partition_table/partition-table.bin" \
   "$BUILD_DIR/micropython.bin" "$OUT"/
cp "$ROOT/build/partitions.csv" "$OUT"/ 2>/dev/null || true
echo
echo "Firmware copied to $OUT:"
ls -l "$OUT"
