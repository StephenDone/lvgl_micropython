# Display update benchmark for the Guition JC4880P443C board file.
# One mode per boot (the DSI bus can only be created once per boot):
#   mpremote connect COM10 cp tests/bench.py :
#   mpremote connect COM10 exec "import bench; bench.run('direct', 0)"
# buffers: 'full', 'direct' or 'partial'; rotation: 0, 90, 180 or 270.
#
# Two kinds of update, each measured two ways:
#   small: one label's text changes (a typical UI update)
#   full:  the whole screen is invalidated
#   cost:  lv.refr_now() with the display idle before it (50 ms gap)
#   rate:  updates back to back (includes waiting for the panel's next frame
#          in the double-buffered modes, 20 ms at the board's default 50 Hz)

import time
import lvgl as lv
import guition_jc4880p443c as board

N = 40


def _ui():
    scr = lv.screen_active()
    scr.set_style_bg_color(lv.color_hex(0x10243E), 0)
    title = lv.label(scr)
    title.set_text('lvgl_micropython\nGuition JC4880P443C')
    title.set_style_text_color(lv.color_white(), 0)
    title.align(lv.ALIGN.TOP_MID, 0, 40)
    btn = lv.button(scr)
    btn.set_size(220, 80)
    btn.align(lv.ALIGN.CENTER, 0, -80)
    bl = lv.label(btn)
    bl.set_text('Tap me: 0')
    bl.center()
    slider = lv.slider(scr)
    slider.set_width(360)
    slider.set_value(40, False)  # no animation
    slider.align(lv.ALIGN.CENTER, 0, 40)
    lbl = lv.label(scr)
    lbl.set_style_text_color(lv.color_hex(0xA0C4FF), 0)
    lbl.set_text('last touch: x=000 y=000')
    lbl.align(lv.ALIGN.TOP_MID, 0, 90)
    return scr, lbl


def _measure(change):
    # cost: idle display, one update
    total = 0
    for i in range(N):
        time.sleep_ms(50)
        change(i)
        t = time.ticks_us()
        lv.refr_now(None)
        total += time.ticks_diff(time.ticks_us(), t)
    cost = total / N / 1000
    # rate: back to back
    lv.refr_now(None)
    t = time.ticks_us()
    for i in range(N):
        change(i)
        lv.refr_now(None)
    rate = time.ticks_diff(time.ticks_us(), t) / N / 1000
    return cost, rate


def run(buffers, rotation=0):
    board.init(rotation=rotation, touch=False, buffers=buffers)
    scr, lbl = _ui()
    lv.refr_now(None)
    time.sleep_ms(100)

    def small(i):
        lbl.set_text('last touch: x=%03d y=%03d' % (i * 7 % 480, i * 13 % 800))

    def full(i):
        scr.invalidate()

    sc, sr = _measure(small)
    fc, fr = _measure(full)
    print('RESULT %-7s rot %3d | small: cost %5.1f ms, rate %5.1f ms | full: cost %5.1f ms, rate %5.1f ms'
          % (buffers, rotation, sc, sr, fc, fr))
