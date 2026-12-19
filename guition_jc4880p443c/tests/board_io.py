# Small on-board signals: the I2C bus, the BOOT button and the battery
# voltage.
#   mpremote connect COM10 cp tests/board_io.py :
#   mpremote connect COM10 exec "import board_io; board_io.run()"
#   mpremote connect COM10 exec "import board_io; board_io.boot_button(10)"
# i2c_scan(): the board's own bus (SDA 7, SCL 8). Expect 0x5d (GT911 touch;
# it also answers at 0x14) and 0x18 (ES8311 audio codec).
# boot_button(s): prints every press of BOOT (GPIO35, low when pressed) for
# s seconds. Do not hold BOOT during a reset: the chip then waits for a
# download.
# battery(): GPIO53 reads the battery through a 68K/100K divider, so the
# battery voltage is 1.68 times the pin voltage. With no battery fitted the
# reading means nothing: 2.9 V and 4.2 V "batteries" were seen on the same
# board.

import time
from machine import ADC, I2C, Pin


def i2c_scan():
    i2c = I2C(0, scl=Pin(8), sda=Pin(7), freq=400000)
    print('I2C devices:', [hex(a) for a in i2c.scan()])


def boot_button(seconds=10):
    pin = Pin(35, Pin.IN, Pin.PULL_UP)
    print('press BOOT within %d s (now %s)' % (seconds, 'pressed' if pin.value() == 0 else 'released'))
    last = pin.value()
    presses = 0
    t = time.ticks_ms()
    while time.ticks_diff(time.ticks_ms(), t) < seconds * 1000:
        v = pin.value()
        if v != last:
            if v == 0:
                presses += 1
                print('pressed (%d)' % presses)
            else:
                print('released')
            last = v
        time.sleep_ms(10)
    print('%d presses' % presses)


def battery(samples=16):
    adc = ADC(Pin(53), atten=ADC.ATTN_11DB)
    uv = sum(adc.read_uv() for _ in range(samples)) // samples
    print('GPIO53 %.3f V, battery %.2f V' % (uv / 1e6, uv / 1e6 * 1.68))


def run():
    i2c_scan()
    print('BOOT button:', 'pressed' if Pin(35, Pin.IN, Pin.PULL_UP).value() == 0 else 'released')
    battery()
