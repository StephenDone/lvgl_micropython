# microSD card: mount, list, then write, read back and time 1 MB.
#   mpremote connect COM10 cp tests/sdtest.py :
#   mpremote connect COM10 exec "import sdtest; sdtest.run()"
#   mpremote connect COM10 exec "import sdtest; sdtest.run(width=1, freq=400000)"
# The slot is the SD controller's slot 0 (CLK 43, CMD 44, D0-D3 39-42),
# powered by the P4's on-chip LDO channel 4 (ldo=4). Slot 1 is the ESP32-C6
# link: never pass slot=1. Firmware older than the SD card fix ignores
# slot=0 and uses slot 1, which cuts the C6 off until a power cycle: do
# not run this test on it.

import machine
import os
import time


def run(width=4, freq=40_000_000, mount='/sd', size_kb=1024):
    sd = machine.SDCard(slot=0, width=width, freq=freq, ldo=4)
    try:
        sectors, sector_size = sd.info()[:2]
        print('card %.2f GB, %d-byte sectors' % (sectors / 1e9, sector_size))
        os.mount(sd, mount)
        print('files:', os.listdir(mount)[:20])
        s = os.statvfs(mount)
        print('filesystem %.2f GB, %.2f GB free' % (s[0] * s[2] / 1e9, s[0] * s[3] / 1e9))
        buf = bytes(range(256)) * 128   # 32 KB
        n = size_kb // 32
        name = mount + '/_sdtest.bin'
        t = time.ticks_ms()
        with open(name, 'wb') as f:
            for _ in range(n):
                f.write(buf)
        tw = time.ticks_diff(time.ticks_ms(), t)
        back = bytearray(len(buf))
        ok = True
        t = time.ticks_ms()
        with open(name, 'rb') as f:
            for _ in range(n):
                f.readinto(back)
                ok = ok and back == buf
        tr = time.ticks_diff(time.ticks_ms(), t)
        os.remove(name)
        kb = n * 32
        print('%d-bit at %d kHz: write %d KB/s, read %d KB/s, data %s' % (
            width, freq // 1000, kb * 1000 // tw, kb * 1000 // tr, 'OK' if ok else 'WRONG'))
    finally:
        try:
            os.umount(mount)
        except OSError:
            pass
        sd.deinit()
