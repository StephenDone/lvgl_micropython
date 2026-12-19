# Tearing test for the Guition JC4880P443C board file: two screens (blue and
# green) slide across each other continuously, left then right. Tearing shows
# as vertical edges (button, banner) breaking into offset steps while they move.
#   mpremote connect COM10 cp tests/tear.py :
#   mpremote connect COM10 exec "import tear; tear.run()"   (board defaults)
#   mpremote connect COM10 exec "import tear; tear.run('partial', 0)"
# buffers: 'full', 'direct' or 'partial'; rotation: 0, 90, 180 or 270.
# vsync: drive LVGL with board.VsyncHandler (else task_handler.TaskHandler);
# hz: panel refresh (board.init refresh_hz; None = native 61 Hz).
# busy: a fuller screen (4 buttons, 20 labels, 4 sliders) instead of 1 button
# and 1 slider.
# per_frame: board.VsyncHandler refreshes_per_frame; slide_per_frame: the
# value set just before each slide, put back to per_frame when it is done.

import time
import lvgl as lv
import task_handler
import guition_jc4880p443c as board

ANIM_MS = 600    # one slide
GAP_MS = 100     # pause between slides


def _screen(color, accent, name, buffers, rotation, busy=False):
    scr = lv.obj()
    scr.set_style_bg_color(lv.color_hex(color), 0)
    scr.remove_flag(lv.obj.FLAG.SCROLLABLE)
    w = scr.get_width() if scr.get_width() else 480

    # mode banner (the largest font in this build is Montserrat 16)
    title = lv.label(scr)
    title.set_text('%s\n%s buffers, rotation %d' % (name, buffers, rotation))
    title.set_style_text_font(lv.font_montserrat_16, 0)
    title.set_style_text_color(lv.color_black(), 0)
    title.set_style_text_align(lv.TEXT_ALIGN.CENTER, 0)
    title.set_style_bg_opa(lv.OPA.COVER, 0)
    title.set_style_bg_color(lv.color_white(), 0)
    title.set_style_pad_all(12, 0)
    title.align(lv.ALIGN.TOP_MID, 0, 40)

    accent = lv.color_hex(accent)
    if busy:
        _busy_widgets(scr, accent, name)
    else:
        btn = lv.button(scr)
        btn.set_size(220, 80)
        btn.set_style_bg_color(accent, 0)
        btn.align(lv.ALIGN.CENTER, 0, -80)
        bl = lv.label(btn)
        bl.set_text(name)
        bl.center()
        _slider(scr, accent, 360, 40).align(lv.ALIGN.CENTER, 0, 40)

    fps = lv.label(scr)
    fps.set_style_text_color(lv.color_white(), 0)
    fps.set_text('fps: -')
    fps.align(lv.ALIGN.BOTTOM_MID, 0, -30 if busy else -60)
    return scr, fps


def _slider(parent, accent, width, value):
    slider = lv.slider(parent)
    slider.set_width(width)
    slider.set_value(value, False)
    slider.set_style_bg_color(accent, lv.PART.INDICATOR)
    slider.set_style_bg_color(accent, lv.PART.KNOB)
    slider.set_style_bg_color(accent, lv.PART.MAIN)
    return slider


def _busy_widgets(scr, accent, name):
    # A fuller screen (portrait layout): 4 buttons, 20 labels, 4 sliders
    for i in range(4):
        btn = lv.button(scr)
        btn.set_size(200, 70)
        btn.set_style_bg_color(accent, 0)
        btn.set_pos(30 + (i % 2) * 220, 130 + (i // 2) * 85)
        bl = lv.label(btn)
        bl.set_text(name if i == 0 else '%s %d' % (name, i + 1))
        bl.center()
    for i in range(20):
        lbl = lv.label(scr)
        lbl.set_style_text_color(lv.color_white(), 0)
        lbl.set_text('Sensor %02d: %d.%d V' % (i + 1, 3 + i % 9, (i * 37) % 10))
        lbl.set_pos(40 + (i % 2) * 220, 310 + (i // 2) * 24)
    for i in range(4):
        _slider(scr, accent, 400, 20 + i * 20).set_pos(40, 570 + i * 40)


def run(buffers='direct', rotation=0, triple=False, vsync=True, hz=50, busy=False,
        per_frame=1, slide_per_frame=None):
    display, _ = board.init(rotation=rotation, buffers=buffers, triple=triple,
                            refresh_hz=hz)

    mode = buffers
    if buffers != 'partial':
        mode += ' (triple)' if triple and rotation == 0 else ' (double)'
    mode += ', vsync' if vsync else ', task_handler'
    mode += ', %d Hz' % (hz or 61)
    if per_frame > 1:
        mode += ', 1 frame / %d' % per_frame
    if slide_per_frame:
        mode += ', slides 1 frame / %d' % slide_per_frame
    blue, fps_b = _screen(0x10243E, 0x2196F3, 'BLUE', mode, rotation, busy)
    green, fps_g = _screen(0x0E5A1E, 0x2EAD4B, 'GREEN', mode, rotation, busy)
    lv.screen_load(blue)

    # frames rendered per second, shown on both screens
    frames = [0]
    disp = lv.display_get_default()
    def count_frame(_):
        frames[0] += 1

    disp.add_event_cb(count_frame, lv.EVENT.RENDER_READY, None)
    last = [time.ticks_ms()]

    def show_fps(_):
        now = time.ticks_ms()
        rate = frames[0] * 1000 / max(1, time.ticks_diff(now, last[0]))
        frames[0] = 0
        last[0] = now
        txt = 'fps: %.1f' % rate
        fps_b.set_text(txt)
        fps_g.set_text(txt)

    lv.timer_create(show_fps, 1000, None)

    state = [False]  # False: blue showing, next slide goes left to green

    def slide_done(_):
        th.refreshes_per_frame = per_frame

    if slide_per_frame and vsync:
        blue.add_event_cb(slide_done, lv.EVENT.SCREEN_LOADED, None)
        green.add_event_cb(slide_done, lv.EVENT.SCREEN_LOADED, None)

    def slide(_):
        if slide_per_frame and vsync:
            th.refreshes_per_frame = slide_per_frame
        if not state[0]:
            lv.screen_load_anim(green, lv.SCREEN_LOAD_ANIM.MOVE_LEFT, ANIM_MS, 0, False)
        else:
            lv.screen_load_anim(blue, lv.SCREEN_LOAD_ANIM.MOVE_RIGHT, ANIM_MS, 0, False)
        state[0] = not state[0]

    lv.timer_create(slide, ANIM_MS + GAP_MS, None)

    global th
    if vsync:
        th = board.VsyncHandler(refreshes_per_frame=per_frame)
    else:
        # 2 ms: with 10 ms, refreshes often start late and miss a panel frame
        th = task_handler.TaskHandler(duration=2)
    print('tearing test running: %s buffers, rotation %d' % (mode, rotation))
