# Where the time goes in one refresh, during the tear.py slide animation.
#   mpremote connect COM10 cp tests/tear.py tests/prof.py :
#   mpremote connect COM10 exec "import prof; prof.run('direct', 0, False)"
# use_th=False drives LVGL in a tight loop (what LVGL itself can do);
# use_th=True uses task_handler as tear.py does. refr: LVGL's display refresh
# period in ms (LV_DEF_REFR_PERIOD is 33, i.e. at most 30 refreshes a second).
#
# Only refreshes that render something count as frames. Per frame:
#   pre    REFR_START..RENDER_START: layout, DIRECT's copy of the previous
#          frame's areas into this buffer (and LVGL's wait before it)
#   render RENDER_START..RENDER_READY minus the flush calls
#   flush  the flush callbacks (bus: cache write-back, swap, waits)
#   gap    from the end of one frame to the start of the next

import time
import lvgl as lv
import task_handler
import guition_jc4880p443c as board
import tear

SECONDS = 4

_E = lv.EVENT
_CODES = (_E.REFR_START, _E.REFR_READY, _E.RENDER_START, _E.RENDER_READY,
          _E.FLUSH_START, _E.FLUSH_FINISH)


def run(buffers, rotation=0, use_th=False, touch=False, duration=2, triple=True, refr=33, anim=33):
    board.init(rotation=rotation, touch=touch, buffers=buffers, triple=triple)
    disp = lv.display_get_default()
    disp.get_refr_timer().set_period(refr)
    lv.anim_get_timer().set_period(anim)  # animations step at this period
    blue, _ = tear._screen(0x10243E, 0x2196F3, 'BLUE', buffers, rotation)
    green, _ = tear._screen(0x0E5A1E, 0x2EAD4B, 'GREEN', buffers, rotation)
    lv.screen_load(blue)
    lv.refr_now(None)

    acc = {'pre': 0, 'render': 0, 'flush': 0, 'gap': 0, 'areas': 0, 'frames': 0, 'empty': 0}
    t = {'frame_end': None}
    cur = {}

    def ev(e):
        now = time.ticks_us()
        code = e.get_code()
        if code == _E.REFR_START:
            cur.clear()
            cur['refr_start'] = now
        elif code == _E.RENDER_START:
            cur['render_start'] = now
            cur['flush'] = 0
        elif code == _E.FLUSH_START:
            cur['flush_start'] = now
            acc['areas'] += 1
        elif code == _E.FLUSH_FINISH:
            cur['flush'] += time.ticks_diff(now, cur['flush_start'])
        elif code == _E.RENDER_READY:
            cur['render_ready'] = now
        elif code == _E.REFR_READY:
            if 'render_start' not in cur or 'refr_start' not in cur:
                acc['empty'] += 1
                return
            acc['frames'] += 1
            acc['pre'] += time.ticks_diff(cur['render_start'], cur['refr_start'])
            acc['render'] += time.ticks_diff(cur['render_ready'], cur['render_start']) - cur['flush']
            acc['flush'] += cur['flush']
            if t['frame_end'] is not None:
                acc['gap'] += time.ticks_diff(cur['refr_start'], t['frame_end'])
            t['frame_end'] = now

    for code in _CODES:
        disp.add_event_cb(ev, code, None)

    state = [False]

    def slide(_):
        if not state[0]:
            lv.screen_load_anim(green, lv.SCREEN_LOAD_ANIM.MOVE_LEFT, tear.ANIM_MS, 0, False)
        else:
            lv.screen_load_anim(blue, lv.SCREEN_LOAD_ANIM.MOVE_RIGHT, tear.ANIM_MS, 0, False)
        state[0] = not state[0]

    timer = lv.timer_create(slide, tear.ANIM_MS + tear.GAP_MS, None)
    slide(None)

    start = time.ticks_ms()
    if use_th:
        th = task_handler.TaskHandler(duration=duration)
        time.sleep(SECONDS)
        th.deinit()
    else:
        last = start
        while time.ticks_diff(time.ticks_ms(), start) < SECONDS * 1000:
            now = time.ticks_ms()
            lv.tick_inc(time.ticks_diff(now, last))
            last = now
            lv.timer_handler()
    elapsed = time.ticks_diff(time.ticks_ms(), start)
    timer.delete()

    n = max(1, acc['frames'])
    print('PROF %-7s rot %d %-6s %-12s refr %2d anim %2d ms | %4.1f fps | per frame (ms): pre %4.1f, render %4.1f, '
          'flush %4.1f, gap %4.1f | areas %.1f, empty refreshes %d'
          % (buffers, rotation, 'triple' if triple else 'double', 'task_handler' if use_th else 'tight loop',
             refr, anim, acc['frames'] * 1000 / elapsed, acc['pre'] / n / 1000, acc['render'] / n / 1000,
             acc['flush'] / n / 1000, acc['gap'] / n / 1000, acc['areas'] / n, acc['empty']))
