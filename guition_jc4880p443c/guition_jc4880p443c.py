# Display, touch and backlight setup for the Guition JC4880P443C
# (ESP32-P4 + ESP32-C6, 4.3" 480x800 ST7701S over 2-lane MIPI-DSI, GT911 touch).
# Frozen into the firmware by guition_jc4880p443c/build.sh; a copy on the
# board's filesystem takes precedence over the frozen one.
#
# Usage:
#     import guition_jc4880p443c as board
#     display, indev = board.init()            # portrait, 480x800
#     display, indev = board.init(rotation=90) # landscape, 800x480
#
# Copyright (c) 2026 Stephen Done. MIT licence, as lvgl_micropython.

from micropython import const  # NOQA
import lvgl as lv  # NOQA
import lcd_bus  # NOQA
import i2c  # NOQA
import st7701_dsi  # NOQA
import gt911  # NOQA

WIDTH = const(480)        # panel (physical) size, portrait
HEIGHT = const(800)

LCD_RST = const(5)
LCD_BL = const(23)        # backlight enable, active high, plain on/off (no PWM dimming)

I2C_SDA = const(7)
I2C_SCL = const(8)
# GT911 address. No reset/INT sequence is run here (the GT911 picks its
# address from the INT level at reset). On this board the controller answers
# at 0x5D, and also at 0x14 with the same identity (product 911, firmware
# 0x1060), so one chip on both; 0x5D is the address the driver defaults to.
TOUCH_ADDR = const(0x5D)

_ROTATIONS = {
    0: lv.DISPLAY_ROTATION._0,
    90: lv.DISPLAY_ROTATION._90,
    180: lv.DISPLAY_ROTATION._180,
    270: lv.DISPLAY_ROTATION._270,
}

display = None
indev = None
i2c_bus = None


_BUFFERS = ('full', 'direct', 'partial')


def init(rotation=0, touch=True, buffers='full', triple=True, refresh_ms=10):
    """Bring up the panel (and touch). rotation: 0/180 portrait, 90/270 landscape.

    buffers (default 'full'):
      'full'    two screen-sized frame buffers in PSRAM (2 x 768000 bytes).
                LVGL renders straight into what the panel scans out (no copy,
                tear-free double buffering) and redraws the whole screen on
                every update (LVGL FULL render mode).
      'direct'  the same buffers, but LVGL redraws only the changed areas and
                copies them to the other buffer after each swap (DIRECT).
      'partial' the display framework's default buffers (two of 1/10 screen);
                each changed area is copied into the panel's own frame
                buffer. Uses about 0.6 MB less PSRAM; fast changes can tear.
    triple: with 'full' or 'direct' at rotation 0, a third screen-sized
      buffer (another 768000 bytes) so LVGL renders the next update while
      the last one waits for the panel's next frame. Ignored otherwise.
    refresh_ms: period of LVGL's display refresh and animation timers. Both
      default to 33 ms (LV_DEF_REFR_PERIOD), which caps animation at 30 fps;
      the panel runs at about 61 Hz.

    Returns (display, indev); indev is None when touch is off or not found.
    Call once per boot: the DSI bus can only be created again after a soft
    reset (Ctrl-D), which releases it.
    """
    global display, indev, i2c_bus

    if display is not None:
        return display, indev

    if rotation not in _ROTATIONS:
        raise ValueError('rotation must be 0, 90, 180 or 270')
    if buffers not in _BUFFERS:
        raise ValueError("buffers must be 'full', 'direct' or 'partial'")

    # freq is the lane bit rate (Mbps), dpi_clock_freq the pixel clock (MHz).
    # The DSI PHY is powered by the P4's internal LDO channel 3 at 2.5 V.
    # Timing from ESPHome's "JC4880P443" model. rotation != 0 makes the bus
    # rotate every frame with the P4's PPA (the ST7701 cannot rotate on its own).
    bus = lcd_bus.DSIBus(
        bus_id=0,
        data_lanes=2,
        freq=500,
        dpi_clock_freq=34,
        virtual_channel=0,
        hsync_pulse_width=12,
        hsync_back_porch=42,
        hsync_front_porch=42,
        vsync_pulse_width=2,
        vsync_back_porch=8,
        vsync_front_porch=166,
        phy_ldo_channel=3,
        phy_ldo_voltage_mv=2500,
        rotation=rotation,
    )

    fb3 = None
    if buffers == 'partial':
        fb1 = fb2 = None  # the display framework allocates its default
        render_mode = None
    else:
        # Two screen-sized RGB565 buffers in PSRAM (768000 bytes each). With
        # rotation 0 they become the panel's own frame buffers (LVGL draws
        # straight into what is scanned out); rotated, they are LVGL's and the
        # PPA copies.
        fb_size = WIDTH * HEIGHT * 2
        fb1 = bus.allocate_framebuffer(fb_size, lcd_bus.MEMORY_SPIRAM)
        fb2 = bus.allocate_framebuffer(fb_size, lcd_bus.MEMORY_SPIRAM)
        if triple and rotation == 0:
            fb3 = bus.allocate_framebuffer(fb_size, lcd_bus.MEMORY_SPIRAM)
        render_mode = (lv.DISPLAY_RENDER_MODE.DIRECT if buffers == 'direct'
                       else lv.DISPLAY_RENDER_MODE.FULL)

    display = st7701_dsi.ST7701_DSI(
        data_bus=bus,
        display_width=WIDTH,
        display_height=HEIGHT,
        frame_buffer1=fb1,
        frame_buffer2=fb2,
        reset_pin=LCD_RST,
        reset_state=st7701_dsi.STATE_LOW,
        backlight_pin=LCD_BL,
        backlight_on_state=st7701_dsi.STATE_HIGH,
        color_space=lv.COLOR_FORMAT.RGB565,
        color_byte_order=st7701_dsi.BYTE_ORDER_RGB,
        rotation=_ROTATIONS[rotation],
        render_mode=render_mode,
        frame_buffer3=fb3,
    )
    display.init(2)  # 2 = Guition JC4880P443C register table

    display._disp_drv.get_refr_timer().set_period(refresh_ms)
    lv.anim_get_timer().set_period(refresh_ms)

    # First frame before the backlight comes on, so boot does not flash white.
    lv.refr_now(None)
    display.set_backlight(100)

    if touch:
        indev = _init_touch()

    return display, indev


def _init_touch():
    global i2c_bus

    i2c_bus = i2c.I2C.Bus(host=0, scl=I2C_SCL, sda=I2C_SDA, freq=400000)
    present = i2c_bus.scan()
    if TOUCH_ADDR not in present:
        print('GT911 not found at 0x%02X, I2C devices:' % TOUCH_ADDR, [hex(a) for a in present])
        return None

    dev = i2c.I2C.Device(bus=i2c_bus, dev_id=TOUCH_ADDR, reg_bits=gt911.BITS)
    # The GT911 reports panel (portrait) coordinates. Leave startup_rotation at
    # its default: LVGL itself rotates pointer input to match the display's
    # rotation, so passing it here as well would rotate touches twice.
    return gt911.GT911(dev)


def backlight(on):
    if display is not None:
        display.set_backlight(100 if on else 0)
