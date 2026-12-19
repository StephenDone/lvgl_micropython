/**
 * @file lv_malloc_core.c
 */

/*********************
 *      INCLUDES
 *********************/
#include "lvgl/src/stdlib/lv_mem.h"
#if LV_USE_STDLIB_MALLOC == LV_STDLIB_MPY
#include <py/mpconfig.h>
#include <py/misc.h>
#include <py/gc.h>

#if LV_USE_OS != LV_OS_NONE && MICROPY_PY_THREAD
/* LVGL's draw threads (LV_DRAW_SW_DRAW_UNIT_CNT > 1) are OS tasks that
 * MicroPython does not know about. They must not use the MicroPython heap:
 * a collection started from one of them would crash, and the collector
 * does not scan their stacks. Their allocations come from the C heap
 * instead. Everything else LVGL allocates stays on the MicroPython heap, so
 * Python objects referenced from LVGL objects are still found by the
 * collector. */
#define MP_LV_FOREIGN_THREADS 1
#include <stdlib.h>
#include <string.h>
#include <py/mpstate.h>
#include <py/mpthread.h>

/* Called from a thread MicroPython does not know about (no thread state). */
static inline bool foreign_thread(void)
{
    return mp_thread_get_state() == NULL;
}

static bool in_gc_heap(const void * p)
{
    for(const mp_state_mem_area_t * area = &MP_STATE_MEM(area); area != NULL;
#if MICROPY_GC_SPLIT_HEAP
        area = area->next
#else
        area = NULL
#endif
       ) {
        if((const byte *)p >= area->gc_pool_start && (const byte *)p < area->gc_pool_end) {
            return true;
        }
    }
    return false;
}
#endif
/*********************
 *      DEFINES
 *********************/

/**********************
 *      TYPEDEFS
 **********************/

/**********************
 *  STATIC PROTOTYPES
 **********************/

/**********************
 *  STATIC VARIABLES
 **********************/

/**********************
 *      MACROS
 **********************/

/**********************
 *   GLOBAL FUNCTIONS
 **********************/

void lv_mem_init(void)
{
    return; /*Nothing to init*/
}

void lv_mem_deinit(void)
{
    return; /*Nothing to deinit*/

}

lv_mem_pool_t lv_mem_add_pool(void * mem, size_t bytes)
{
    /*Not supported*/
    LV_UNUSED(mem);
    LV_UNUSED(bytes);
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool)
{
    /*Not supported*/
    LV_UNUSED(pool);
    return;
}

void * lv_malloc_core(size_t size)
{
#if MP_LV_FOREIGN_THREADS
    if(foreign_thread()) {
        return malloc(size);
    }
#endif
#if MICROPY_MALLOC_USES_ALLOCATED_SIZE
    return gc_alloc(size, true);
#else
    return m_malloc(size);
#endif
}

void * lv_realloc_core(void * p, size_t new_size)
{
#if MP_LV_FOREIGN_THREADS
    if(p != NULL && !in_gc_heap(p)) {
        return realloc(p, new_size);    /* a C heap block stays one */
    }
    if(foreign_thread()) {
        if(p == NULL) {
            return malloc(new_size);
        }
        /* A MicroPython heap block: copy it to the C heap and leave the old
         * block to the next collection (it cannot be freed from here). */
        size_t old_size = gc_nbytes(p);
        void * q = malloc(new_size);
        if(q != NULL) {
            memcpy(q, p, old_size < new_size ? old_size : new_size);
        }
        return q;
    }
#endif

#if MICROPY_MALLOC_USES_ALLOCATED_SIZE
    return gc_realloc(p, new_size, true);
#else
    return m_realloc(p, new_size);
#endif
}

void lv_free_core(void * p)
{
#if MP_LV_FOREIGN_THREADS
    if(p == NULL) {
        return;
    }
    if(!in_gc_heap(p)) {
        free(p);
        return;
    }
    if(foreign_thread()) {
        /* gc_free() needs MicroPython's thread state. Freeing is only an
         * optimisation: the unreferenced block goes at the next collection. */
        return;
    }
#endif

#if MICROPY_MALLOC_USES_ALLOCATED_SIZE
    gc_free(p);

#else
    m_free(p);
#endif
}

void lv_mem_monitor_core(lv_mem_monitor_t * mon_p)
{
    /*Not supported*/
    LV_UNUSED(mon_p);
    return;
}

lv_result_t lv_mem_test_core(void)
{
    /*Not supported*/
    return LV_RESULT_OK;
}

/**********************
 *   STATIC FUNCTIONS
 **********************/

#endif /*LV_STDLIB_MICROPYTHON*/