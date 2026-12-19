# Copyright (c) 2024 - 2025 Kevin G. Schlosser
# Copyright (c) 2025 MicroPythonOS (drivers/display/st7701_dsi, which this
# MIPI-DSI variant is adapted from)
# Copyright (c) 2026 Stephen Done

import time

from micropython import const  # NOQA
import lvgl as lv  # NOQA
import display_driver_framework

STATE_HIGH = display_driver_framework.STATE_HIGH
STATE_LOW = display_driver_framework.STATE_LOW
STATE_PWM = display_driver_framework.STATE_PWM

BYTE_ORDER_RGB = display_driver_framework.BYTE_ORDER_RGB
BYTE_ORDER_BGR = display_driver_framework.BYTE_ORDER_BGR

_RDDID = const(0x04)  # Read Display ID


class ST7701_DSI(display_driver_framework.DisplayDriver):
    """ST7701(S) over MIPI-DSI in video mode (lcd_bus.DSIBus).

    The SoC's DPI DMA scans a frame buffer out continuously, so unlike the
    SPI/I80 panels there is no window addressing (CASET/RASET/RAMWR).
    Frame buffers:
      - two screen-sized buffers from data_bus.allocate_framebuffer():
        LVGL renders straight into the panel's frame buffers (zero copy,
        tear-free double buffering; 2 x 768000 bytes at 480x800 RGB565).
        render_mode picks how: lv.DISPLAY_RENDER_MODE.FULL (the framework's
        choice for screen-sized buffers, the default) redraws the whole
        screen on every update; lv.DISPLAY_RENDER_MODE.DIRECT redraws only
        the changed areas and LVGL copies them to the other buffer after
        each swap. A third buffer (frame_buffer3, unrotated only) gives
        triple buffering: LVGL renders the next update while the last one
        waits for the panel's next frame;
      - frame_buffer1=None: the display framework's default (two buffers of
        1/10 screen, partial rendering); the bus copies each area into the
        panel's own frame buffer. Less memory, a copy per area, can tear.
    This driver brings the panel up: hardware
    reset, then the DCS register setup over the same DSI link. The bus starts
    the video stream on the first flush, after that setup.

    init(type) picks the register table (module _st7701_dsi_type<N>):
      1  Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 / Espressif default (default)
      2  Guition JC4880P443C (JC-ESP32P4-M3), 4.3" 480x800

    Rotation: the ST7701 cannot exchange rows and columns on the video
    interface, so a rotated UI is produced by the ESP32-P4's PPA: create the
    bus with DSIBus(rotation=<degrees>) and pass the matching
    lv.DISPLAY_ROTATION here. The rotation is fixed at construction.
    """

    STATE_HIGH = STATE_HIGH
    STATE_LOW = STATE_LOW
    STATE_PWM = STATE_PWM
    BYTE_ORDER_RGB = BYTE_ORDER_RGB
    BYTE_ORDER_BGR = BYTE_ORDER_BGR

    def __init__(
        self,
        data_bus,
        display_width,
        display_height,
        frame_buffer1=None,
        frame_buffer2=None,
        reset_pin=None,
        reset_state=STATE_LOW,
        power_pin=None,
        power_on_state=STATE_HIGH,
        backlight_pin=None,
        backlight_on_state=STATE_HIGH,
        color_byte_order=BYTE_ORDER_RGB,
        color_space=lv.COLOR_FORMAT.RGB565,
        rotation=lv.DISPLAY_ROTATION._0,
        render_mode=None,
        frame_buffer3=None,
    ):
        self.panel_id = None
        self._fixed_rotation = rotation

        super().__init__(
            data_bus=data_bus,
            display_width=display_width,
            display_height=display_height,
            frame_buffer1=frame_buffer1,
            frame_buffer2=frame_buffer2,
            reset_pin=reset_pin,
            reset_state=reset_state,
            power_pin=power_pin,
            power_on_state=power_on_state,
            backlight_pin=backlight_pin,
            backlight_on_state=backlight_on_state,
            offset_x=0,
            offset_y=0,
            color_byte_order=color_byte_order,
            color_space=color_space,
            rgb565_byte_swap=False,
            _cmd_bits=8,
            _param_bits=8,
            _init_bus=True,  # creates the DSI bus, the DBI command IO and the DPI panel
        )

        if frame_buffer3 is not None:
            # LVGL takes the third buffer as a draw buffer of its own; keep a
            # reference, LVGL only stores the pointer
            if frame_buffer2 is None:
                raise ValueError('frame_buffer3 needs frame_buffer1 and frame_buffer2')
            stride = display_width * lv.color_format_get_size(color_space)
            self._draw_buf3 = lv.draw_buf_t()
            self._draw_buf3.init(display_width, display_height, color_space, stride,
                                 frame_buffer3, len(frame_buffer3))
            self._disp_drv.set_3rd_draw_buffer(self._draw_buf3)

        if render_mode is not None:
            # Before anything is rendered: in DIRECT mode both buffers start
            # from the first full-screen update.
            if (
                render_mode != lv.DISPLAY_RENDER_MODE.PARTIAL and  # NOQA
                len(self._frame_buffer1) != display_width * display_height * lv.color_format_get_size(color_space)
            ):
                raise ValueError('FULL and DIRECT render modes need screen-sized frame buffers')
            self._disp_drv.set_render_mode(render_mode)

        if rotation != lv.DISPLAY_ROTATION._0:
            # LVGL works in the rotated (logical) resolution from now on; the
            # bus does the pixel rotation (DSIBus rotation=...).
            self._disp_drv.set_rotation(rotation)

    def init(self, type=None):  # NOQA
        if type is None:
            type = 1  # NOQA

        mod = __import__('_st7701_dsi_type{0}'.format(type))

        # Hardware reset: reset_state is the active level (the framework
        # holds it for 120 ms), then give the controller time to come up.
        self.reset()
        time.sleep_ms(120)  # NOQA

        # The ID read is the first traffic over the link: a cheap check that
        # the panel answers before the long register setup.
        try:
            buf = bytearray(3)
            self.get_params(_RDDID, buf)
            self.panel_id = bytes(buf)
        except Exception as e:  # NOQA
            print('ST7701_DSI: panel ID read failed: %s' % e)

        mod.init(self)

        # No window to set: the whole frame buffer is what the panel shows.
        self._initilized = True

    def set_params(self, cmd, params=None):
        self._data_bus.tx_param(cmd, params)

    def get_params(self, cmd, params):
        self._data_bus.rx_param(cmd, params)

    def set_rotation(self, value):
        if value != self._fixed_rotation:
            raise NotImplementedError(
                'ST7701_DSI: rotation is fixed at construction '
                '(DSIBus(rotation=...) and ST7701_DSI(rotation=...))'
            )

    def _set_memory_location(self, x1, y1, x2, y2):  # NOQA
        # video-mode panel: no CASET/RASET/RAMWR
        return -1

    def _on_size_change(self, _):
        # Track LVGL's idea of the size only; MADCTL cannot rotate this panel.
        self._rotation = self._disp_drv.get_rotation()
        self._width = self._disp_drv.get_horizontal_resolution()
        self._height = self._disp_drv.get_vertical_resolution()
