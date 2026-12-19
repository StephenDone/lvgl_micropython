# LVGL demo for the Guition JC4880P443C running lvgl_micropython.
# The board file is frozen into the firmware; only this file is copied:
#   mpremote connect COM10 cp demo.py :
#   mpremote connect COM10 exec "import demo"
# To start it on every boot, also copy it as main.py:
#   mpremote connect COM10 cp demo.py :main.py

import lvgl as lv

import guition_jc4880p443c as board

display, indev = board.init(rotation=0)

scr = lv.screen_active()
scr.set_style_bg_color(lv.color_hex(0x10243E), 0)

title = lv.label(scr)
title.set_text('lvgl_micropython\nGuition JC4880P443C')
title.set_style_text_color(lv.color_white(), 0)
title.set_style_text_align(lv.TEXT_ALIGN.CENTER, 0)
title.align(lv.ALIGN.TOP_MID, 0, 40)

touch_lbl = lv.label(scr)
touch_lbl.set_text('touch the screen')
touch_lbl.set_style_text_color(lv.color_hex(0xA0C4FF), 0)
touch_lbl.align(lv.ALIGN.TOP_MID, 0, 90)  # above the button in landscape too

count = [0]
btn = lv.button(scr)
btn.set_size(220, 80)
btn.align(lv.ALIGN.CENTER, 0, -80)
btn_lbl = lv.label(btn)
btn_lbl.set_text('Tap me: 0')
btn_lbl.center()


def on_click(e):
    count[0] += 1
    btn_lbl.set_text('Tap me: %d' % count[0])


btn.add_event_cb(on_click, lv.EVENT.CLICKED, None)

slider = lv.slider(scr)
slider.set_width(360)
slider.align(lv.ALIGN.CENTER, 0, 40)
slider_lbl = lv.label(scr)
slider_lbl.set_text('0')
slider_lbl.set_style_text_color(lv.color_white(), 0)
slider_lbl.align_to(slider, lv.ALIGN.OUT_BOTTOM_MID, 0, 15)


def on_slide(e):
    slider_lbl.set_text(str(slider.get_value()))


slider.add_event_cb(on_slide, lv.EVENT.VALUE_CHANGED, None)

# Spinner: one turn should take exactly 1 s (checks LVGL's tick rate).
spinner = lv.spinner(scr)
spinner.set_size(100, 100)
spinner.align(lv.ALIGN.BOTTOM_MID, 0, -60)
spinner.set_anim_params(1000, 270)


def show_touch(timer):
    if indev is None:
        touch_lbl.set_text('no touch controller')
        return
    p = lv.point_t()
    indev._indev_drv.get_point(p)
    touch_lbl.set_text('last touch: x=%d y=%d' % (p.x, p.y))


lv.timer_create(show_touch, 100, None)

# One LVGL pass per panel refresh (see board.VsyncHandler): smooth animation.
# task_handler.TaskHandler(duration=2) also works, but its frames drift
# against the panel's refreshes and animations judder.
th = board.VsyncHandler()
