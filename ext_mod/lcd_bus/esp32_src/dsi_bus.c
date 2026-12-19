// Copyright (c) 2024 - 2025 Kevin G. Schlosser
// MIPI-DSI support: Copyright (c) 2026 Bitcoin3us and Thomas Farstrike
// (MicroPythonOS, github.com/MicroPythonOS/lvgl_micropython)
// Copyright (c) 2026 Stephen Done

// MIPI-DSI bus (video mode) on top of ESP-IDF's esp_lcd MIPI DSI driver.
//
// The DPI panel driver in ESP-IDF allocates screen-sized frame buffers in
// PSRAM and its DMA scans them out to the panel continuously. Two ways of
// feeding it, picked by the size of the buffers from allocate_framebuffer():
//
// - Screen-sized buffers (zero copy): the memoryviews are pointed at the DPI
//   panel's own frame buffers when the bus is initialized, so LVGL renders
//   straight into them and the last flush of an update only has to write the
//   CPU cache back and swap the buffer being scanned out at the next frame.
//   Two buffers give tear-free double buffering. Works with LVGL's FULL
//   render mode (every update redraws the whole screen) and DIRECT (only
//   the changed areas are redrawn; LVGL copies them to the other buffer
//   after the swap). A third buffer (unrotated only) gives triple buffering:
//   LVGL renders the next update while the last one waits for its swap.
// - Smaller buffers (partial, e.g. the display framework's default of 1/10
//   screen): LVGL renders areas into its own buffers and each flushed area is
//   copied into the panel's single frame buffer (by the CPU, or rotated by the
//   PPA). Uses less memory, costs a copy per area, and as the frame buffer is
//   scanned out while it is written, fast changes can tear.
//
// Panel commands (DCS) travel over the same link through the DBI panel IO
// (tx_param / rx_param).

// local includes
#include "lcd_types.h"
#include "modlcd_bus.h"
#include "dsi_bus.h"

// micropython includes
#include "mphalport.h"
#include "py/obj.h"
#include "py/runtime.h"
#include "py/objarray.h"
#include "py/binary.h"
#include "py/smallint.h"

// stdlib includes
#include <string.h>

// esp-idf includes
#include "soc/soc_caps.h"

