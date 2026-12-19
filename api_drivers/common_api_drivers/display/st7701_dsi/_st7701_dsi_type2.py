# ST7701S register setup for the Guition JC4880P443C (JC-ESP32P4-M3 module),
# 4.3" 480x800 IPS, 2-lane MIPI-DSI, RGB565. Values from ESPHome's mipi_dsi
# model "JC4880P443" (esphome/components/mipi_dsi/models/guition.py, MIT
# licence), verified on hardware. Matching DSIBus settings: 500 Mbps per
# lane, 34 MHz pixel clock, hsync 12/42/42 and vsync 2/8/166
# (pulse/back/front porch).

import time

# (command, parameters or None, delay in ms after the command)
_SEQ = (
    (0xFF, b'\x77\x01\x00\x00\x00', 0),  # Command2 off: bank 0
    (0x36, b'\x00', 0),                  # MADCTL: RGB order, no mirroring
    (0x3A, b'\x55', 0),                  # COLMOD: 16 bits per pixel (RGB565)

    (0xFF, b'\x77\x01\x00\x00\x13', 0),  # Command2 BK3
    (0xEF, b'\x08', 0),

    (0xFF, b'\x77\x01\x00\x00\x10', 0),  # Command2 BK0
    (0xC0, b'\x63\x00', 0),
    (0xC1, b'\x0D\x02', 0),
    (0xC2, b'\x10\x08', 0),
    (0xCC, b'\x10', 0),
    (0xB0, b'\x80\x09\x53\x0C\xD0\x07\x0C\x09\x09\x28\x06\xD4\x13\x69\x2B\x71', 0),  # positive gamma
    (0xB1, b'\x80\x94\x5A\x10\xD3\x06\x0A\x08\x08\x25\x03\xD3\x12\x66\x6A\x0D', 0),  # negative gamma

    (0xFF, b'\x77\x01\x00\x00\x11', 0),  # Command2 BK1
    (0xB0, b'\x5D', 0),
    (0xB1, b'\x58', 0),
    (0xB2, b'\x87', 0),
    (0xB3, b'\x80', 0),
    (0xB5, b'\x4E', 0),
    (0xB7, b'\x85', 0),
    (0xB8, b'\x21', 0),
    (0xB9, b'\x10\x1F', 0),
    (0xBB, b'\x03', 0),
    (0xBC, b'\x00', 0),
    (0xC1, b'\x78', 0),
    (0xC2, b'\x78', 0),
    (0xD0, b'\x88', 0),
    (0xE0, b'\x00\x3A\x02', 0),
    (0xE1, b'\x04\xA0\x00\xA0\x05\xA0\x00\xA0\x00\x40\x40', 0),
    (0xE2, b'\x30\x00\x40\x40\x32\xA0\x00\xA0\x00\xA0\x00\xA0\x00', 0),
    (0xE3, b'\x00\x00\x33\x33', 0),
    (0xE4, b'\x44\x44', 0),
    (0xE5, b'\x09\x2E\xA0\xA0\x0B\x30\xA0\xA0\x05\x2A\xA0\xA0\x07\x2C\xA0\xA0', 0),
    (0xE6, b'\x00\x00\x33\x33', 0),
    (0xE7, b'\x44\x44', 0),
    (0xE8, b'\x08\x2D\xA0\xA0\x0A\x2F\xA0\xA0\x04\x29\xA0\xA0\x06\x2B\xA0\xA0', 0),
    (0xEB, b'\x00\x00\x4E\x4E\x00\x00\x00', 0),
    (0xEC, b'\x08\x01', 0),
    (0xED, b'\xB0\x2B\x98\xA4\x56\x7F\xFF\xFF\xFF\xFF\xF7\x65\x4A\x89\xB2\x0B', 0),
    (0xEF, b'\x08\x08\x08\x45\x3F\x54', 0),

    (0xFF, b'\x77\x01\x00\x00\x00', 0),  # back to bank 0
    (0x11, None, 120),                   # SLPOUT, then the mandatory 120 ms
    (0x29, None, 20),                    # DISPON
)


def init(self):
    for cmd, params, delay in _SEQ:
        if params is None:
            self.set_params(cmd)
        else:
            self.set_params(cmd, params)
        if delay:
            time.sleep_ms(delay)  # NOQA
