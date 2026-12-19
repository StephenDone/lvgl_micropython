# Animation smoothness, measured at the panel: a full-screen panel moves back
# and forth at constant speed (linear, no pauses) and the DSI bus logs every
# frame swap from the panel's refresh interrupt (DSIBus.refresh_log).
#   mpremote connect COM10 cp tests/jitter.py :
#   mpremote connect COM10 exec "import jitter; jitter.run(th=2, refr=10, anim=10)"
#   mpremote connect COM10 exec "import jitter; jitter.run(mode='vsync', hz=50)"
# mode: 'th' (task_handler.TaskHandler, timer period th ms), 'loop' (tight
# loop around lv.timer_handler) or 'vsync' (board.VsyncHandler). hz sets the
# panel refresh (board.init refresh_hz, None = native 61 Hz). One board.init
# per boot, so soft reset between runs that change buffers, triple or hz.
#
# For every frame the panel showed:
#   k        panel refreshes it stayed on screen (exact, from the refresh
#            count). Smooth motion has every k the same; a mix of 1s and 2s
#            is judder.
#   step     pixels the picture moved per refresh while that frame was up
#            (position change to the next shown frame / k). Constant speed
#            should give the same step every time: its spread (sd, worst) is
#            the visible unevenness.
#   latency  from LVGL starting to render the frame (when the animation
#            position was fixed) to the refresh that first showed it. A
#            steady latency keeps the motion even; a varying one makes it
#            uneven even when no frame is dropped.
#   dropped  frames LVGL rendered and flushed that the panel never showed.
# Frames at the turnaround points are left out of the step figures, and the
# first half second (start-up) is skipped.

import time
import lvgl as lv
import task_handler
import guition_jc4880p443c as board

SECONDS = 6
SWEEP_MS = 1000           # one pass across the screen
DIST = 480                # pixels per pass
_E = lv.EVENT


def _stats(v):
    m = sum(v) / len(v)
    return m, (sum((x - m) ** 2 for x in v) / len(v)) ** 0.5


def run(th=2, refr=10, anim=10, buffers='direct', triple=False, mode='vsync', hz=50):
    board.init(touch=False, buffers=buffers, triple=triple, refresh_hz=hz)
    bus = board.display._data_bus
    disp = lv.display_get_default()
    disp.get_refr_timer().set_period(refr)
    lv.anim_get_timer().set_period(anim)

    scr = lv.screen_active()
    scr.clean()
    scr.set_style_bg_color(lv.color_hex(0x10243E), 0)
    scr.set_scrollbar_mode(lv.SCROLLBAR_MODE.OFF)
    panel = lv.obj(scr)
    panel.set_size(480, 800)
    panel.set_style_radius(0, 0)
    panel.set_style_border_width(0, 0)
    panel.set_style_bg_color(lv.color_hex(0x0E5A1E), 0)
    panel.remove_flag(lv.obj.FLAG.SCROLLABLE)
    btn = lv.button(panel)
    btn.set_size(240, 80)
    btn.align(lv.ALIGN.CENTER, 0, -100)
    lv.label(btn).set_text('MOVING')
    title = lv.label(panel)
    title.set_text('jitter test')
    title.align(lv.ALIGN.TOP_MID, 0, 40)
    sl = lv.slider(panel)
    sl.set_width(360)
    sl.align(lv.ALIGN.CENTER, 0, 60)
    sl.set_value(40, False)
    lv.refr_now(None)

    # Triangle wave: x goes 0 -> DIST -> 0 over 2 * SWEEP_MS, continuously
    def tri(_a, v):
        panel.set_x(v if v <= DIST else 2 * DIST - v)

    a = lv.anim_t()
    a.init()
    a.set_var(panel)
    a.set_custom_exec_cb(tri)
    a.set_values(0, 2 * DIST)
    a.set_duration(2 * SWEEP_MS)
    a.set_path_cb(lv.anim_t.path_linear)
    a.set_repeat_count(lv.ANIM_REPEAT_INFINITE)

    # frame number (as the bus will number it when flushed) -> (render start, x)
    rendered = {}

    def ev(e):
        seq = bus.get_refresh_count()[2] + 1
        rendered[seq] = (time.ticks_us(), panel.get_x())

    disp.add_event_cb(ev, _E.RENDER_START, None)
    bus.refresh_log(1000)
    a.start()

    if mode == 'th':
        h = task_handler.TaskHandler(duration=th)
        time.sleep(SECONDS)
        h.deinit()
    elif mode == 'vsync':
        h = board.VsyncHandler()
        time.sleep(SECONDS)
        h.deinit()
    else:
        start = last = time.ticks_ms()
        while time.ticks_diff(time.ticks_ms(), start) < SECONDS * 1000:
            now = time.ticks_ms()
            lv.tick_inc(time.ticks_diff(now, last))
            last = now
            lv.timer_handler()
    log = bus.refresh_log()
    lv.anim_delete(panel, None)
    disp.remove_event_cb_with_user_data(ev, None)

    # shown frames we know the position of, after the first half second
    shown = [e for e in log if e[1] in rendered]
    t0 = shown[0][0]
    shown = [e for e in shown if time.ticks_diff(e[0], t0) >= 500000]
    first_seq, last_seq = shown[0][1], shown[-1][1]
    period = time.ticks_diff(shown[-1][0], shown[0][0]) / (shown[-1][2] - shown[0][2])

    ks = {}
    steps = []
    lat = []
    for i in range(len(shown) - 1):
        t, seq, refresh = shown[i]
        k = shown[i + 1][2] - refresh
        ks[k] = ks.get(k, 0) + 1
        lat.append(time.ticks_diff(t, rendered[seq][0]) / 1000)
        if i + 2 < len(shown):
            x0 = rendered[seq][1]
            x1 = rendered[shown[i + 1][1]][1]
            x2 = rendered[shown[i + 2][1]][1]
            d1, d2 = x1 - x0, x2 - x1
            if d1 != 0 and (d1 > 0) == (d2 > 0):
                steps.append(abs(d1) / k)

    frames = len(shown) - 1
    span = time.ticks_diff(shown[-1][0], shown[0][0]) / 1e6
    dropped = sum(1 for s in rendered if first_seq <= s <= last_seq) - len(shown)
    ideal = DIST * period / 1000 / SWEEP_MS
    sm, ssd = _stats(steps)
    worst = max(abs(s - ideal) for s in steps)
    lm, lsd = _stats(lat)
    kstr = ' '.join('k%d %d%%' % (k, ks[k] * 100 // frames) for k in sorted(ks))
    print('PANEL %-6s %-6s %-11s th %2s refr %2d anim %2d | %4.1f fps shown, %d dropped | %s | '
          'step px/refresh: ideal %.1f, mean %.1f, sd %.1f, worst off %.1f | latency ms: mean %.1f, sd %.1f, '
          '%.1f..%.1f | refresh %.2f ms'
          % (buffers, 'triple' if triple else 'double', {'th': 'task_handler', 'loop': 'tight loop', 'vsync': 'vsync'}[mode],
             th if mode == 'th' else '-', refr, anim, frames / span, dropped, kstr, ideal, sm, ssd, worst,
             lm, lsd, min(lat), max(lat), period / 1000))
