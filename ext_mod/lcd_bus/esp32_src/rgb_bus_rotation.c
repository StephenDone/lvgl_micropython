// Copyright (c) 2024 - 2025 Kevin G. Schlosser


#include "soc/soc_caps.h"

#if SOC_LCD_RGB_SUPPORTED
    // micropython includes
    #include "py/obj.h"
    #include "py/runtime.h"
    #include "py/gc.h"
    #include "py/stackctrl.h"

    #include "freertos/FreeRTOS.h"
    #include "freertos/task.h"
    #include "freertos/semphr.h"
    #include "freertos/event_groups.h"
    #include "freertos/idf_additions.h"
    #include "rom/ets_sys.h"
    #include "esp_system.h"
    #include "esp_cpu.h"
    #include "esp_timer.h"

    #include "esp_lcd_panel_ops.h"

    #include "rgb_bus.h"
    #include "rgb565_dither.h"

    #include <string.h>

    #define RGB_BIT_0 (1 << 0)


    void rgb_bus_event_init(rgb_bus_event_t *event)
    {
        event->handle = xEventGroupCreateStatic(&event->buffer);
    }


    void rgb_bus_event_delete(rgb_bus_event_t *event)
    {
        xEventGroupSetBits(event->handle, RGB_BIT_0);
        vEventGroupDelete(event->handle);

    }

    void rgb_bus_event_wait(rgb_bus_event_t *event)
    {
        xEventGroupWaitBits(event->handle, RGB_BIT_0, pdFALSE, pdTRUE, portMAX_DELAY);
    }


    bool rgb_bus_event_isset(rgb_bus_event_t *event)
    {
        return (bool)(xEventGroupGetBits(event->handle) & RGB_BIT_0);
    }


    bool rgb_bus_event_isset_from_isr(rgb_bus_event_t *event)
    {
        return (bool)(xEventGroupGetBitsFromISR(event->handle) & RGB_BIT_0);
    }


    void rgb_bus_event_set(rgb_bus_event_t *event)
    {
        xEventGroupSetBits(event->handle, RGB_BIT_0);
    }


    void rgb_bus_event_clear(rgb_bus_event_t *event)
    {
        xEventGroupClearBits(event->handle, RGB_BIT_0);
    }


    void rgb_bus_event_clear_from_isr(rgb_bus_event_t *event)
    {
        xEventGroupClearBitsFromISR(event->handle, RGB_BIT_0);
    }


    void rgb_bus_event_set_from_isr(rgb_bus_event_t *event)
    {
        xEventGroupSetBitsFromISR(event->handle, RGB_BIT_0, pdFALSE);
    }


    int rgb_bus_lock_acquire(rgb_bus_lock_t *lock, int32_t wait_ms)
    {
        return pdTRUE == xSemaphoreTake(lock->handle, wait_ms < 0 ? portMAX_DELAY : pdMS_TO_TICKS((uint16_t)wait_ms));
    }


    void rgb_bus_lock_release(rgb_bus_lock_t *lock)
    {
        xSemaphoreGive(lock->handle);
    }


    void rgb_bus_lock_release_from_isr(rgb_bus_lock_t *lock)
    {
        xSemaphoreGiveFromISR(lock->handle, pdFALSE);
    }


    void rgb_bus_lock_init(rgb_bus_lock_t *lock)
    {
        lock->handle = xSemaphoreCreateBinaryStatic(&lock->buffer);
        xSemaphoreGive(lock->handle);
    }


    void rgb_bus_lock_delete(rgb_bus_lock_t *lock)
    {
        vSemaphoreDelete(lock->handle);
    }


    #define RGB_BUS_ROTATION_0    (0)
    #define RGB_BUS_ROTATION_90   (1)
    #define RGB_BUS_ROTATION_180  (2)
    #define RGB_BUS_ROTATION_270  (3)


    static void rotate0(uint8_t *src, uint8_t *dst, uint32_t x_start, uint32_t y_start,
                        uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                        uint8_t bytes_per_pixel, uint8_t rgb565_dither);

    static void rotate_8bpp(uint8_t *src, uint8_t *dst, uint32_t x_start, uint32_t y_start,
                        uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                        uint8_t rotate);

    static void rotate_16bpp(uint16_t *src, uint16_t *dst, uint32_t x_start, uint32_t y_start,
                        uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                        uint8_t rotate, uint8_t rgb565_dither);

    static void rotate_24bpp(uint8_t *src, uint8_t *dst, uint32_t x_start, uint32_t y_start,
                        uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                        uint8_t rotate);

    static void rotate_32bpp(uint32_t *src, uint32_t *dst, uint32_t x_start, uint32_t y_start,
                        uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                        uint8_t rotate);


    static void copy_pixels(void *dst, void *src, uint32_t x_start, uint32_t y_start,
                        uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                        uint32_t bytes_per_pixel, uint8_t rotate, uint8_t rgb565_dither);


    // The areas of the frame buffer written in one update, in panel
    // coordinates with exclusive ends. The next update goes to the other frame
    // buffer, which needs these areas copied to it.
    #define DIRTY_MAX  (32)

    typedef struct {
        uint32_t x_start;
        uint32_t y_start;
        uint32_t x_end;
        uint32_t y_end;
    } dirty_area_t;

    typedef struct {
        dirty_area_t areas[DIRTY_MAX];
        uint32_t count;
        bool full;  // too many areas: copy the whole frame
    } dirty_list_t;


    // Takes the same end-inclusive LVGL coordinates as copy_pixels()
    static void dirty_add(dirty_list_t *dirty, uint32_t x_start, uint32_t y_start,
                          uint32_t x_end, uint32_t y_end, uint32_t width, uint32_t height,
                          uint8_t rotate)
    {
        if (dirty->full) return;

        bool swap_xy = rotate == RGB_BUS_ROTATION_90 || rotate == RGB_BUS_ROTATION_270;
        x_end = MIN(x_end + 1, swap_xy ? height : width);
        y_end = MIN(y_end + 1, swap_xy ? width : height);
        if (x_start >= x_end || y_start >= y_end) return;

        dirty_area_t a;

        switch (rotate) {
            case RGB_BUS_ROTATION_90:
                a = (dirty_area_t){ y_start, height - x_end, y_end, height - x_start };
                break;
            case RGB_BUS_ROTATION_180:
                a = (dirty_area_t){ width - x_end, height - y_end, width - x_start, height - y_start };
                break;
            case RGB_BUS_ROTATION_270:
                a = (dirty_area_t){ width - y_end, x_start, width - y_start, x_end };
                break;
            default:
                a = (dirty_area_t){ x_start, y_start, x_end, y_end };
                break;
        }

        // LVGL sends a large area as a run of adjoining strips: join them up
        if (dirty->count > 0) {
            dirty_area_t *last = &dirty->areas[dirty->count - 1];

            if (a.x_start == last->x_start && a.x_end == last->x_end &&
                    (a.y_start == last->y_end || a.y_end == last->y_start)) {
                last->y_start = MIN(last->y_start, a.y_start);
                last->y_end = MAX(last->y_end, a.y_end);
                return;
            }
            if (a.y_start == last->y_start && a.y_end == last->y_end &&
                    (a.x_start == last->x_end || a.x_end == last->x_start)) {
                last->x_start = MIN(last->x_start, a.x_start);
                last->x_end = MAX(last->x_end, a.x_end);
                return;
            }
        }

        if (dirty->count == DIRTY_MAX) {
            dirty->full = true;
        } else {
            dirty->areas[dirty->count++] = a;
        }
    }


    static void dirty_reset(dirty_list_t *dirty)
    {
        dirty->count = 0;
        dirty->full = false;
    }


    // Brings dst, the frame buffer about to be shown, up to date with src, the
    // one on the panel: copies the areas in old (changed in the last update)
    // except where they are in new (already drawn to dst in this update).
    // Empties old.
    static void dirty_copy(dirty_list_t *old, const dirty_list_t *new, uint8_t *dst, const uint8_t *src,
                           uint32_t width, uint32_t height, uint32_t bytes_per_pixel)
    {
        uint32_t bytes_per_line = width * bytes_per_pixel;

        if (old->full) {
            old->areas[0] = (dirty_area_t){ 0, 0, width, height };
            old->count = 1;
        }

        for (uint32_t i = 0; i < old->count; i++) {
            const dirty_area_t *a = &old->areas[i];
            uint32_t y_end;

            // Take the area in bands of lines that all cross the same new areas
            for (uint32_t y = a->y_start; y < a->y_end; y = y_end) {
                y_end = a->y_end;
                for (uint32_t n = 0; n < new->count; n++) {
                    const dirty_area_t *b = &new->areas[n];
                    if (b->y_start > y) y_end = MIN(y_end, b->y_start);
                    else if (b->y_end > y) y_end = MIN(y_end, b->y_end);
                }

                uint32_t x = a->x_start;
                while (x < a->x_end) {
                    // x to x_end is the next stretch to copy, skip_to is where
                    // the new area that ends it finishes
                    uint32_t x_end = a->x_end;
                    uint32_t skip_to = a->x_end;
                    for (uint32_t n = 0; n < new->count; n++) {
                        const dirty_area_t *b = &new->areas[n];
                        if (b->y_start > y || b->y_end <= y || b->x_end <= x) continue;
                        uint32_t from = MAX(b->x_start, x);
                        if (from < x_end) {
                            x_end = from;
                            skip_to = b->x_end;
                        }
                    }

                    uint32_t offset = y * bytes_per_line + x * bytes_per_pixel;
                    uint32_t size = (x_end - x) * bytes_per_pixel;
                    if (size > 0) {
                        for (uint32_t line = y; line < y_end; line++, offset += bytes_per_line) {
                            memcpy(dst + offset, src + offset, size);
                        }
                    }
                    x = skip_to;
                }
            }
        }

        dirty_reset(old);
    }


    // Called when the last lines of a frame have been copied to the bounce
    // buffer. From here on the panel is fed from the frame buffer last passed
    // to esp_lcd_panel_draw_bitmap(), and the other one is free.
    static bool rgb_bus_frame_done_cb(esp_lcd_panel_handle_t panel,
                                    const esp_lcd_rgb_panel_event_data_t *edata, void *user_ctx)
    {
        LCD_UNUSED(edata);
        mp_lcd_rgb_bus_obj_t *self = (mp_lcd_rgb_bus_obj_t *)user_ctx;
        rgb_panel_t *rgb_panel = __containerof(panel, rgb_panel_t, base);
        uint8_t *curr_buf = rgb_panel->fbs[rgb_panel->cur_fb_index];

        if (curr_buf != self->active_fb && !rgb_bus_event_isset_from_isr(&self->swap_bufs)) {
            uint8_t *idle_fb = self->idle_fb;
            self->idle_fb = self->active_fb;
            self->active_fb = idle_fb;
            rgb_bus_event_set_from_isr(&self->swap_bufs);
        }

        if (self->refresh_callback != mp_const_none && ++self->refresh_count >= self->refresh_every) {
            self->refresh_count = 0;
            self->refresh_ms = (uint32_t)(esp_timer_get_time() / 1000);
            // one at a time, so a busy main thread doesn't fill the scheduler's queue
            if (!self->refresh_pending) {
                self->refresh_pending = true;
                if (mp_sched_schedule(MP_OBJ_FROM_PTR(&rgb_bus_run_refresh_callback_obj), MP_OBJ_FROM_PTR(self))) {
                    mp_hal_wake_main_task_from_isr();
                } else {
                    self->refresh_pending = false;
                }
            }
        }

        return false;
    }


    void rgb_bus_copy_task(void *self_in) {
        LCD_DEBUG_PRINT("rgb_bus_copy_task - STARTED\n")

        mp_lcd_rgb_bus_obj_t *self = (mp_lcd_rgb_bus_obj_t *)self_in;

        esp_lcd_rgb_panel_event_callbacks_t callbacks = { .on_frame_buf_complete = rgb_bus_frame_done_cb };

        self->init_err = esp_lcd_new_rgb_panel(&self->panel_io_config, &self->panel_handle);
        if (self->init_err != 0) {
            self->init_err_msg = MP_ERROR_TEXT("%d(esp_lcd_new_rgb_panel)");
            rgb_bus_lock_release(&self->init_lock);
            return;
        }

        self->init_err = esp_lcd_rgb_panel_register_event_callbacks(self->panel_handle, &callbacks, self);
        if (self->init_err != 0) {
            self->init_err_msg = MP_ERROR_TEXT("%d(esp_lcd_rgb_panel_register_event_callbacks)");
            rgb_bus_lock_release(&self->init_lock);
            return;
        }

        self->init_err = esp_lcd_panel_reset(self->panel_handle);
        if (self->init_err != 0) {
            self->init_err_msg = MP_ERROR_TEXT("%d(esp_lcd_panel_reset)");
            rgb_bus_lock_release(&self->init_lock);
            return;
        }

        self->init_err = esp_lcd_panel_init(self->panel_handle);
        if (self->init_err != 0) {
            self->init_err_msg = MP_ERROR_TEXT("%d(esp_lcd_panel_init)");
            rgb_bus_lock_release(&self->init_lock);
            return;
        }

        rgb_panel_t *rgb_panel = __containerof((esp_lcd_panel_t *)self->panel_handle, rgb_panel_t, base);

        self->active_fb = rgb_panel->fbs[0];
        self->idle_fb = rgb_panel->fbs[1];

        uint8_t *idle_fb;
        bool last_update;
        dirty_list_t dirty[2];  // this update and the last one
        dirty_list_t *new = &dirty[0];
        dirty_list_t *old = &dirty[1];
        dirty_reset(new);
        dirty_reset(old);

        uint8_t bytes_per_pixel = self->bytes_per_pixel;
        rgb_bus_lock_acquire(&self->copy_lock, -1);

        self->init_err = LCD_OK;
        rgb_bus_lock_release(&self->init_lock);

        bool exit = rgb_bus_event_isset(&self->copy_task_exit);
        while (!exit) {
            rgb_bus_lock_acquire(&self->copy_lock, -1);

            if (self->partial_buf == NULL) break;
            last_update = self->last_update;

            idle_fb = self->idle_fb;

            // The list of new areas may overflow here, and dirty_copy() can't
            // work around areas that aren't listed: copy before that
            if (new->count == DIRTY_MAX && (old->count > 0 || old->full)) {
                dirty_copy(old, new, idle_fb, self->active_fb,
                           self->width, self->height, bytes_per_pixel);
            }

            copy_pixels(
                (void *)idle_fb, (void *)self->partial_buf,
                self->x_start, self->y_start,
                self->x_end, self->y_end,
                self->width, self->height,
                bytes_per_pixel, self->rotation, self->rgb565_dither);
            dirty_add(new, self->x_start, self->y_start, self->x_end, self->y_end,
                      self->width, self->height, self->rotation);

            rgb_bus_lock_release(&self->tx_color_lock);

            if (self->callback != mp_const_none) {
                volatile uint32_t sp = (uint32_t)esp_cpu_get_sp();

                void *old_state = mp_thread_get_state();

                mp_state_thread_t ts;
                mp_thread_set_state(&ts);
                mp_stack_set_top((void*)sp);
                mp_stack_set_limit(CONFIG_FREERTOS_IDLE_TASK_STACKSIZE - 1024);
                mp_locals_set(mp_state_ctx.thread.dict_locals);
                mp_globals_set(mp_state_ctx.thread.dict_globals);

                mp_sched_lock();
                gc_lock();

                nlr_buf_t nlr;
                if (nlr_push(&nlr) == 0) {
                    mp_call_function_n_kw(self->callback, 0, 0, NULL);
                    nlr_pop();
                } else {
                    ets_printf("Uncaught exception in IRQ callback handler!\n");
                    mp_obj_print_exception(&mp_plat_print, MP_OBJ_FROM_PTR(nlr.ret_val));
                }

                gc_unlock();
                mp_sched_unlock();

                mp_thread_set_state(old_state);
            }

            if (last_update) {
                dirty_copy(old, new, idle_fb, self->active_fb,
                           self->width, self->height, bytes_per_pixel);

                // cleared first, so a swap straight after the call isn't missed
                rgb_bus_event_clear(&self->swap_bufs);
                mp_lcd_err_t ret = esp_lcd_panel_draw_bitmap(
                    self->panel_handle,
                    0,
                    0,
                    self->width,   // ends are exclusive: with height - 1 the
                    self->height,  // last line is not written back from the cache
                    idle_fb
                );

                if (ret != 0) {
                    mp_printf(&mp_plat_print, "esp_lcd_panel_draw_bitmap error (%d)\n", ret);
                } else {
                    rgb_bus_event_wait(&self->swap_bufs);
                    dirty_list_t *temp = old;
                    old = new;
                    new = temp;
                }
            }

            exit = rgb_bus_event_isset(&self->copy_task_exit);
        }

        LCD_DEBUG_PRINT("rgb_bus_copy_task - STOPPED\n")
    }


    __attribute__((always_inline))
    static inline void copy_8bpp(uint8_t *from, uint8_t *to)
    {
        *to++ = *from++;
    }

    __attribute__((always_inline))
    static inline void copy_16bpp(uint16_t *from, uint16_t *to)
    {
        *to++ = *from++;
    }

    __attribute__((always_inline))
    static inline void copy_24bpp(uint8_t *from, uint8_t *to)
    {
        *to++ = *from++;
        *to++ = *from++;
        *to++ = *from++;
    }

    __attribute__((always_inline))
    static inline void copy_32bpp(uint32_t *from, uint32_t *to)
    {
        *to++ = *from++;
    }

    void copy_pixels(void *dst, void *src, uint32_t x_start, uint32_t y_start,
            uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
            uint32_t bytes_per_pixel, uint8_t rotate, uint8_t rgb565_dither)
    {
	// Be consistent with using end exclusive co-ordinates
	x_end += 1;
	y_end += 1;

	// Now...
	// start points should always be compared with width/height -1
	// end points should be compared with width/height

        if (rotate == RGB_BUS_ROTATION_0) {
            rotate0(src, dst, MIN(x_start, dst_width-1), MIN(y_start, dst_height-1),
                    MIN(x_end, dst_width), MIN(y_end, dst_height),
                    dst_width, dst_height, bytes_per_pixel, rgb565_dither);
        } else {
//            y_end += 1; // removes black lines between blocks
            if (rotate == RGB_BUS_ROTATION_90 || rotate == RGB_BUS_ROTATION_270) {
                x_start = MIN(x_start, dst_height-1); // tweak
                x_end = MIN(x_end, dst_height);
                y_start = MIN(y_start, dst_width-1); // tweak
                y_end = MIN(y_end, dst_width);
            } else {
                x_start = MIN(x_start, dst_width-1); // tweak
                x_end = MIN(x_end, dst_width);
                y_start = MIN(y_start, dst_height-1); // tweak
                y_end = MIN(y_end, dst_height);
            }

            if (bytes_per_pixel == 1) {
                rotate_8bpp(src, dst, x_start, y_start, x_end, y_end, dst_width, dst_height, rotate);
            } else if (bytes_per_pixel == 2) {
                rotate_16bpp(src, dst, x_start, y_start, x_end, y_end, dst_width, dst_height, rotate, rgb565_dither);
            } else if (bytes_per_pixel == 3) {
                rotate_24bpp(src, dst, x_start, y_start, x_end, y_end, dst_width, dst_height, rotate);
            } else if (bytes_per_pixel == 4) {
                rotate_32bpp(src, dst, x_start, y_start, x_end, y_end, dst_width, dst_height, rotate);
            }
        }
    }


    void rotate0(uint8_t *src, uint8_t *dst, uint32_t x_start, uint32_t y_start,
                uint32_t x_end, uint32_t y_end, uint32_t dst_width,
                uint32_t dst_height, uint8_t bytes_per_pixel, uint8_t rgb565_dither)
    {
        dst += ((y_start * dst_width + x_start) * bytes_per_pixel);
        if(x_start == 0 && x_end == dst_width && !rgb565_dither) {
//            memcpy(dst, src, dst_width * (y_end - y_start + 1) * bytes_per_pixel);
// Change to end exclusive
            memcpy(dst, src, dst_width * (y_end - y_start) * bytes_per_pixel);
        } else {
//            uint32_t src_bytes_per_line = (x_end - x_start + 1) * bytes_per_pixel;
// Change to end exclusive
            uint32_t src_bytes_per_line = (x_end - x_start) * bytes_per_pixel;
            uint32_t dst_bytes_per_line = dst_width * bytes_per_pixel;

            if (rgb565_dither) {
                for(uint32_t y = y_start; y < y_end; y++) {
                    for (uint32_t x=0;x<x_end;x++) {
                        rgb565_dither_pixel(CALC_THRESHOLD(x, y), (uint16_t *)(src) + x);
                        copy_16bpp((uint16_t *)(src) + x, (uint16_t *)(dst) + x);
                    }
                    dst += dst_bytes_per_line;
                    src += src_bytes_per_line;
                }
            } else {
                for(uint32_t y = y_start; y < y_end; y++) {
                    memcpy(dst, src, src_bytes_per_line);
                    dst += dst_bytes_per_line;
                    src += src_bytes_per_line;
                }
            }
        }
    }

    void rotate_8bpp(uint8_t *src, uint8_t *dst, uint32_t x_start, uint32_t y_start,
                    uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                    uint8_t rotate)
    {
        uint32_t i;
        uint32_t j;

//        uint32_t src_bytes_per_line = x_end - x_start + 1;
// Change to end exclusive
        uint32_t src_bytes_per_line = x_end - x_start;
        uint32_t offset = y_start * src_bytes_per_line + x_start;

        switch (rotate) {
            case RGB_BUS_ROTATION_90:
                for (uint32_t y = y_start; y < y_end; y++) {
                    for (uint32_t x = x_start; x < x_end; x++) {
                        i = y * src_bytes_per_line + x - offset;
                        j = (dst_height - 1 - x) * dst_width + y;
                        copy_8bpp(src + i, dst + j);
                    }
                }
                break;

            // MIRROR_X MIRROR_Y
            case RGB_BUS_ROTATION_180:
                LCD_UNUSED(j);
                LCD_UNUSED(src_bytes_per_line);
                LCD_UNUSED(offset);

                for (uint32_t y = y_start; y < y_end; y++) {
                    i = (dst_height - 1 - y) * dst_width + (dst_width - 1 - x_start);
                    for (uint32_t x = x_start; x < x_end; x++) {
                        copy_8bpp(src, dst + i);
                        src++;
                        i--;
                    }
                    src++;
                }
                break;

            // SWAP_XY   MIRROR_X
            case RGB_BUS_ROTATION_270:
                for (uint32_t y = y_start; y < y_end; y++) {
                    for (uint32_t x = x_start; x < x_end; x++) {
                        i = y * src_bytes_per_line + x - offset;
                        j = x * dst_width + dst_width - 1 - y;
                        copy_8bpp(src + i, dst + j);
                    }
                }
                break;

            default:
                LCD_UNUSED(i);
                LCD_UNUSED(j);
                LCD_UNUSED(src_bytes_per_line);
                LCD_UNUSED(offset);
                break;
        }

    }


    // Writes one line of dst from left to right, taking every step'th pixel of
    // src. Frame buffers are in PSRAM, where one 32-bit write is faster than
    // two 16-bit ones.
    typedef uint32_t __attribute__((may_alias)) pixel_pair_t;

    __attribute__((always_inline))
    static inline void copy_line_16bpp(const uint16_t *from, int32_t step, uint16_t *to, uint32_t count)
    {
        if (count > 0 && ((uintptr_t)to & 2)) {
            *to++ = *from;
            from += step;
            count--;
        }
        for (; count >= 2; count -= 2) {
            *(pixel_pair_t *)to = from[0] | ((uint32_t)from[step] << 16);
            from += 2 * step;
            to += 2;
        }
        if (count > 0) *to = *from;
    }


    void rotate_16bpp(uint16_t *src, uint16_t *dst, uint32_t x_start, uint32_t y_start,
                    uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                    uint8_t rotate, uint8_t rgb565_dither)
    {
        uint32_t i;
        uint32_t j;

//        uint32_t src_bytes_per_line = x_end - x_start + 1;
// Change to end exclusive
// Also, this variable is not well named. It is src_uint16s_per_line. See copy_16bpp call pointer arithmetic.
        uint32_t src_bytes_per_line = x_end - x_start;
        uint32_t offset = y_start * src_bytes_per_line + x_start;

        if (rgb565_dither) {
            switch (rotate) {
                case RGB_BUS_ROTATION_90:
                    for (uint32_t y = y_start; y < y_end; y++) {
                        for (uint32_t x = x_start; x < x_end; x++) {
                            i = y * src_bytes_per_line + x - offset;
                            j = (dst_height - 1 - x) * dst_width + y;
                            rgb565_dither_pixel(CALC_THRESHOLD(x, y), src + i);
                            copy_16bpp(src + i, dst + j);
                        }
                    }
                    break;

                // MIRROR_X MIRROR_Y
                case RGB_BUS_ROTATION_180:
                    LCD_UNUSED(j);
                    LCD_UNUSED(src_bytes_per_line);
                    LCD_UNUSED(offset);

                    for (uint32_t y = y_start; y < y_end; y++) {
                        i = (dst_height - 1 - y) * dst_width + (dst_width - 1 - x_start);
                        for (uint32_t x = x_start; x < x_end; x++) {
                            rgb565_dither_pixel(CALC_THRESHOLD(x, y), src);
                            copy_16bpp(src, dst + i);
                            src++;
                            i--;
                        }
                        src++;
                    }
                    break;

                // SWAP_XY   MIRROR_X
                case RGB_BUS_ROTATION_270:
                    for (uint32_t y = y_start; y < y_end; y++) {
                        for (uint32_t x = x_start; x < x_end; x++) {
                            i = y * src_bytes_per_line + x - offset;
                            j = (x * dst_width + dst_width - 1 - y);
                            rgb565_dither_pixel(CALC_THRESHOLD(x, y), src + i);
                            copy_16bpp(src + i, dst + j);
                        }
                    }
                    break;

                default:
                    LCD_UNUSED(i);
                    LCD_UNUSED(j);
                    LCD_UNUSED(src_bytes_per_line);
                    LCD_UNUSED(offset);
                    break;
            }
        } else {
            // Each case writes along the lines of dst, which is in PSRAM: going
            // down its columns touches a new cache line every pixel
            uint32_t src_width = x_end - x_start;
            uint32_t src_height = y_end - y_start;

            LCD_UNUSED(i);
            LCD_UNUSED(j);

            switch (rotate) {
                case RGB_BUS_ROTATION_90:
                    for (uint32_t x = x_start; x < x_end; x++) {
                        copy_line_16bpp(src + (x - x_start), src_width,
                                        dst + (dst_height - 1 - x) * dst_width + y_start, src_height);
                    }
                    break;

                // MIRROR_X MIRROR_Y
                case RGB_BUS_ROTATION_180:
                    for (uint32_t y = y_start; y < y_end; y++) {
                        copy_line_16bpp(src + src_width - 1, -1,
                                        dst + (dst_height - 1 - y) * dst_width + dst_width - x_end, src_width);
                        src += src_width;
                    }
                    break;

                // SWAP_XY   MIRROR_X
                case RGB_BUS_ROTATION_270:
                    for (uint32_t x = x_start; x < x_end; x++) {
                        copy_line_16bpp(src + (src_height - 1) * src_width + (x - x_start), -(int32_t)src_width,
                                        dst + x * dst_width + dst_width - y_end, src_height);
                    }
                    break;

                default:
                    LCD_UNUSED(i);
                    LCD_UNUSED(j);
                    LCD_UNUSED(src_bytes_per_line);
                    LCD_UNUSED(offset);
                    break;
            }
        }
    }


    void rotate_24bpp(uint8_t *src, uint8_t *dst, uint32_t x_start, uint32_t y_start,
                    uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                    uint8_t rotate)
    {
        uint32_t i;
        uint32_t j;

        uint32_t src_bytes_per_line = (x_end - x_start + 1) * 3;
        uint32_t offset = y_start * src_bytes_per_line + x_start * 3;

        switch (rotate) {

            case RGB_BUS_ROTATION_90:
                for (uint32_t y = y_start; y < y_end; y++) {
                    for (uint32_t x = x_start; x < x_end; x++) {
                        i = y * src_bytes_per_line + x * 3 - offset;
                        j = ((dst_height - 1 - x) * dst_width + y) * 3;
                        copy_24bpp(src + i, dst + j);
                    }
                }
                break;

            // MIRROR_X MIRROR_Y
            case RGB_BUS_ROTATION_180:
                LCD_UNUSED(j);
                LCD_UNUSED(src_bytes_per_line);
                LCD_UNUSED(offset);

                for (int y = y_start; y < y_end; y++) {
                    i = ((dst_height - 1 - y) * dst_width + (dst_width - 1 - x_start)) * 3;
                    for (size_t x = x_start; x < x_end; x++) {
                        copy_24bpp(src, dst + i);
                        src += 3;
                        i -= 3;
                    }
                    src++;
                }
                break;

            // SWAP_XY   MIRROR_X
            case RGB_BUS_ROTATION_270:
                for (uint32_t y = y_start; y < y_end; y++) {
                    for (uint32_t x = x_start; x < x_end; x++) {
                        i = y * src_bytes_per_line + x * 3 - offset;
                        j = (x * dst_width + dst_width - 1 - y) * 3;
                        copy_24bpp(src + i, dst + j);
                    }
                }
                break;

            default:
                LCD_UNUSED(i);
                LCD_UNUSED(j);
                LCD_UNUSED(src_bytes_per_line);
                LCD_UNUSED(offset);
                break;
        }
    }


    void rotate_32bpp(uint32_t *src, uint32_t *dst, uint32_t x_start, uint32_t y_start,
                    uint32_t x_end, uint32_t y_end, uint32_t dst_width, uint32_t dst_height,
                    uint8_t rotate)
    {
        uint32_t i;
        uint32_t j;

        uint32_t src_bytes_per_line = x_end - x_start + 1;
        uint32_t offset = y_start * src_bytes_per_line + x_start;

        switch (rotate) {
            case RGB_BUS_ROTATION_90:
                for (uint32_t y = y_start; y < y_end; y++) {
                    for (uint32_t x = x_start; x < x_end; x++) {
                        i = y * src_bytes_per_line + x - offset;
                        j = (dst_height - 1 - x) * dst_width + y;
                        copy_32bpp(src + i, dst + j);
                    }
                }
                break;

            // MIRROR_X MIRROR_Y
            case RGB_BUS_ROTATION_180:
                LCD_UNUSED(j);
                LCD_UNUSED(src_bytes_per_line);
                LCD_UNUSED(offset);

                for (uint32_t y = y_start; y < y_end; y++) {
                    i = (dst_height - 1 - y) * dst_width + (dst_width - 1 - x_start);
                    for (uint32_t x = x_start; x < x_end; x++) {
                        copy_32bpp(src, dst + i);
                        src++;
                        i--;
                    }
                    src++;
                }
                break;

            // SWAP_XY   MIRROR_X
            case RGB_BUS_ROTATION_270:
                for (uint32_t y = y_start; y < y_end; y++) {
                    for (uint32_t x = x_start; x < x_end; x++) {
                        i = y * src_bytes_per_line + x - offset;
                        j = x * dst_width + dst_width - 1 - y;
                        copy_32bpp(src + i, dst + j);
                    }
                }
                break;

            default:
                LCD_UNUSED(i);
                LCD_UNUSED(j);
                LCD_UNUSED(src_bytes_per_line);
                LCD_UNUSED(offset);
                break;
        }
    }

#endif
