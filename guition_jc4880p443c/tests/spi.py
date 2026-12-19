# Hardware SPI loopback on the JP1 header. Join JP1 pin 13 (GPIO49, MOSI)
# to pin 11 (GPIO50, MISO) with a jumper wire; SCK is pin 9 (GPIO51) and CS
# pin 7 (GPIO52).
#   mpremote connect COM10 cp tests/spi.py :
#   mpremote connect COM10 exec "import spi; spi.run()"
# lvgl_micropython has its own SPI API: machine.SPI.Bus (host 1 = SPI2,
# host 2 = SPI3) and machine.SPI.Device. Without the jumper the bus still
# starts, but the bytes read back do not match.

import machine

SCK, MOSI, MISO, CS = 51, 49, 50, 52


def run(freq=10_000_000):
    tx = bytes(range(256))
    for host in (1, 2):
        try:
            bus = machine.SPI.Bus(host=host, sck=SCK, mosi=MOSI, miso=MISO)
            dev = machine.SPI.Device(spi_bus=bus, freq=freq, cs=CS)
        except Exception as e:
            print('SPI host %d: could not start: %r' % (host, e))
            continue
        rx = bytearray(len(tx))
        dev.write_readinto(tx, rx)
        print('SPI host %d at %d Hz: loopback %s' % (host, freq, 'OK' if rx == tx else 'no match (jumper fitted?)'))
        dev.deinit()  # the last device going also releases the bus (Bus has no deinit)
