# Speaker test: ES8311 codec -> NS4150 amplifier -> speaker connector (CN1).
#   mpremote connect COM10 cp tests/audio.py :
#   mpremote connect COM10 exec "import audio; audio.tone()"
#   mpremote connect COM10 exec "import audio; audio.tone(freq=1000, volume=70, seconds=2)"
#   mpremote connect COM10 exec "import audio; audio.play('/sd/test.wav')"
# tone(freq, volume, seconds, level): a sine wave. volume is the codec's DAC
# volume in percent (about 0.5 dB a step, 75 = 0 dB); level is the sample
# amplitude as a fraction of full scale.
# play(path, volume, gain=1): a WAV file, 16-bit PCM, mono or stereo, any
# rate. gain multiplies the samples, for quiet recordings; seconds plays
# only the start.
# record(seconds, save=None): records from the onboard microphone, prints
# the levels, plays it back; save='rec.wav' also writes it to a file.
#   mpremote connect COM10 exec "import audio; audio.record(3)"
#
# Pins: I2S MCLK 13, BCLK 12, LRCK 10, data to the codec 9; amplifier enable
# GPIO11 (high = on); codec at 0x18 on the board's I2C bus (SDA 7, SCL 8).
# This firmware's machine.I2S cannot drive an MCLK pin, so MCLK comes from
# PWM at 256 x the sample rate, as MicroPythonOS does on this board.
#
# The codec register sequence follows MicroPythonOS's ES8311 driver
# (drivers/codec/es8311.py, by the MicroPythonOS authors Bitcoin3us and
# Thomas Farstrike), itself taken from Espressif's es8311 reference driver.

import math
import time
from array import array
from machine import I2C, I2S, PWM, Pin

ADDR = 0x18
RATE = 16000


def _wr(i2c, reg, val):
    i2c.writeto_mem(ADDR, reg, bytes([val]))


def _rd(i2c, reg):
    return i2c.readfrom_mem(ADDR, reg, 1)[0]


def codec_init(i2c, volume):
    _wr(i2c, 0x00, 0x1F)  # reset
    time.sleep_ms(20)
    _wr(i2c, 0x00, 0x00)
    _wr(i2c, 0x00, 0x80)  # power on
    _wr(i2c, 0x01, 0x3F)  # all clocks on, MCLK from the MCLK pin
    _wr(i2c, 0x02, 0x00)  # pre-divide 1, pre-multiply 1
    _wr(i2c, 0x03, 0x10)  # ADC oversampling
    _wr(i2c, 0x04, 0x10)  # DAC oversampling
    _wr(i2c, 0x05, 0x00)  # ADC and DAC clock dividers 1
    _wr(i2c, 0x06, 0x03)  # BCLK = MCLK / 4
    _wr(i2c, 0x07, 0x00)  # LRCK = MCLK / 256
    _wr(i2c, 0x08, 0xFF)
    _wr(i2c, 0x09, 0x0C)  # DAC data in: I2S, 16 bit, codec is the slave
    _wr(i2c, 0x0A, 0x0C)  # ADC data out: the same
    _wr(i2c, 0x0D, 0x01)  # analog power up
    _wr(i2c, 0x0E, 0x02)  # PGA and ADC modulator on
    _wr(i2c, 0x12, 0x00)  # DAC power up
    _wr(i2c, 0x13, 0x10)  # output driver on
    _wr(i2c, 0x14, 0x1A)  # analog mic in, PGA gain
    _wr(i2c, 0x16, 0x04)  # ADC digital gain
    _wr(i2c, 0x17, 0xC8)  # ADC volume
    _wr(i2c, 0x1C, 0x6A)  # ADC EQ bypass, DC offset cancel
    set_volume(i2c, volume)
    _wr(i2c, 0x37, 0x08)  # DAC EQ bypass
    mute(i2c, True)


