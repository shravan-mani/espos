// Shared keyboard/touch navigation.
//
// One lv_group_t per screen, kept on a small stack. The launcher owns the
// base level; opening an app pushes a fresh level (its own focus scope + a
// back handler), closing it pops back. Both the touch pointer (LVGL
// auto-focuses on press) and the keypad indev drive whichever level is on
// top - so tap-select and key-nav are the same mechanism, and the CardKB
// drops in at step 12 with no rework.
//
// LVGL 8 groups are linear; nav adds a 2D model per level: nav_set_grid_cols(n)
// treats that level's widgets as an n-wide row-major grid (UP/DOWN = row,
// LEFT/RIGHT = column, both wrap). cols 0 (default) = linear (LEFT/UP = prev,
// RIGHT/DOWN = next). LV_KEY_ESC does one thing only: switch between the app
// content and its header. When a header is attached (nav_attach_header) the
// first ESC moves keypad focus up into the header's icons/crumbs (arrow to
// move along them, ENTER to activate, ESC again to drop back into the app
// content). ESC never pops a level - the app is left via the header's own
// back chevron. A level with no header attached ignores ESC entirely; modal
// dialogs that need ESC-to-close wire it up themselves.
#pragma once

#include <lvgl.h>

void nav_init(lv_indev_t *keypad); // set up + create the base (launcher) level
lv_group_t *nav_group();           // the current (top) level's group

void nav_add(lv_obj_t *obj);       // join a widget to the top level (row-major order)
void nav_set_grid_cols(int cols);  // grid width for the top level (0 = linear)

void nav_push(void (*on_back)());   // enter a screen: new focus scope + back handler
void nav_pop();                     // leave it: discard the top level, rebind below
void nav_reset_level();             // clear the top level's members before a rebuild

// Make the current level's header keypad-reachable: ESC from the app content
// jumps focus into header_focus_items(header). Call after nav_push + nav_add.
// Idempotent - call again if the header's breadcrumb is rebuilt.
void nav_attach_header(lv_obj_t *header);

// Accent outline ring shown on LV_STATE_FOCUSED - the shared keypad/pointer
// focus cue for menu controls, dialog buttons and list rows. pad = 2 for the
// usual small gap, -2 to tuck the ring just inside a tight list row.
void nav_focus_ring(lv_obj_t *w, lv_coord_t pad);

// Make an lv_slider keypad-navigable inside nav's linear group, then nav_add it.
// Installs a PREPROCESS-KEY handler that owns LEFT/RIGHT (-> on_step(-1/+1, ud),
// event swallowed so the slider's own +/-1 nudge never fires and focus stays
// put) and rewrites UP/DOWN -> PREV/NEXT so nav walks its stops. The caller
// keeps its own touch-drag VALUE_CHANGED handler and its setter (which clamps
// and refreshes the swatch/label/cursor). The {on_step, ud} pair is heap-held
// and freed on the slider's LV_EVENT_DELETE.
void nav_slider_add(lv_obj_t *slider, void (*on_step)(int dir, void *ud),
                    void *ud);

// Temporarily stop ESC from lifting focus into the header even though one is
// attached (the reader holds this while its full-screen loading/error overlay
// is up; the overlay wires its own ESC-to-cancel so a single press still
// aborts the load).
void nav_suspend_header(bool suspend);
