// Shared confirm / prompt modal.
//
// A black scrim (LV_OPA_60) + a centred 264 px panel: a title line, then a
// SPACE_EVENLY [Cancel] [ok_text] button row. Pushed as its own nav level with
// NO header attached, so ESC is inert inside it (per the project's ESC rule -
// modals carry their own keyboard exit: the nav-added Cancel button, or a tap
// outside the panel). Exactly one nav_push per modal.
//
// on_ok / on_cancel are plain callbacks. The OK button, a tap outside the
// panel and (for a prompt, wired by the caller) the body field's
// LV_EVENT_READY reach on_ok / on_cancel. `ok_danger` only decides who is
// focused first: true -> Cancel (delete / restart), false -> the OK button
// (a prompt caller then focuses its own field instead).
//
// modal_open returns the panel. A prompt caller adds its body widget as a
// child of the panel, moves it above the button row (lv_obj_move_to_index(w,
// 1)), nav_add's it, and focuses it. The scrim is lv_obj_get_parent(panel) -
// keep it and hand it to modal_close.
#pragma once

#include <lvgl.h>

lv_obj_t *modal_open(const char *title, const char *ok_text, bool ok_danger,
                     void (*on_ok)(), void (*on_cancel)());

// nav_pop + delete the scrim. Call from an lv_async_call callback (not from
// inside the event that triggered the close), like the *_close_async fns do.
void modal_close(lv_obj_t *scrim);