def set_volume(i2c, percent):
    percent = max(0, min(100, percent))
    _wr(i2c, 0x32, 0 if percent == 0 else percent * 256 // 100 - 1)


def mute(i2c, on):
    v = _rd(i2c, 0x31)
    _wr(i2c, 0x31, (v | 0x60) if on else (v & ~0x60))


class _Out:
    # MCLK, codec, I2S and amplifier on; close() turns them off again.
    def __init__(self, rate, channels, volume):
        self.pa = Pin(11, Pin.OUT, value=0)
        self.i2c = I2C(0, scl=Pin(8), sda=Pin(7), freq=400000)
        self.mclk = PWM(Pin(13), freq=rate * 256, duty_u16=32768)
        self.i2s = None
        try:
            codec_init(self.i2c, volume)
            self.i2s = I2S(0, sck=Pin(12), ws=Pin(10), sd=Pin(9), mode=I2S.TX,
                           bits=16, format=I2S.MONO if channels == 1 else I2S.STEREO,
                           rate=rate, ibuf=16000)
            self.i2s.write(bytearray(2000))  # clocks running, silence first
            mute(self.i2c, False)
            self.pa.value(1)
            time.sleep_ms(10)
        except:
            self.close()
            raise

    def write(self, buf):
        self.i2s.write(buf)

    def close(self):
        if self.i2s:
            try:
                self.i2s.write(bytearray(16000))  # let the queued audio play out
            except OSError:
                pass
        try:
            mute(self.i2c, True)
            time.sleep_ms(20)
        except OSError:
            pass
        self.pa.value(0)
        if self.i2s:
            self.i2s.deinit()
        self.mclk.deinit()


def _gcd(a, b):
    while b:
        a, b = b, a % b
    return a


def _sine(freq, level):
    # Whole cycles only, so the buffer loops without a click.
    n = RATE // _gcd(RATE, freq)
    while n < 256:
        n *= 2
    buf = bytearray(n * 4)  # 16-bit stereo, the same sample left and right
    amp = int(32767 * level)
    for i in range(n):
        s = int(amp * math.sin(2 * math.pi * freq * i / RATE))
        buf[4 * i] = buf[4 * i + 2] = s & 0xFF
        buf[4 * i + 1] = buf[4 * i + 3] = (s >> 8) & 0xFF
    return buf


def tone(freq=500, volume=60, seconds=2, level=0.25):
    out = _Out(RATE, 2, volume)
    try:
        buf = _sine(freq, level)
        t0 = time.ticks_ms()
        while time.ticks_diff(time.ticks_ms(), t0) < seconds * 1000:
            out.write(buf)
    finally:
        out.close()
    print('tone %d Hz, volume %d%%, level %.2f, %.1f s' % (freq, volume, level, seconds))


def _u16(b, i):
    return b[i] | (b[i + 1] << 8)


def _u32(b, i):
    return _u16(b, i) | (_u16(b, i + 2) << 16)


def wav_info(f):
    # Returns (rate, channels, bits, data_bytes) and leaves f at the samples.
    riff = f.read(12)
    if riff[0:4] != b'RIFF' or riff[8:12] != b'WAVE':
        raise ValueError('not a WAV file')
    fmt = None
    while True:
        h = f.read(8)
        if len(h) < 8:
            raise ValueError('no data chunk')
        size = _u32(h, 4)
        if h[0:4] == b'data':
            if fmt is None:
                raise ValueError('data chunk before fmt chunk')
            return fmt + (size,)
        d = f.read(size + (size & 1))
        if h[0:4] == b'fmt ':
            tag = _u16(d, 0)
            if tag == 0xFFFE:  # WAVE_FORMAT_EXTENSIBLE: the real tag is in the GUID
                tag = _u16(d, 24)
            fmt = (_u32(d, 4), _u16(d, 2), _u16(d, 14))
            if tag != 1 or fmt[2] != 16 or fmt[1] not in (1, 2):
                raise ValueError('only 16-bit PCM, mono or stereo: this is format %d, %d bit, %d channels'
                                 % (tag, fmt[2], fmt[1]))


def _levels(buf):
    # Peak and RMS of the left and right channels of 16-bit stereo samples.
    a = array('h', buf)
    out = []
    for ch in (0, 1):
        peak = 0
        sq = 0
        n = 0
        for i in range(ch, len(a), 8):  # every 4th frame is plenty
            v = a[i]
            if v < 0:
                v = -v
            if v > peak:
                peak = v
            sq += v * v
            n += 1
        out.append((peak, int(math.sqrt(sq / n)) if n else 0))
    return out


def record(seconds=3, rate=RATE, volume=60, playback=True, save=None):
    # Records from the onboard microphone (into the codec, out on GPIO48),
    # reports the levels, then plays the recording back. Speak, clap or tap
    # near the board while it records.
    i2c = I2C(0, scl=Pin(8), sda=Pin(7), freq=400000)
    Pin(11, Pin.OUT, value=0)  # amplifier off while recording
    mclk = PWM(Pin(13), freq=rate * 256, duty_u16=32768)
    i2s = None
    buf = bytearray(seconds * rate * 4)
    try:
        codec_init(i2c, volume)
        i2s = I2S(0, sck=Pin(12), ws=Pin(10), sd=Pin(48), mode=I2S.RX,
                  bits=16, format=I2S.STEREO, rate=rate, ibuf=16000)
        junk = bytearray(rate // 5 * 4)  # 0.2 s to let the ADC settle
        i2s.readinto(junk)
        print('recording %d s...' % seconds)
        mv = memoryview(buf)
        got = 0
        while got < len(buf):
            got += i2s.readinto(mv[got:])
        print('done')
    finally:
        if i2s:
            i2s.deinit()
        mclk.deinit()
    (lp, lr), (rp, rr) = _levels(buf)
    print('left  peak %5d  rms %5d' % (lp, lr))
    print('right peak %5d  rms %5d' % (rp, rr))
    ch = 0 if lr >= rr else 1
    st = array('h', buf)
    m = array('h', bytearray(len(buf) // 2))
    for i in range(len(m)):
        m[i] = st[2 * i + ch]
    mono = bytearray(m)
    if save:
        _save_wav(save, mono, rate)
        print('saved', save)
    if playback:
        # Scaled so the loudest moment is about a quarter of full scale: the
        # raw recording is too quiet to hear.
        g = max(1, 8000 // max(lp, rp, 1))
        print('playing back the %s channel, gain %d' % (('left', 'right')[ch], g))
        out = _Out(rate, 1, volume)
        try:
            out.write(_amplify(mono, len(mono), g) if g > 1 else mono)
        finally:
            out.close()
    return mono


def _save_wav(path, data, rate, channels=1):
    def u16(v):
        return bytes((v & 0xFF, v >> 8 & 0xFF))

    def u32(v):
        return u16(v & 0xFFFF) + u16(v >> 16)

    with open(path, 'wb') as f:
        f.write(b'RIFF' + u32(36 + len(data)) + b'WAVEfmt ' + u32(16) + u16(1) + u16(channels)
                + u32(rate) + u32(rate * channels * 2) + u16(channels * 2) + u16(16)
                + b'data' + u32(len(data)))
        f.write(data)


def _amplify(buf, n, gain):
    a = array('h', buf)
    for i in range(n // 2):
        v = a[i] * gain
        a[i] = 32767 if v > 32767 else (-32768 if v < -32768 else v)
    return bytearray(a)


def play(path, volume=60, gain=1, seconds=None):
    # gain: whole-number multiplier on the samples (with clipping), for quiet
    # recordings. seconds: stop after this much (None plays it all).
    with open(path, 'rb') as f:
        rate, channels, bits, size = wav_info(f)
        print('%s: %d Hz, %s, %.1f s' % (path, rate, 'mono' if channels == 1 else 'stereo',
                                        size / (rate * channels * 2)))
        out = _Out(rate, channels, volume)
        buf = bytearray(8192)
        mv = memoryview(buf)
        left = size if seconds is None else min(size, int(seconds * rate) * channels * 2)
        t0 = time.ticks_ms()
        try:
            while left > 0:
                n = f.readinto(buf)
                if not n:
                    break
                n = min(n, left)
                if gain != 1:
                    out.write(memoryview(_amplify(buf, n, gain))[:n])
                else:
                    out.write(mv[:n])
                left -= n
        finally:
            out.close()
    print('played in %.1f s' % (time.ticks_diff(time.ticks_ms(), t0) / 1000))
