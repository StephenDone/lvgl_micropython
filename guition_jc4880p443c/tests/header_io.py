# GPIO, UART, PWM and ADC on the JP1 header, looped back through one jumper
# wire: join JP1 pin 13 (GPIO49, output) to pin 11 (GPIO50, input).
#   mpremote connect COM10 cp tests/header_io.py :
#   mpremote connect COM10 exec "import header_io; header_io.run()"
# Without the jumper every test reports a mismatch.

import time
from machine import ADC, PWM, UART, Pin

OUT, IN = 49, 50


def gpio():
    o = Pin(OUT, Pin.OUT)
    i = Pin(IN, Pin.IN)
    seen = []
    for v in (1, 0, 1, 0):
        o.value(v)
        time.sleep_ms(1)
        seen.append(i.value())
    print('GPIO   wrote 1010, read %s: %s' % (''.join(map(str, seen)), 'OK' if seen == [1, 0, 1, 0] else 'no match'))


def uart():
    for uid in (1, 2):
        try:
            u = UART(uid, baudrate=115200, tx=OUT, rx=IN, timeout=100)
        except Exception as e:
            print('UART%d  could not start: %r' % (uid, e))
            continue
        u.read()  # drop anything pending
        msg = b'guition uart%d loopback 0123456789' % uid
        u.write(msg)
        time.sleep_ms(20)
        back = u.read(len(msg))
        print('UART%d  115200 baud: %s' % (uid, 'OK' if back == msg else 'no match: %r' % back))
        u.deinit()


def pwm(freq=10_000, duty=0.25):
    p = PWM(Pin(OUT), freq=freq, duty_u16=int(65535 * duty))
    i = Pin(IN, Pin.IN)
    edges = [0]

    def count(_):
        edges[0] += 1

    i.irq(count, Pin.IRQ_RISING)
    time.sleep_ms(200)
    edges[0] = 0
    time.sleep_ms(1000)
    i.irq(None)
    # duty: sample the input many times
    high = sum(i.value() for _ in range(20000))
    p.deinit()
    print('PWM    %d Hz set: %d rising edges in 1 s, high %.0f%% of samples (set %.0f%%)' % (
        freq, edges[0], high / 200, duty * 100))


def adc():
    o = Pin(OUT, Pin.OUT)
    a = ADC(Pin(IN), atten=ADC.ATTN_11DB)
    res = []
    for v in (1, 0):
        o.value(v)
        time.sleep_ms(5)
        res.append(sum(a.read_uv() for _ in range(16)) / 16e6)
    print('ADC    pin high %.2f V, low %.2f V' % tuple(res))
    Pin(IN, Pin.IN)


def run():
    gpio()
    uart()
    pwm()
    adc()
