#pragma once

/* Stand-in for the Wayland event-loop calls Expanse schedules. The numeric
   values are the ones in the Wayland protocol XML (stable wire values). */

struct wl_event_loop {
    int unused;
};
struct wl_event_source {
    int unused;
};

typedef int (*wl_event_loop_timer_func_t)(void* data);

enum wl_pointer_axis {
    WL_POINTER_AXIS_VERTICAL_SCROLL   = 0,
    WL_POINTER_AXIS_HORIZONTAL_SCROLL = 1,
};

enum wl_pointer_axis_source {
    WL_POINTER_AXIS_SOURCE_WHEEL      = 0,
    WL_POINTER_AXIS_SOURCE_FINGER     = 1,
    WL_POINTER_AXIS_SOURCE_CONTINUOUS = 2,
    WL_POINTER_AXIS_SOURCE_WHEEL_TILT = 3,
};

wl_event_source* wl_event_loop_add_timer(struct wl_event_loop* loop, wl_event_loop_timer_func_t func, void* data);
int              wl_event_source_timer_update(wl_event_source* source, int ms_delay);
int              wl_event_source_remove(wl_event_source* source);
