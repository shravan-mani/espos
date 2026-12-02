// The espos status bar, shared by the launcher and every app screen.
//
// Left: a back chevron (if the screen has a "home") + a title area. The title
// is either a plain label (launcher) or a clickable breadcrumb path (the
// file-list apps). Right: WiFi / SD / CardKB icons + a clock. The SD icon dims
// when no card; the CardKB icon dims when no keyboard is on the I2C bus.
#pragma once

#include <lvgl.h>

static const lv_coord_t HEADER_H = 36;

// back_cb (nullable): the chevron + a plain-title click invoke it ("up one" /
// "leave"). Returns the header object for header_set_title / header_set_crumbs.
lv_obj_t *header_create(lv_obj_t *parent, const char *title, void (*back_cb)());

// Plain, non-clickable title (launcher). Truncates with an ellipsis.
void header_set_title(lv_obj_t *header, const char *title);

// Re-apply the SD status icon's dim/bright state from sd_ok(). Call after the
// background SD health check reports a mount-state change. Acts on the most
// recently created header (its icon is refreshed from sd_ok() at build time
// anyway), so a screen entered later always shows the current state.
void header_refresh_sd(void);

// Re-apply the CardKB status icon's dim/bright state from cardkb_present().
// Call when the keyboard connects or drops (main's loop() does this on the
// edge reported by cardkb_poll()). Acts on the most recently created header.
void header_refresh_kb(void);

// Clickable breadcrumb path: segs[0] is the app/root crumb, segs[1..] the
// folders below it. Clicking crumb i calls on_crumb(i). Rebuilds the title
// area each call. Deep paths collapse the middle to "...".
void header_set_crumbs(lv_obj_t *header, const char *const *segs, int n,
                       void (*on_crumb)(int idx));

// Add a clickable symbol icon at the left of the right-side status cluster
// (e.g. a manual "save" button for the notes editor). Call after
// header_create. Returns the label so the caller can recolor / dim it.
lv_obj_t *header_add_action(lv_obj_t *header, const char *symbol, void (*cb)());

// Opt a header widget into keypad nav: ESC-to-header focus stops on it, arrows
// move between marked widgets, ENTER activates it, and it gets the focus
// underline (a thick accent bar flush with the header's bottom edge). The back
// chevron, every breadcrumb segment and header_add_action's icon are marked
// automatically; call this for anything you add yourself (e.g. a button placed
// in header_center_cluster). Status icons are deliberately never marked.
void header_mark_nav(lv_obj_t *header, lv_obj_t *w);

// Collect the marked (header_mark_nav) widgets into `out`, left-to-right, up to
// `cap`. nav.cpp uses this to wire up ESC-to-header. Returns the count written;
// safe to call again after the breadcrumb is rebuilt.
int header_focus_items(lv_obj_t *header, lv_obj_t **out, int cap);

// Replace the left title area with a horizontally centred flex row (the reader
// uses it for a "chapter / total" indicator + a menu button). Hides the plain
// title/breadcrumb slot. Returns the row for the caller to populate; style it
// via the row.
// Don't mix with header_set_title / header_set_crumbs on the same header.
lv_obj_t *header_center_cluster(lv_obj_t *header);
