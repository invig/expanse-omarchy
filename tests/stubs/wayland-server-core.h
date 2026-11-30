#pragma once
// Enough of the Wayland server event loop for Expanse's timers to compile.
// The tests leave the compositor null, so none of these run.
struct wl_display;
struct wl_event_loop;
struct wl_event_source;

inline wl_event_source* wl_event_loop_add_timer(wl_event_loop*, int (*)(void*), void*) {
    return nullptr;
}
inline int wl_event_source_timer_update(wl_event_source*, int) {
    return 0;
}
inline int wl_event_source_remove(wl_event_source*) {
    return 0;
}

using wl_pointer_button_state            = int;
using wl_pointer_axis                    = int;
using wl_pointer_axis_source             = int;
using wl_pointer_axis_relative_direction = int;
constexpr int WL_POINTER_BUTTON_STATE_RELEASED             = 0;
constexpr int WL_POINTER_BUTTON_STATE_PRESSED              = 1;
constexpr int WL_POINTER_AXIS_VERTICAL_SCROLL              = 0;
constexpr int WL_POINTER_AXIS_HORIZONTAL_SCROLL            = 1;
constexpr int WL_POINTER_AXIS_SOURCE_WHEEL                 = 0;
constexpr int WL_POINTER_AXIS_SOURCE_FINGER                = 1;
constexpr int WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL = 0;
