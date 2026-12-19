# Soft-reset leak check: prints the free internal RAM straight after a soft
# reset, then sets LVGL up to the given depth. mpremote exec soft-resets the
# board before each run, so run it several times: the first number of each
# run should stay the same from run to run.
#   mpremote connect COM10 cp tests/leak.py :
#   mpremote connect COM10 exec "import leak; leak.run('init')"
# From PowerShell, six runs:
#   1..6 | % { mpremote connect COM10 exec "import leak; leak.run('init')" }
# mode: 'none' (nothing), 'lvinit' (lv.init() alone), 'init' (board.init()
# without touch), 'draw' (board.init() and a screen of labels, a slider and
# a spinner drawn for 1.5 s).
# The first run after a reset of the chip can lose some RAM once (ESP-IDF
# drivers set up on first use); only a steady drop per run is a leak.

import esp32
import gc
import time


def internal_free():
    # internal RAM regions are small; the PSRAM region is about 32 MB
    return sum(r[1] for r in esp32.idf_heap_info(esp32.HEAP_DATA)
               if r[0] < 4_000_000)


def run(mode='init'):
    gc.collect()
    print('internal RAM free:', internal_free())
    if mode == 'none':
        return
    import lvgl as lv
    if mode == 'lvinit':
        lv.init()
        return
    import guition_jc4880p443c as board
    board.init(touch=False)
    if mode == 'draw':
        scr = lv.screen_active()
        for i in range(10):
            label = lv.label(scr)
            label.set_text('label %d' % i)
            label.align(lv.ALIGN.TOP_LEFT, 10, 40 * i)
        lv.slider(scr).center()
        lv.spinner(scr).align(lv.ALIGN.BOTTOM_MID, 0, -40)
        t = time.ticks_ms()
        while time.ticks_diff(time.ticks_ms(), t) < 1500:
            lv.task_handler()
            time.sleep_ms(5)