#if SOC_MIPI_DSI_SUPPORTED
    // esp-idf includes
    #include "esp_lcd_panel_ops.h"
    #include "esp_lcd_panel_interface.h"
    #include "esp_lcd_panel_io.h"
    #include "esp_heap_caps.h"
    #include "esp_timer.h"
    #include "hal/lcd_types.h"
    #include "esp_lcd_mipi_dsi.h"
    #include "esp_ldo_regulator.h"
    #include "hal/cache_hal.h"
    #include "hal/cache_ll.h"

    #if SOC_PPA_SUPPORTED
        #include "driver/ppa.h"
    #endif


    // Prefix of ESP-IDF's private esp_lcd_dpi_panel_t (esp_lcd/dsi/esp_lcd_panel_dpi.c),
    // just enough to reach the frame buffers the DPI panel allocated.
    #ifndef DPI_PANEL_MAX_FB_NUM
        #define DPI_PANEL_MAX_FB_NUM 3  // esp_lcd/dsi/mipi_dsi_priv.h
    #endif

    typedef struct {
        esp_lcd_panel_t base;         // Base class of generic lcd panel
        esp_lcd_dsi_bus_handle_t bus; // DSI bus handle
        uint8_t virtual_channel;      // Virtual channel ID, index from 0
        uint8_t cur_fb_index;         // Current frame buffer index
        uint8_t num_fbs;              // Number of frame buffers
        uint8_t *fbs[DPI_PANEL_MAX_FB_NUM]; // Frame buffers
    } dpi_panel_t;


    mp_lcd_err_t dsi_del(mp_obj_t obj);
    mp_lcd_err_t dsi_init(mp_obj_t obj, uint16_t width, uint16_t height, uint8_t bpp, uint32_t buffer_size, bool rgb565_byte_swap, uint8_t cmd_bits, uint8_t param_bits);
    mp_lcd_err_t dsi_get_lane_count(mp_obj_t obj, uint8_t *lane_count);
    mp_lcd_err_t dsi_tx_color(mp_obj_t obj, int lcd_cmd, void *color, size_t color_size, int x_start, int y_start, int x_end, int y_end, uint8_t rotation, bool last_update);
    mp_obj_t dsi_allocate_framebuffer(mp_obj_t obj, uint32_t size, uint32_t caps);
    mp_obj_t dsi_free_framebuffer(mp_obj_t obj, mp_obj_t buf);


    static inline bool dsi_buf_in_fb(mp_lcd_dsi_bus_obj_t *self, const uint8_t *fb, const void *buf)
    {
        const uint8_t *p = (const uint8_t *)buf;
        return fb != NULL && p != NULL && p >= fb && p < fb + self->buffer_size;
    }


    // frame buffers (and the PPA's output) have to be cache-line aligned
    static uint32_t dsi_cache_line_size(void)
    {
        uint32_t line = cache_hal_get_cache_line_size(CACHE_LL_LEVEL_EXT_MEM, CACHE_TYPE_DATA);
        return line ? line : 64;
    }


    // Numbers a frame about to be queued for scan-out: buf is in one of the
    // panel's frame buffers. The refresh interrupt logs the number when the
    // panel starts showing that buffer.
    static void dsi_note_frame(mp_lcd_dsi_bus_obj_t *self, const void *buf)
    {
        uint32_t seq = self->frame_seq + 1;
        self->frame_seq = seq;
        for (int i = 0; i < 3; i++) {
            if (dsi_buf_in_fb(self, self->panel_fbs[i], buf)) {
                self->fb_seq[i] = seq;
                return;
            }
        }
    }


    // Runs from the DPI panel's end-of-frame interrupt: the DMA has just
    // restarted its scan-out from fbs[cur_fb_index]. Once that is the buffer
    // LVGL last flushed, the other buffer is free to be drawn into.
    static bool dsi_bus_refresh_done_cb(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *edata, void *user_ctx)
    {
        LCD_UNUSED(edata);

        dpi_panel_t *dpi_panel = __containerof(panel, dpi_panel_t, base);
        mp_lcd_dsi_bus_obj_t *self = (mp_lcd_dsi_bus_obj_t *)user_ctx;

        // refresh counter, and the swap log when the panel moves to another
        // buffer: this refresh is the first to show the frame in it
        int64_t now = esp_timer_get_time();
        uint32_t refresh = self->refresh_count + 1;
        self->refresh_count = refresh;
        self->last_refresh_us = now;
        int idx = dpi_panel->cur_fb_index;
        if (idx != self->scan_fb_index) {
            self->scan_fb_index = idx;
            dsi_swap_log_t *log = self->swap_log;
            uint32_t n = self->swap_log_n;
            if (log != NULL && n < self->swap_log_size) {
                log[n].t_us = now;
                log[n].seq = idx < 3 ? self->fb_seq[idx] : 0;
                log[n].refresh = refresh;
                self->swap_log_n = n + 1;
            }
        }

        if (self->triple) {
            // flush-ready was reported when the buffer was queued; only note
            // that the queued buffer is now the one scanned out
            if (self->swap_pending && dsi_buf_in_fb(self, dpi_panel->fbs[dpi_panel->cur_fb_index], self->pending_buf)) {
                self->swap_pending = false;
            }
            return false;
        }

        if (!self->trans_done && dsi_buf_in_fb(self, dpi_panel->fbs[dpi_panel->cur_fb_index], self->transmitting_buf)) {
            if (self->callback != mp_const_none && mp_obj_is_callable(self->callback)) {
                cb_isr(self->callback);
            }
            self->trans_done = true;
        }

        return false;
    }


    static mp_obj_t mp_lcd_dsi_bus_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args)
    {
        enum {
            ARG_bus_id,
            ARG_data_lanes,
            ARG_freq,
            ARG_virtual_channel,
            ARG_hsync_front_porch,
            ARG_hsync_back_porch,
            ARG_hsync_pulse_width,
            ARG_vsync_front_porch,
            ARG_vsync_back_porch,
            ARG_vsync_pulse_width,
            ARG_dpi_clock_freq,
            ARG_phy_ldo_channel,
            ARG_phy_ldo_voltage_mv,
            ARG_rotation
        };

        const mp_arg_t make_new_args[] = {
            { MP_QSTR_bus_id,             MP_ARG_INT  | MP_ARG_KW_ONLY | MP_ARG_REQUIRED       },
            { MP_QSTR_data_lanes,         MP_ARG_INT  | MP_ARG_KW_ONLY | MP_ARG_REQUIRED       },
            { MP_QSTR_freq,               MP_ARG_INT  | MP_ARG_KW_ONLY | MP_ARG_REQUIRED       },  // lane bit rate, Mbps
            { MP_QSTR_virtual_channel,    MP_ARG_INT  | MP_ARG_KW_ONLY | MP_ARG_REQUIRED       },
            { MP_QSTR_hsync_front_porch,  MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = 0       } },
            { MP_QSTR_hsync_back_porch,   MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = 0       } },
            { MP_QSTR_hsync_pulse_width,  MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = 1       } },
            { MP_QSTR_vsync_front_porch,  MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = 0       } },
            { MP_QSTR_vsync_back_porch,   MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = 0       } },
            { MP_QSTR_vsync_pulse_width,  MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = 1       } },
            { MP_QSTR_dpi_clock_freq,     MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = 0       } },  // DPI pixel clock, MHz; 0 = same number as freq
            { MP_QSTR_phy_ldo_channel,    MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = -1      } },  // internal LDO channel powering the DSI PHY (ESP32-P4 boards: 3), -1 = not managed here
            { MP_QSTR_phy_ldo_voltage_mv, MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = 2500    } },
            { MP_QSTR_rotation,           MP_ARG_INT  | MP_ARG_KW_ONLY, { .u_int = 0       } }   // 0/90/180/270 degrees (LVGL's sense); the PPA rotates every frame into the panel
        };

        mp_arg_val_t args[MP_ARRAY_SIZE(make_new_args)];
        mp_arg_parse_all_kw_array(
            n_args,
            n_kw,
            all_args,
            MP_ARRAY_SIZE(make_new_args),
            make_new_args,
            args
        );

        // one DSI bus at a time: the previous one must have released the hardware
        mp_obj_t active = MP_STATE_VM(lcd_dsi_bus_active);
        if (active != MP_OBJ_NULL) {
            mp_lcd_dsi_bus_obj_t *prev = (mp_lcd_dsi_bus_obj_t *)MP_OBJ_TO_PTR(active);
            if (prev->bus_handle != NULL || prev->phy_ldo_handle != NULL || prev->view1 != NULL) {
                mp_raise_msg(&mp_type_RuntimeError, MP_ERROR_TEXT("a DSIBus is already in use: deinit() it or soft reset first"));
                return mp_const_none;
            }
        }

        // create new object
        mp_lcd_dsi_bus_obj_t *self = m_new_obj(mp_lcd_dsi_bus_obj_t);
        memset(self, 0, sizeof(mp_lcd_dsi_bus_obj_t));
        self->base.type = &mp_lcd_dsi_bus_type;
        MP_STATE_VM(lcd_dsi_bus_active) = MP_OBJ_FROM_PTR(self);

        self->callback = mp_const_none;

        self->bus_config.bus_id = (int)args[ARG_bus_id].u_int;
        self->bus_config.num_data_lanes = (uint8_t)args[ARG_data_lanes].u_int;
        self->bus_config.lane_bit_rate_mbps = (uint32_t)args[ARG_freq].u_int;
        self->bus_config.phy_clk_src = 0;   // 0 = let ESP-IDF pick; MIPI_DSI_PHY_CLK_SRC_DEFAULT is PLL_F20M, which aborts on rev 3.x

        self->panel_io_config.virtual_channel = (uint8_t)args[ARG_virtual_channel].u_int;

        self->panel_config.virtual_channel = (uint8_t)args[ARG_virtual_channel].u_int;
        self->panel_config.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT;
        self->panel_config.dpi_clock_freq_mhz = args[ARG_dpi_clock_freq].u_int > 0 ? (uint32_t)args[ARG_dpi_clock_freq].u_int : (uint32_t)args[ARG_freq].u_int;

        self->panel_config.video_timing.hsync_back_porch = (uint32_t)args[ARG_hsync_back_porch].u_int;
        self->panel_config.video_timing.hsync_pulse_width = (uint32_t)args[ARG_hsync_pulse_width].u_int;
        self->panel_config.video_timing.hsync_front_porch = (uint32_t)args[ARG_hsync_front_porch].u_int;
        self->panel_config.video_timing.vsync_back_porch = (uint32_t)args[ARG_vsync_back_porch].u_int;
        self->panel_config.video_timing.vsync_pulse_width = (uint32_t)args[ARG_vsync_pulse_width].u_int;
        self->panel_config.video_timing.vsync_front_porch = (uint32_t)args[ARG_vsync_front_porch].u_int;

        self->panel_config.num_fbs = 0;

        self->phy_ldo_channel = (int)args[ARG_phy_ldo_channel].u_int;
        self->phy_ldo_voltage_mv = (int)args[ARG_phy_ldo_voltage_mv].u_int;

        self->rotation = (int)args[ARG_rotation].u_int;
        if (self->rotation != 0 && self->rotation != 90 && self->rotation != 180 && self->rotation != 270) {
            mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("rotation must be 0, 90, 180 or 270 (%d)"), self->rotation);
            return mp_const_none;
        }
        #if !SOC_PPA_SUPPORTED
        if (self->rotation != 0) {
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("rotation needs a PPA (pixel processing accelerator), this chip has none"));
            return mp_const_none;
        }
        #endif

        LCD_DEBUG_PRINT("bus_id=%d\n", self->bus_config.bus_id)
        LCD_DEBUG_PRINT("num_data_lanes=%d\n", self->bus_config.num_data_lanes)
        LCD_DEBUG_PRINT("lane_bit_rate_mbps=%d\n",self->bus_config.lane_bit_rate_mbps)
        LCD_DEBUG_PRINT("virtual_channel=%d\n", self->panel_io_config.virtual_channel)
        LCD_DEBUG_PRINT("dpi_clock_freq_mhz=%d\n", self->panel_config.dpi_clock_freq_mhz)
        LCD_DEBUG_PRINT("hsync_front_porch=%d\n", self->panel_config.video_timing.hsync_front_porch)
        LCD_DEBUG_PRINT("hsync_back_porch=%d\n", self->panel_config.video_timing.hsync_back_porch)
        LCD_DEBUG_PRINT("hsync_pulse_width=%d\n", self->panel_config.video_timing.hsync_pulse_width)
        LCD_DEBUG_PRINT("vsync_front_porch=%d\n", self->panel_config.video_timing.vsync_front_porch)
        LCD_DEBUG_PRINT("vsync_back_porch=%d\n", self->panel_config.video_timing.vsync_back_porch)
        LCD_DEBUG_PRINT("vsync_pulse_width=%d\n", self->panel_config.video_timing.vsync_pulse_width)
        LCD_DEBUG_PRINT("phy_ldo_channel=%d\n", self->phy_ldo_channel)
        LCD_DEBUG_PRINT("rotation=%d\n", self->rotation)

        self->panel_io_handle.get_lane_count = &dsi_get_lane_count;
        self->panel_io_handle.del = &dsi_del;
        self->panel_io_handle.tx_color = &dsi_tx_color;
        self->panel_io_handle.allocate_framebuffer = &dsi_allocate_framebuffer;
        self->panel_io_handle.free_framebuffer = &dsi_free_framebuffer;
        self->panel_io_handle.init = &dsi_init;

        return MP_OBJ_FROM_PTR(self);
    }


    mp_lcd_err_t dsi_init(mp_obj_t obj, uint16_t width, uint16_t height, uint8_t bpp, uint32_t buffer_size, bool rgb565_byte_swap, uint8_t cmd_bits, uint8_t param_bits)
    {
        LCD_DEBUG_PRINT("dsi_init(self, width=%i, height=%i, bpp=%i, buffer_size=%lu, rgb565_byte_swap=%i, cmd_bits=%i, param_bits=%i)\n", width, height, bpp, buffer_size, (uint8_t)rgb565_byte_swap, cmd_bits, param_bits)

        LCD_UNUSED(buffer_size);

        mp_lcd_dsi_bus_obj_t *self = (mp_lcd_dsi_bus_obj_t *)obj;

        if (self->panel_handle != NULL) {
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("DSIBus is already initialized"));
            return LCD_ERR_INVALID_STATE;
        }

        switch(bpp) {
            case 16:
                self->panel_config.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565;
                break;
            case 18:
                self->panel_config.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB666;
                break;
            case 24:
                self->panel_config.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB888;
                break;
            default:
                mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("unsupported bits per pixel (%d)"), bpp);
                return LCD_ERR_INVALID_ARG;
        }

        // Screen-sized buffers become the DPI panel's own frame buffers (zero
        // copy); smaller ones stay LVGL's and every area is copied (partial).
        uint32_t full_frame_size = (uint32_t)width * (uint32_t)height * (uint32_t)bpp / 8;

        if (self->view1 == NULL) {
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("DSIBus frame buffers must be created with allocate_framebuffer()"));
            return LCD_ERR_INVALID_ARG;
        }

        if (self->buffer_size > full_frame_size) {
            mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("DSIBus frame buffers are larger than the screen (%lu bytes, max %lu)"), self->buffer_size, full_frame_size);
            return LCD_ERR_INVALID_ARG;
        }

        self->partial = self->buffer_size != full_frame_size;
        self->triple = self->view3 != NULL;

        if (self->triple && (self->partial || self->rotation != 0)) {
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("a third frame buffer works only unrotated, with screen-sized buffers"));
            return LCD_ERR_INVALID_ARG;
        }
        self->swap_pending = false;
        self->pending_buf = NULL;
        self->refresh_count = 0;
        self->last_refresh_us = 0;
        self->frame_seq = 0;
        memset(self->fb_seq, 0, sizeof(self->fb_seq));
        self->scan_fb_index = -1;

        if (self->partial) {
            // the panel scans out one frame buffer of its own, areas are copied in
            self->panel_config.num_fbs = 1;
        }

        // LVGL renders in the frame buffers' own byte order; nothing here to swap.
        self->rgb565_byte_swap = false;
        self->bpp = bpp;

        if (self->rotation == 90 || self->rotation == 270) {
            self->lvgl_width = (uint32_t)height;
            self->lvgl_height = (uint32_t)width;
        } else {
            self->lvgl_width = (uint32_t)width;
            self->lvgl_height = (uint32_t)height;
        }

        if (self->rotation != 0) {
            if (bpp == 18) {
                mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("rotation works with 16 and 24 bits per pixel, not 18"));
                return LCD_ERR_INVALID_ARG;
            }
            if (!self->partial) {
                // the rotated frame goes into the panel's back buffer while the
                // front one is scanned out, whatever LVGL's own buffering is
                self->panel_config.num_fbs = 2;
            }
        }

        self->panel_config.video_timing.h_size = (uint32_t)width;
        self->panel_config.video_timing.v_size = (uint32_t)height;

        self->panel_io_config.lcd_cmd_bits = (int)cmd_bits;
        self->panel_io_config.lcd_param_bits = (int)param_bits;

        LCD_DEBUG_PRINT("lcd_cmd_bits=%d\n", self->panel_io_config.lcd_cmd_bits)
        LCD_DEBUG_PRINT("lcd_param_bits=%d\n", self->panel_io_config.lcd_param_bits)
        LCD_DEBUG_PRINT("h_size=%d\n", self->panel_config.video_timing.h_size)
        LCD_DEBUG_PRINT("v_size=%d\n", self->panel_config.video_timing.v_size)
        LCD_DEBUG_PRINT("pixel_format=%d\n", self->panel_config.pixel_format)
        LCD_DEBUG_PRINT("num_fbs=%d\n", self->panel_config.num_fbs)

        esp_err_t ret;

        if (self->phy_ldo_channel >= 0 && self->phy_ldo_handle == NULL) {
            // The MIPI DSI PHY is powered by one of the ESP32-P4's internal
            // LDOs (channel 3 on the Espressif and Waveshare boards); without
            // it the bus never comes up.
            esp_ldo_channel_config_t ldo_cfg = {
                .chan_id = self->phy_ldo_channel,
                .voltage_mv = self->phy_ldo_voltage_mv,
            };
            ret = esp_ldo_acquire_channel(&ldo_cfg, &self->phy_ldo_handle);
            if (ret != 0) {
                mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_ldo_acquire_channel)"), ret);
                return ret;
            }
        }

        ret = esp_lcd_new_dsi_bus(&self->bus_config, &self->bus_handle);

        if (ret != 0) {
            mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_lcd_new_dsi_bus)"), ret);
            return ret;
        }

        // DCS commands and parameters go through the DBI panel IO
        ret = esp_lcd_new_panel_io_dbi(self->bus_handle, &self->panel_io_config, &self->panel_io_handle.panel_io);

        if (ret != 0) {
            mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_lcd_new_panel_io_dbi)"), ret);
            return ret;
        }

        // Creating the DPI panel allocates its frame buffers (in PSRAM); the
        // video stream itself is not started here but by the first tx_color,
        // so the display driver can configure the panel over DCS first, the
        // order Espressif's own MIPI panel drivers use.
        ret = esp_lcd_new_panel_dpi(self->bus_handle, &self->panel_config, &self->panel_handle);

        if (ret != 0) {
            mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_lcd_new_panel_dpi)"), ret);
            return ret;
        }

        esp_lcd_dpi_panel_event_callbacks_t callbacks = {
            .on_refresh_done = &dsi_bus_refresh_done_cb
        };

        ret = esp_lcd_dpi_panel_register_event_callbacks(self->panel_handle, &callbacks, self);

        if (ret != 0) {
            mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_lcd_dpi_panel_register_event_callbacks)"), ret);
            return ret;
        }

        dpi_panel_t *dpi_panel = __containerof((esp_lcd_panel_t *)self->panel_handle, dpi_panel_t, base);
        self->panel_fbs[0] = dpi_panel->fbs[0];
        self->panel_fbs[1] = self->panel_config.num_fbs >= 2 ? dpi_panel->fbs[1] : NULL;
        self->panel_fbs[2] = self->panel_config.num_fbs == 3 ? dpi_panel->fbs[2] : NULL;

        if (self->rotation == 0 && !self->partial) {
            // Point the buffers handed out by allocate_framebuffer() at the DPI
            // panel's frame buffers and drop the interim allocations: LVGL
            // renders straight into what the panel scans out.
            heap_caps_free(self->view1->items);
            self->view1->items = (void *)self->panel_fbs[0];
            self->view1->len = self->buffer_size;

            if (self->view2 != NULL) {
                heap_caps_free(self->view2->items);
                self->view2->items = (void *)self->panel_fbs[1];
                self->view2->len = self->buffer_size;
            }

            if (self->view3 != NULL) {
                heap_caps_free(self->view3->items);
                self->view3->items = (void *)self->panel_fbs[2];
                self->view3->len = self->buffer_size;
            }
        } else if (self->rotation != 0) {
            #if SOC_PPA_SUPPORTED
            // LVGL keeps its own (logical, rotated) buffers; each finished
            // update (partial: each area) is rotated into the panel's (back)
            // buffer by the PPA.
            ppa_client_config_t ppa_cfg = {
                .oper_type = PPA_OPERATION_SRM,
                .max_pending_trans_num = 1,
            };
            ret = ppa_register_client(&ppa_cfg, &self->ppa_client);

            if (ret != 0) {
                mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(ppa_register_client)"), ret);
                return ret;
            }

            uint32_t line = dsi_cache_line_size();
            self->fb_size_aligned = (full_frame_size + line - 1) / line * line;
            self->back_fb_index = self->partial ? 0 : 1;
            #endif
        }
        // partial and unrotated: LVGL's buffers stay as allocated, the DPI
        // driver's draw_bitmap copies each area into its frame buffer

        LCD_DEBUG_PRINT("fb1=%p fb2=%p rotation=%d\n", self->view1->items, self->view2 != NULL ? self->view2->items : NULL, self->rotation)

        return LCD_OK;
    }


    // Releases everything the bus holds in ESP-IDF. Never raises, so it can
    // run on soft reset; on failure *failed names the call that failed.
    static esp_err_t dsi_teardown(mp_lcd_dsi_bus_obj_t *self, const char **failed)
    {
        esp_err_t ret;

        if (self->swap_log != NULL) {
            dsi_swap_log_t *log = self->swap_log;
            self->swap_log = NULL;
            heap_caps_free(log);
        }

        if (self->panel_handle == NULL) {
            // never initialized: free the interim buffers of allocate_framebuffer()
            if (self->view1 != NULL) {
                heap_caps_free(self->view1->items);
                self->view1->items = NULL;
                self->view1->len = 0;
                self->view1 = NULL;
            }
            if (self->view2 != NULL) {
                heap_caps_free(self->view2->items);
                self->view2->items = NULL;
                self->view2->len = 0;
                self->view2 = NULL;
            }
            if (self->view3 != NULL) {
                heap_caps_free(self->view3->items);
                self->view3->items = NULL;
                self->view3->len = 0;
                self->view3 = NULL;
            }
        }

        if (self->panel_handle != NULL) {
            ret = esp_lcd_panel_del(self->panel_handle);
            if (ret != 0) {
                *failed = "esp_lcd_panel_del";
                return ret;
            }
            self->panel_handle = NULL;
            self->panel_started = false;
            self->panel_fbs[0] = NULL;
            self->panel_fbs[1] = NULL;
            self->panel_fbs[2] = NULL;
            self->swap_pending = false;

            // zero copy: the frame buffers went with the panel; rotated or
            // partial: LVGL's buffers are our own allocations
            bool own_buffers = self->rotation != 0 || self->partial;
            if (self->view1 != NULL) {
                if (own_buffers) {
                    heap_caps_free(self->view1->items);
                }
                self->view1->items = NULL;
                self->view1->len = 0;
                self->view1 = NULL;
            }
            if (self->view2 != NULL) {
                if (own_buffers) {
                    heap_caps_free(self->view2->items);
                }
                self->view2->items = NULL;
                self->view2->len = 0;
                self->view2 = NULL;
            }
            if (self->view3 != NULL) {
                // only ever zero copy (unrotated, screen-sized)
                self->view3->items = NULL;
                self->view3->len = 0;
                self->view3 = NULL;
            }
        }

        #if SOC_PPA_SUPPORTED
        if (self->ppa_client != NULL) {
            ppa_unregister_client(self->ppa_client);
            self->ppa_client = NULL;
        }
        #endif

        if (self->panel_io_handle.panel_io != NULL) {
            ret = esp_lcd_panel_io_del(self->panel_io_handle.panel_io);
            if (ret != 0) {
                *failed = "esp_lcd_panel_io_del";
                return ret;
            }
            self->panel_io_handle.panel_io = NULL;
        }

        if (self->bus_handle != NULL) {
            ret = esp_lcd_del_dsi_bus(self->bus_handle);
            if (ret != 0) {
                *failed = "esp_lcd_del_dsi_bus";
                return ret;
            }
            self->bus_handle = NULL;
        }

        if (self->phy_ldo_handle != NULL) {
            esp_ldo_release_channel(self->phy_ldo_handle);
            self->phy_ldo_handle = NULL;
        }

        if (MP_STATE_VM(lcd_dsi_bus_active) == MP_OBJ_FROM_PTR(self)) {
            MP_STATE_VM(lcd_dsi_bus_active) = MP_OBJ_NULL;
        }

        return ESP_OK;
    }


    mp_lcd_err_t dsi_del(mp_obj_t obj)
    {
        LCD_DEBUG_PRINT("dsi_del(self)\n")

        const char *failed = "";
        esp_err_t ret = dsi_teardown((mp_lcd_dsi_bus_obj_t *)obj, &failed);

        if (ret != ESP_OK) {
            mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(%s)"), ret, failed);
        }
        return ret;
    }


    // Called from the esp32 port's soft_reset_exit (injected by builder/esp32.py),
    // before the heap is swept: the DSI bus, the PHY LDO and the DPI panel with
    // its frame buffers live in ESP-IDF, not on the MicroPython heap, and would
    // otherwise stay claimed, so the next DSIBus() after a soft reset failed.
    void mp_lcd_dsi_bus_deinit_all(void)
    {
        mp_obj_t active = MP_STATE_VM(lcd_dsi_bus_active);
        MP_STATE_VM(lcd_dsi_bus_active) = MP_OBJ_NULL;

        if (active != MP_OBJ_NULL) {
            const char *failed = "";
            esp_err_t ret = dsi_teardown((mp_lcd_dsi_bus_obj_t *)MP_OBJ_TO_PTR(active), &failed);
            if (ret != ESP_OK) {
                mp_printf(&mp_plat_print, "DSIBus: soft reset cleanup failed: %d(%s)\n", ret, failed);
            }
        }
    }

    // keeps the bus that owns the ESP-IDF resources reachable for the GC
    MP_REGISTER_ROOT_POINTER(mp_obj_t lcd_dsi_bus_active);


    mp_lcd_err_t dsi_get_lane_count(mp_obj_t obj, uint8_t *lane_count)
    {
        mp_lcd_dsi_bus_obj_t *self = (mp_lcd_dsi_bus_obj_t *)obj;
        *lane_count = (uint8_t)self->bus_config.num_data_lanes;

        LCD_DEBUG_PRINT("dsi_get_lane_count(self)-> %d\n", (uint8_t)self->bus_config.num_data_lanes)

        return LCD_OK;
    }


    mp_obj_t dsi_free_framebuffer(mp_obj_t obj, mp_obj_t buf)
    {
        mp_lcd_dsi_bus_obj_t *self = (mp_lcd_dsi_bus_obj_t *)obj;

        if (self->panel_handle != NULL) {
            // once initialized the buffers belong to the DPI panel (see dsi_del)
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("Unable to free buffer"));
            return mp_const_none;
        }

        mp_obj_array_t *array_buf = (mp_obj_array_t *)MP_OBJ_TO_PTR(buf);
        void *item_buf = array_buf->items;

        if (array_buf == self->view1) {
            heap_caps_free(item_buf);
            array_buf->items = NULL;
            array_buf->len = 0;
            self->view1 = self->view2;
            self->view2 = self->view3;
            self->view3 = NULL;
            LCD_DEBUG_PRINT("dsi_free_framebuffer(self, buf=1)\n")
        } else if (array_buf == self->view2) {
            heap_caps_free(item_buf);
            array_buf->items = NULL;
            array_buf->len = 0;
            self->view2 = self->view3;
            self->view3 = NULL;
            LCD_DEBUG_PRINT("dsi_free_framebuffer(self, buf=2)\n")
        } else if (array_buf == self->view3) {
            heap_caps_free(item_buf);
            array_buf->items = NULL;
            array_buf->len = 0;
            self->view3 = NULL;
            LCD_DEBUG_PRINT("dsi_free_framebuffer(self, buf=3)\n")
        } else {
            mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("No matching buffer found"));
            return mp_const_none;
        }

        self->panel_config.num_fbs = self->view1 == NULL ? 0 : (self->view2 == NULL ? 1 : (self->view3 == NULL ? 2 : 3));

        return mp_const_none;
    }


    mp_obj_t dsi_allocate_framebuffer(mp_obj_t obj, uint32_t size, uint32_t caps)
    {
        LCD_DEBUG_PRINT("dsi_allocate_framebuffer(self, size=%lu, caps=%lu)\n", size, caps)

        mp_lcd_dsi_bus_obj_t *self = (mp_lcd_dsi_bus_obj_t *)obj;

        if (self->panel_handle != NULL) {
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("DSIBus is already initialized"));
            return mp_const_none;
        }

        if (self->view3 != NULL) {
            mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("There is a maximum of 3 frame buffers allowed"));
            return mp_const_none;
        }

        if (self->view1 != NULL && self->buffer_size != size) {
            mp_raise_msg_varg(&mp_type_MemoryError, MP_ERROR_TEXT("Frame buffer sizes do not match (%lu)"), size);
            return mp_const_none;
        }

        // A real buffer for now, so the memoryview is always valid; once the
        // bus is initialized it is repointed at the frame buffer the DPI panel
        // driver allocated itself and this one is freed again (dsi_init).
        void *buf = heap_caps_aligned_calloc(dsi_cache_line_size(), 1, size, caps);

        if (buf == NULL) {
            mp_raise_msg_varg(&mp_type_MemoryError, MP_ERROR_TEXT("Not enough memory available (%lu)"), size);
            return mp_const_none;
        }

        mp_obj_array_t *view = MP_OBJ_TO_PTR(mp_obj_new_memoryview(BYTEARRAY_TYPECODE, size, buf));
        view->typecode |= 0x80; // used to indicate writable buffer

        if (self->view1 == NULL) {
            self->buffer_size = size;
            self->buffer_flags = caps;
            self->view1 = view;
            self->panel_config.num_fbs = 1;
        } else if (self->view2 == NULL) {
            self->view2 = view;
            self->panel_config.num_fbs = 2;
        } else {
            self->view3 = view;
            self->panel_config.num_fbs = 3;
        }

        return MP_OBJ_FROM_PTR(view);
    }


    mp_lcd_err_t dsi_tx_color(mp_obj_t obj, int lcd_cmd, void *color, size_t color_size, int x_start, int y_start, int x_end, int y_end, uint8_t rotation, bool last_update)
    {
        LCD_DEBUG_PRINT("dsi_tx_color(self, lcd_cmd=%d, color, color_size=%d, x_start=%d, y_start=%d, x_end=%d, y_end=%d, last_update=%d)\n", lcd_cmd, color_size, x_start, y_start, x_end, y_end, (int)last_update)

        LCD_UNUSED(lcd_cmd);
        LCD_UNUSED(color_size);
        LCD_UNUSED(rotation);

        mp_lcd_dsi_bus_obj_t *self = (mp_lcd_dsi_bus_obj_t *)obj;
        esp_err_t ret;

        if (self->panel_handle == NULL) {
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("DSIBus is not initialized"));
            return LCD_ERR_INVALID_STATE;
        }

        if (!self->panel_started) {
            // First flush: the panel has been configured by now, start the
            // DPI video stream.
            ret = esp_lcd_panel_init(self->panel_handle);

            if (ret != 0) {
                mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_lcd_panel_init)"), ret);
                return ret;
            }
            self->panel_started = true;
        }

        if (self->partial) {
            // LVGL areas are inclusive
            int w = x_end - x_start + 1;
            int h = y_end - y_start + 1;

            #if SOC_PPA_SUPPORTED
            if (self->rotation != 0) {
                // Rotate this area into its place in the panel's frame buffer.
                // The PPA turns counter-clockwise, as LVGL's rotation does; for
                // a logical picture W x H a pixel (x, y) lands at
                //    90: (y, W-1-x)   180: (W-1-x, H-1-y)   270: (H-1-y, x)
                int lw = (int)self->lvgl_width;
                int lh = (int)self->lvgl_height;
                ppa_srm_color_mode_t cm = self->bpp == 16 ? PPA_SRM_COLOR_MODE_RGB565 : PPA_SRM_COLOR_MODE_RGB888;

                ppa_srm_oper_config_t op = { 0 };
                op.in.buffer = color;
                op.in.pic_w = w;
                op.in.pic_h = h;
                op.in.block_w = w;
                op.in.block_h = h;
                op.in.block_offset_x = 0;
                op.in.block_offset_y = 0;
                op.in.srm_cm = cm;
                op.out.buffer = self->panel_fbs[0];
                op.out.buffer_size = self->fb_size_aligned;
                op.out.pic_w = self->panel_config.video_timing.h_size;
                op.out.pic_h = self->panel_config.video_timing.v_size;
                if (self->rotation == 90) {
                    op.out.block_offset_x = y_start;
                    op.out.block_offset_y = lw - 1 - x_end;
                    op.rotation_angle = PPA_SRM_ROTATION_ANGLE_90;
                } else if (self->rotation == 180) {
                    op.out.block_offset_x = lw - 1 - x_end;
                    op.out.block_offset_y = lh - 1 - y_end;
                    op.rotation_angle = PPA_SRM_ROTATION_ANGLE_180;
                } else {
                    op.out.block_offset_x = lh - 1 - y_end;
                    op.out.block_offset_y = x_start;
                    op.rotation_angle = PPA_SRM_ROTATION_ANGLE_270;
                }
                op.out.srm_cm = cm;
                op.scale_x = 1.0f;
                op.scale_y = 1.0f;
                op.mode = PPA_TRANS_MODE_BLOCKING;

                ret = ppa_do_scale_rotate_mirror(self->ppa_client, &op);

                if (ret != 0) {
                    mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(ppa_do_scale_rotate_mirror)"), ret);
                    return ret;
                }
            } else
            #endif
            {
                // not one of the panel's frame buffers: the DPI driver copies
                // the area into its frame buffer and writes the cache back
                ret = esp_lcd_panel_draw_bitmap(self->panel_handle, x_start, y_start, x_start + w, y_start + h, color);

                if (ret != 0) {
                    mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_lcd_panel_draw_bitmap)"), ret);
                    return ret;
                }
            }

            // the area has been copied, LVGL's buffer is free again
            self->trans_done = true;
            self->transmitting_buf = NULL;

            if (self->callback != mp_const_none && mp_obj_is_callable(self->callback)) {
                mp_call_function_n_kw(self->callback, 0, 0, NULL);
            }
            return LCD_OK;
        }

        #if SOC_PPA_SUPPORTED
        if (self->rotation != 0) {
            if (!last_update) {
                // more areas of this update follow; LVGL's buffer is complete
                // only after the last one, nothing to rotate yet
                self->trans_done = true;

                if (self->callback != mp_const_none && mp_obj_is_callable(self->callback)) {
                    mp_call_function_n_kw(self->callback, 0, 0, NULL);
                }
                return LCD_OK;
            }

            // LVGL's buffer (the one this area lives in) holds the whole
            // logical picture: rotate all of it into the panel's back buffer.
            const uint8_t *base = NULL;
            if (self->view1 != NULL && dsi_buf_in_fb(self, (const uint8_t *)self->view1->items, color)) {
                base = (const uint8_t *)self->view1->items;
            } else if (self->view2 != NULL && dsi_buf_in_fb(self, (const uint8_t *)self->view2->items, color)) {
                base = (const uint8_t *)self->view2->items;
            } else {
                mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("flushed buffer is not a DSIBus frame buffer"));
                return LCD_ERR_INVALID_ARG;
            }

            uint8_t *dst = self->panel_fbs[self->back_fb_index];
            dsi_note_frame(self, dst);
            ppa_srm_color_mode_t cm = self->bpp == 16 ? PPA_SRM_COLOR_MODE_RGB565 : PPA_SRM_COLOR_MODE_RGB888;

            ppa_srm_oper_config_t op = { 0 };
            op.in.buffer = base;
            op.in.pic_w = self->lvgl_width;
            op.in.pic_h = self->lvgl_height;
            op.in.block_w = self->lvgl_width;
            op.in.block_h = self->lvgl_height;
            op.in.block_offset_x = 0;
            op.in.block_offset_y = 0;
            op.in.srm_cm = cm;
            op.out.buffer = dst;
            op.out.buffer_size = self->fb_size_aligned;
            op.out.pic_w = self->panel_config.video_timing.h_size;
            op.out.pic_h = self->panel_config.video_timing.v_size;
            op.out.block_offset_x = 0;
            op.out.block_offset_y = 0;
            op.out.srm_cm = cm;
            // LVGL's rotation and the PPA's are both counter-clockwise
            op.rotation_angle = self->rotation == 90 ? PPA_SRM_ROTATION_ANGLE_90 :
                                self->rotation == 180 ? PPA_SRM_ROTATION_ANGLE_180 :
                                PPA_SRM_ROTATION_ANGLE_270;
            op.scale_x = 1.0f;
            op.scale_y = 1.0f;
            op.mode = PPA_TRANS_MODE_BLOCKING;

            ret = ppa_do_scale_rotate_mirror(self->ppa_client, &op);

            if (ret != 0) {
                mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(ppa_do_scale_rotate_mirror)"), ret);
                return ret;
            }

            self->trans_done = false;
            self->transmitting_buf = NULL;

            // whole-buffer "draw": cache write-back plus the swap to this buffer
            // at the next frame boundary; the refresh-done interrupt reports it
            ret = esp_lcd_panel_draw_bitmap(
                self->panel_handle,
                0,
                0,
                (int)self->panel_config.video_timing.h_size,
                (int)self->panel_config.video_timing.v_size,
                dst
            );

            if (ret != 0) {
                mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_lcd_panel_draw_bitmap)"), ret);
                return ret;
            }

            self->transmitting_buf = dst;
            self->back_fb_index ^= 1;
            return LCD_OK;
        }
        #endif

        // LVGL renders into the panel's frame buffer itself (FULL or DIRECT
        // render mode); color is the start of that buffer in both modes.
        if (!last_update) {
            // One of several areas of the same update (DIRECT mode): the
            // pixels are in the back buffer, LVGL can carry on with the next
            // area right away. The buffer is shown after the last area.
            self->trans_done = true;

            if (self->callback != mp_const_none && mp_obj_is_callable(self->callback)) {
                mp_call_function_n_kw(self->callback, 0, 0, NULL);
            }
            return LCD_OK;
        }

        if (self->triple) {
            // Triple buffering: wait only while the previous update is still
            // queued (the DPI driver holds one pending buffer), then queue
            // this one and report flush-ready at once. LVGL goes on to render
            // into the third buffer, which is neither scanned out nor queued.
            int64_t deadline = esp_timer_get_time() + 100000;
            while (self->swap_pending) {
                if (esp_timer_get_time() > deadline) {
                    break;
                }
            }

            dsi_note_frame(self, color);
            self->pending_buf = color;
            self->swap_pending = true;

            // whole buffer, for the reasons given below
            ret = esp_lcd_panel_draw_bitmap(
                self->panel_handle,
                0,
                0,
                (int)self->panel_config.video_timing.h_size,
                (int)self->panel_config.video_timing.v_size,
                color
            );

            if (ret != 0) {
                self->swap_pending = false;
                mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_lcd_panel_draw_bitmap)"), ret);
                return ret;
            }

            self->trans_done = true;
            self->transmitting_buf = NULL;

            if (self->callback != mp_const_none && mp_obj_is_callable(self->callback)) {
                mp_call_function_n_kw(self->callback, 0, 0, NULL);
            }
            return LCD_OK;
        }

        self->trans_done = false;
        self->transmitting_buf = NULL;

        // Last area: write the CPU cache of the whole buffer back and swap to
        // it at the next frame boundary. The whole buffer, not just the area:
        // in DIRECT mode LVGL also updated it outside the flushed areas (it
        // copies the previous frame's areas over before rendering, without a
        // flush) and earlier areas of this update have not been written back.
        // The DPI driver takes a pointer into one of its frame buffers as
        // "already in place": it writes back rows y_start..y_end of that
        // buffer and makes it the one scanned out from the next frame on.
        LCD_UNUSED(x_start);
        LCD_UNUSED(y_start);
        LCD_UNUSED(x_end);
        LCD_UNUSED(y_end);

        dsi_note_frame(self, color);
        ret = esp_lcd_panel_draw_bitmap(
            self->panel_handle,
            0,
            0,
            (int)self->panel_config.video_timing.h_size,
            (int)self->panel_config.video_timing.v_size,
            color
        );

        if (ret != 0) {
            mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("%d(esp_lcd_panel_draw_bitmap)"), ret);
            return ret;
        }

        // Completion is reported from the refresh-done interrupt
        // (dsi_bus_refresh_done_cb); with no callback registered the generic
        // tx_color method busy-waits on trans_done.
        self->transmitting_buf = color;

        // Wait for the swap before returning. The buffer this one replaces is
        // still scanned out until the next frame boundary, and in FULL mode
        // LVGL starts rendering the next update into it as soon as this flush
        // returns (it waits for flush-ready only before its next flush, not
        // before rendering): the panel would show parts of two updates,
        // cycling in and out as LVGL's timer drifts against the 60 Hz frame.
        // Espressif's esp_lvgl_port waits for vsync in its flush callback the
        // same way. At most one frame (about 17 ms); the timeout only guards
        // against a stopped video stream.
        int64_t deadline = esp_timer_get_time() + 100000;
        while (!*(volatile bool *)&self->trans_done) {
            if (esp_timer_get_time() > deadline) {
                break;
            }
        }

        return LCD_OK;
    }


    // esp_timer time on MicroPython's ticks_us() clock, for time.ticks_diff()
    static mp_obj_t dsi_ticks_us(int64_t t)
    {
        return MP_OBJ_NEW_SMALL_INT((mp_int_t)(t & (MICROPY_PY_TIME_TICKS_PERIOD - 1)));
    }


    // get_refresh_count() -> (refreshes, ticks_us of the last one, frames flushed)
    // Refreshes are the panel's end-of-frame interrupts since the bus was
    // initialized (about 60 a second); frames count the updates queued for
    // scan-out (screen-sized or rotated buffers).
    static mp_obj_t mp_lcd_dsi_bus_get_refresh_count(mp_obj_t obj)
    {
        mp_lcd_dsi_bus_obj_t *self = MP_OBJ_TO_PTR(obj);
        mp_obj_t items[3] = {
            mp_obj_new_int_from_uint(self->refresh_count),
            dsi_ticks_us(self->last_refresh_us),
            mp_obj_new_int_from_uint(self->frame_seq),
        };
        return mp_obj_new_tuple(3, items);
    }

    static MP_DEFINE_CONST_FUN_OBJ_1(mp_lcd_dsi_bus_get_refresh_count_obj, mp_lcd_dsi_bus_get_refresh_count);


    // refresh_log(n) starts logging up to n frame swaps (any earlier log is
    // dropped); refresh_log() stops and returns the log as a list of
    // (ticks_us, frame, refresh): the panel refresh that first showed each
    // frame, the frame's number (frames flushed when it was queued, see
    // get_refresh_count) and that refresh's count. How many refreshes a frame
    // stayed up is the difference to the next entry's refresh.
    static mp_obj_t mp_lcd_dsi_bus_refresh_log(size_t n_args, const mp_obj_t *args)
    {
        mp_lcd_dsi_bus_obj_t *self = MP_OBJ_TO_PTR(args[0]);

        // detach first: the refresh interrupt only writes through swap_log
        dsi_swap_log_t *log = self->swap_log;
        self->swap_log = NULL;
        uint32_t n = self->swap_log_n;

        if (n_args > 1) {
            if (log != NULL) {
                heap_caps_free(log);
            }
            mp_int_t size = mp_obj_get_int(args[1]);
            if (size <= 0) {
                mp_raise_ValueError(MP_ERROR_TEXT("log size must be positive"));
            }
            log = heap_caps_malloc(size * sizeof(dsi_swap_log_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (log == NULL) {
                mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("no memory for the refresh log"));
            }
            self->swap_log_size = (uint32_t)size;
            self->swap_log_n = 0;
            self->swap_log = log;
            return mp_const_none;
        }

        mp_obj_t list = mp_obj_new_list(0, NULL);
        if (log == NULL) {
            return list;
        }
        for (uint32_t i = 0; i < n && i < self->swap_log_size; i++) {
            mp_obj_t entry[3] = {
                dsi_ticks_us(log[i].t_us),
                mp_obj_new_int_from_uint(log[i].seq),
                mp_obj_new_int_from_uint(log[i].refresh),
            };
            mp_obj_list_append(list, mp_obj_new_tuple(3, entry));
        }
        heap_caps_free(log);
        return list;
    }

    static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_lcd_dsi_bus_refresh_log_obj, 1, 2, mp_lcd_dsi_bus_refresh_log);


    // the generic bus methods (modlcd_bus.c) plus the refresh counter
    static const mp_rom_map_elem_t mp_lcd_dsi_bus_locals_dict_table[] = {
        { MP_ROM_QSTR(MP_QSTR_get_refresh_count),    MP_ROM_PTR(&mp_lcd_dsi_bus_get_refresh_count_obj) },
        { MP_ROM_QSTR(MP_QSTR_refresh_log),          MP_ROM_PTR(&mp_lcd_dsi_bus_refresh_log_obj)       },
        { MP_ROM_QSTR(MP_QSTR_get_lane_count),       MP_ROM_PTR(&mp_lcd_bus_get_lane_count_obj)       },
        { MP_ROM_QSTR(MP_QSTR_allocate_framebuffer), MP_ROM_PTR(&mp_lcd_bus_allocate_framebuffer_obj) },
        { MP_ROM_QSTR(MP_QSTR_free_framebuffer),     MP_ROM_PTR(&mp_lcd_bus_free_framebuffer_obj)     },
        { MP_ROM_QSTR(MP_QSTR_register_callback),    MP_ROM_PTR(&mp_lcd_bus_register_callback_obj)    },
        { MP_ROM_QSTR(MP_QSTR_tx_param),             MP_ROM_PTR(&mp_lcd_bus_tx_param_obj)             },
        { MP_ROM_QSTR(MP_QSTR_tx_color),             MP_ROM_PTR(&mp_lcd_bus_tx_color_obj)             },
        { MP_ROM_QSTR(MP_QSTR_rx_param),             MP_ROM_PTR(&mp_lcd_bus_rx_param_obj)             },
        { MP_ROM_QSTR(MP_QSTR_init),                 MP_ROM_PTR(&mp_lcd_bus_init_obj)                 },
        { MP_ROM_QSTR(MP_QSTR_deinit),               MP_ROM_PTR(&mp_lcd_bus_deinit_obj)               },
        { MP_ROM_QSTR(MP_QSTR___del__),              MP_ROM_PTR(&mp_lcd_bus_deinit_obj)               },
    };

    static MP_DEFINE_CONST_DICT(mp_lcd_dsi_bus_locals_dict, mp_lcd_dsi_bus_locals_dict_table);


    MP_DEFINE_CONST_OBJ_TYPE(
        mp_lcd_dsi_bus_type,
        MP_QSTR_DSIBus,
        MP_TYPE_FLAG_NONE,
        make_new, mp_lcd_dsi_bus_make_new,
        locals_dict, (mp_obj_dict_t *)&mp_lcd_dsi_bus_locals_dict
    );

#endif /*SOC_MIPI_DSI_SUPPORTED*/
