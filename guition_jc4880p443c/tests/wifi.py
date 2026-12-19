# Wi-Fi and Bluetooth LE through the ESP32-C6 (esp-hosted).
#   mpremote connect COM10 cp tests/wifi.py :
#   mpremote connect COM10 exec "import wifi; wifi.scan()"
#   mpremote connect COM10 exec "import wifi; wifi.ble()"
#   mpremote connect COM10 exec "import wifi; wifi.connect()"
#   mpremote connect COM10 exec "import wifi; wifi.connect(url='http://192.168.1.10:8765/blob.bin')"
# connect() reads the network name and password from wifi_config.py on the
# board (SSID = '...', PASSWORD = '...'); keep that file out of git. It
# connects, prints the address, looks up a name, and with url= times two
# HTTP downloads. A test file can be served from a PC on the same network:
#   python -m http.server 8765 --directory <folder with blob.bin>
# (on Windows, allow Python through the firewall).

import network
import socket
import time


def _wlan():
    w = network.WLAN(network.STA_IF)
    t = time.ticks_ms()
    w.active(True)
    print('active(True) in %d ms' % time.ticks_diff(time.ticks_ms(), t))
    return w


def scan():
    import binascii
    w = _wlan()
    print('MAC', binascii.hexlify(w.config('mac'), ':').decode())
    # a scan straight after the first active(True) can come back empty
    time.sleep(3)
    t = time.ticks_ms()
    nets = w.scan()
    print('%d networks in %d ms' % (len(nets), time.ticks_diff(time.ticks_ms(), t)))
    for ssid, bssid, ch, rssi, sec, hidden in sorted(nets, key=lambda n: -n[3]):
        print('  %-24s ch %2d  %4d dBm  security %d' % (ssid.decode() or '(hidden)', ch, rssi, sec))
    w.active(False)


def ble(seconds=5):
    import bluetooth
    seen = set()

    def irq(event, data):
        if event == 5:  # _IRQ_SCAN_RESULT
            seen.add(bytes(data[1]))

    b = bluetooth.BLE()
    b.irq(irq)
    t = time.ticks_ms()
    b.active(True)
    print('BLE active in %d ms' % time.ticks_diff(time.ticks_ms(), t))
    b.gap_scan(seconds * 1000, 30000, 30000)
    time.sleep(seconds + 0.5)
    print('%d devices in %d s' % (len(seen), seconds))
    b.active(False)


def _get(url, bufsize=16384):
    _, _, host, path = url.split('/', 3)
    host, _, port = host.partition(':')
    s = socket.socket()
    s.connect(socket.getaddrinfo(host, int(port or 80))[0][-1])
    s.send(b'GET /%s HTTP/1.0\r\nHost: %s\r\n\r\n' % (path.encode(), host.encode()))
    buf = bytearray(bufsize)
    n = 0
    status = None
    t = time.ticks_us()
    while True:
        k = s.readinto(buf)
        if not k:
            break
        if status is None:
            status = bytes(buf[:12])
        n += k
    dt = time.ticks_diff(time.ticks_us(), t)
    s.close()
    return status, n, dt


def connect(url=None, timeout_s=20):
    import wifi_config
    w = _wlan()
    t = time.ticks_ms()
    w.connect(wifi_config.SSID, wifi_config.PASSWORD)
    while not w.isconnected():
        if time.ticks_diff(time.ticks_ms(), t) > timeout_s * 1000:
            print('not connected after %d s, status %d' % (timeout_s, w.status()))
            w.active(False)
            return
        time.sleep_ms(50)
    print('connected to %r in %d ms' % (wifi_config.SSID, time.ticks_diff(time.ticks_ms(), t)))
    ip, mask, gw, dns = w.ifconfig()
    print('ip', ip, 'gateway', gw, 'dns', dns, 'signal', w.status('rssi'), 'dBm')
    t = time.ticks_ms()
    addr = socket.getaddrinfo('micropython.org', 80)[0][-1]
    print('micropython.org is', addr, '(%d ms)' % time.ticks_diff(time.ticks_ms(), t))
    if url:
        for i in range(2):
            status, n, dt = _get(url)
            print('download %d: %s %d bytes in %d ms = %.2f MB/s' % (i + 1, status, n, dt // 1000, n / dt))
    w.disconnect()
    w.active(False)
