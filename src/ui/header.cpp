#include "ui/header.h"
#include "ui/theme.h"
#include "hal/sd.h"
#include "hal/cardkb.h"
#include "config.h"

// Marks a header widget as a keypad-nav target. Selectability is explicit, not
// inferred from LV_OBJ_FLAG_CLICKABLE, so status icons (wifi/SD/bell/clock)
// stay unreachable while a future builder's own icons opt in with
// header_mark_nav().
#define HEADER_NAV_FLAG LV_OBJ_FLAG_USER_1

// Left edge of the right-side icon cluster; the title area is capped short of
// this so a deep path never runs under the icons. Leaves room for two optional
// action icons (notes editor "save" + "delete") on top of wifi/sd/bell/clock.
static const lv_coord_t kTitleRight = SCREEN_W - 164;

// The current header + its SD status icon, so the background health check can
// re-dim the icon without a full rebuild. Cleared when that header is deleted;
// header_create refreshes the icon from sd_ok() on the next screen anyway.
static lv_obj_t *s_sd_header = nullptr;
static lv_obj_t *s_sd_icon = nullptr;

// Same deal for the CardKB icon: dims when no keyboard is on the I2C bus.
static lv_obj_t *s_kb_header = nullptr;
static lv_obj_t *s_kb_icon = nullptr;

// The focus underline: a thick accent bar flush with the header's own bottom
// edge, moved under whichever nav item currently holds focus (keypad or touch).
// One per header, a child of it, so it dies with the header.
static lv_obj_t *s_ul_header = nullptr;
static lv_obj_t *s_ul_bar = nullptr;

static void header_deleted_cb(lv_event_t *e) {
  lv_obj_t *h = lv_event_get_target(e);
  if (h == s_sd_header) {
    s_sd_header = nullptr;
    s_sd_icon = nullptr;
  }
  if (h == s_kb_header) {
    s_kb_header = nullptr;
    s_kb_icon = nullptr;
  }
  if (h == s_ul_header) {
    s_ul_header = nullptr;
    s_ul_bar = nullptr;
  }
}

// --- focus underline ----------------------------------------------

// Position the underline flush with the header's bottom border (so it reads as
// that line getting thicker under this section), or hide it when item == null.
static void header_underline_to(lv_obj_t *header, lv_obj_t *item) {
  if (!header) return;
  if (s_ul_header != header) { // moved to a different header - drop the old bar
    if (s_ul_bar && lv_obj_is_valid(s_ul_bar)) lv_obj_del(s_ul_bar);
    s_ul_header = header;
    s_ul_bar = nullptr;
  }
  if (!item) {
    if (s_ul_bar) lv_obj_add_flag(s_ul_bar, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  if (!s_ul_bar) {
    s_ul_bar = lv_obj_create(header);
    lv_obj_remove_style_all(s_ul_bar);
    lv_obj_clear_flag(s_ul_bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_ul_bar, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_style_bg_color(s_ul_bar, g_palette.accent1, 0);
    lv_obj_set_style_bg_opa(s_ul_bar, LV_OPA_COVER, 0);
  }
  lv_obj_update_layout(header);
  lv_area_t ia, ha;
  lv_obj_get_coords(item, &ia);
  lv_obj_get_coords(header, &ha);
  const lv_coord_t pad_l = lv_obj_get_style_pad_left(header, LV_PART_MAIN);
  const lv_coord_t pad_b = lv_obj_get_style_pad_bottom(header, LV_PART_MAIN);
  const lv_coord_t bord = lv_obj_get_style_border_width(header, LV_PART_MAIN);
  const lv_coord_t th = 4; // > the status-bar border (2) so it reads as thicker
  lv_obj_set_size(s_ul_bar, lv_area_get_width(&ia), th);
  // BOTTOM_LEFT align is relative to the content box; the extra pad_b + border
  // offset pushes the bar down flush with the header's real bottom edge, its
  // lower 2px overlapping the status-bar border so it looks like that line
  // thickened under this item.
  lv_obj_align(s_ul_bar, LV_ALIGN_BOTTOM_LEFT, (ia.x1 - ha.x1) - pad_l,
               pad_b + bord);
  lv_obj_clear_flag(s_ul_bar, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(s_ul_bar);
}

// FOCUSED/DEFOCUSED on a marked nav item drives the underline - covers keypad
// nav and a plain touch on a header icon with the same path.
static void nav_focus_cb(lv_event_t *e) {
  lv_obj_t *w = lv_event_get_target(e);
  lv_obj_t *header = (lv_obj_t *)lv_obj_get_user_data(w);
  header_underline_to(header,
                      lv_event_get_code(e) == LV_EVENT_FOCUSED ? w : nullptr);
}

void header_mark_nav(lv_obj_t *header, lv_obj_t *w) {
  if (!header || !w) return;
  lv_obj_add_flag(w, LV_OBJ_FLAG_CLICKABLE | HEADER_NAV_FLAG);
  lv_obj_set_user_data(w, header); // read back by nav_focus_cb
  lv_obj_add_event_cb(w, nav_focus_cb, LV_EVENT_FOCUSED, nullptr);
  lv_obj_add_event_cb(w, nav_focus_cb, LV_EVENT_DEFOCUSED, nullptr);
}

// --- back chevron ----------------------------------------------------

static void chevron_cb(lv_event_t *e) {
  void (*back)() = reinterpret_cast<void (*)()>(lv_event_get_user_data(e));
  if (back) back();
}

// --- breadcrumbs ---------------------------------------------------

static void crumb_cb(lv_event_t *e) {
  lv_obj_t *slot = lv_obj_get_parent(lv_event_get_target(e));
  void (*on_crumb)(int) = reinterpret_cast<void (*)(int)>(lv_obj_get_user_data(slot));
  if (on_crumb) on_crumb((int)(intptr_t)lv_event_get_user_data(e));
}

static void add_sep(lv_obj_t *slot) {
  lv_obj_t *s = lv_label_create(slot);
  lv_label_set_text(s, "/");
  lv_obj_set_style_text_opa(s, LV_OPA_40, 0);
}

static void add_crumb(lv_obj_t *header, lv_obj_t *slot, const char *text, int idx,
                      bool last) {
  lv_obj_t *c = lv_label_create(slot);
  lv_label_set_text(c, text);
  lv_label_set_long_mode(c, LV_LABEL_LONG_CLIP);
  if (last) {
    lv_obj_set_flex_grow(c, 1);
    lv_label_set_long_mode(c, LV_LABEL_LONG_DOT); // current folder: ellipsize
  }
  lv_obj_set_ext_click_area(c, 6);
  lv_obj_add_event_cb(c, crumb_cb, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
  header_mark_nav(header, c); // keypad-selectable + focus underline
}

// --- status icons -----------------------------------------------

static lv_obj_t *add_status_icon(lv_obj_t *row, const char *symbol) {
  lv_obj_t *l = lv_label_create(row);
  lv_label_set_text(l, symbol);
  lv_obj_set_style_text_color(l, g_palette.accent2, 0);
  return l;
}

// --- public -----------------------------------------------------

lv_obj_t *header_create(lv_obj_t *parent, const char *title, void (*back_cb)()) {
  lv_obj_t *h = lv_obj_create(parent);
  lv_obj_remove_style_all(h);
  lv_obj_add_style(h, theme_style_status_bar(), 0);
  lv_obj_set_size(h, SCREEN_W, HEADER_H);
  lv_obj_set_pos(h, 0, 0);
  lv_obj_clear_flag(h, LV_OBJ_FLAG_SCROLLABLE);

  lv_coord_t left = 6;
  if (back_cb) {
    lv_obj_t *chev = lv_label_create(h);
    lv_label_set_text(chev, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(chev, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(chev, g_palette.accent2, 0);
    lv_obj_set_ext_click_area(chev, 10);
    lv_obj_add_event_cb(chev, chevron_cb, LV_EVENT_CLICKED,
                        reinterpret_cast<void *>(back_cb));
    lv_obj_align(chev, LV_ALIGN_LEFT_MID, left, 0);
    header_mark_nav(h, chev); // keypad-selectable + focus underline
    left = 26;
  }

  // The title slot: a clipped flex row that holds either one plain label or a
  // breadcrumb of clickable segments. Stashed in the header's user_data.
  lv_obj_t *slot = lv_obj_create(h);
  lv_obj_remove_style_all(slot);
  lv_obj_clear_flag(slot, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(slot, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(slot, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(slot, 5, 0);
  lv_obj_set_height(slot, LV_SIZE_CONTENT);
  lv_obj_set_width(slot, kTitleRight - left);
  lv_obj_align(slot, LV_ALIGN_LEFT_MID, left, 0);
  lv_obj_set_style_text_font(slot, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(slot, g_palette.accent2, 0);
  lv_obj_set_user_data(h, slot);
  header_set_title(h, title);

  lv_obj_t *icons = lv_obj_create(h);
  lv_obj_remove_style_all(icons);
  lv_obj_set_size(icons, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(icons, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(icons, 10, 0);
  lv_obj_clear_flag(icons, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_align(icons, LV_ALIGN_RIGHT_MID, -4, 0);

  add_status_icon(icons, LV_SYMBOL_WIFI);
  lv_obj_t *sd_ic = add_status_icon(icons, LV_SYMBOL_SD_CARD);
  lv_obj_set_style_text_opa(sd_ic, sd_ok() ? LV_OPA_COVER : LV_OPA_30, 0);
  s_sd_header = h;
  s_sd_icon = sd_ic;
  lv_obj_t *kb_ic = add_status_icon(icons, LV_SYMBOL_KEYBOARD);
  lv_obj_set_style_text_opa(kb_ic, cardkb_present() ? LV_OPA_COVER : LV_OPA_30, 0);
  s_kb_header = h;
  s_kb_icon = kb_ic;
  lv_obj_add_event_cb(h, header_deleted_cb, LV_EVENT_DELETE, nullptr);
  lv_obj_t *clock = lv_label_create(icons);
  lv_label_set_text(clock, "--:--");
  lv_obj_set_style_text_color(clock, g_palette.accent2, 0);

  return h;
}

void header_refresh_sd(void) {
  if (s_sd_icon)
    lv_obj_set_style_text_opa(s_sd_icon, sd_ok() ? LV_OPA_COVER : LV_OPA_30, 0);
}

void header_refresh_kb(void) {
  if (s_kb_icon)
    lv_obj_set_style_text_opa(s_kb_icon, cardkb_present() ? LV_OPA_COVER : LV_OPA_30, 0);
}

void header_set_title(lv_obj_t *header, const char *title) {
  lv_obj_t *slot = (lv_obj_t *)lv_obj_get_user_data(header);
  if (!slot) return;
  lv_obj_clean(slot);
  lv_obj_set_user_data(slot, nullptr); // no crumb callback in plain mode

  lv_obj_t *lbl = lv_label_create(slot);
  lv_label_set_text(lbl, title);
  lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
  lv_obj_set_flex_grow(lbl, 1);
}

static void action_cb(lv_event_t *e) {
  void (*cb)() = reinterpret_cast<void (*)()>(lv_event_get_user_data(e));
  if (cb) cb();
}

lv_obj_t *header_add_action(lv_obj_t *header, const char *symbol, void (*cb)()) {
  lv_obj_t *icons = lv_obj_get_child(header, -1); // right-side cluster, created last
  if (!icons) return nullptr;
  lv_obj_t *ic = lv_label_create(icons);
  lv_label_set_text(ic, symbol);
  lv_obj_set_style_text_color(ic, g_palette.accent2, 0);
  lv_obj_set_ext_click_area(ic, 8);
  lv_obj_add_event_cb(ic, action_cb, LV_EVENT_CLICKED, reinterpret_cast<void *>(cb));
  lv_obj_move_to_index(ic, 0); // sit leftmost in the cluster
  header_mark_nav(header, ic); // keypad-selectable + focus underline
  return ic;
}

// Walk the header subtree in child order (= visual left-to-right: chevron,
// breadcrumb segments, right-side action icons, centre-cluster buttons) and
// gather the ones opted in via header_mark_nav(). Selectability is explicit -
// status icons are never marked, so they never land here.
static void collect_nav(lv_obj_t *o, lv_obj_t **out, int *n, int cap) {
  uint32_t cnt = lv_obj_get_child_cnt(o);
  for (uint32_t i = 0; i < cnt; i++) {
    lv_obj_t *c = lv_obj_get_child(o, i);
    if (*n < cap && lv_obj_has_flag(c, HEADER_NAV_FLAG))
      out[(*n)++] = c;
    collect_nav(c, out, n, cap);
  }
}

int header_focus_items(lv_obj_t *header, lv_obj_t **out, int cap) {
  if (!header || !out || cap <= 0) return 0;
  int n = 0;
  collect_nav(header, out, &n, cap);
  return n;
}

lv_obj_t *header_center_cluster(lv_obj_t *header) {
  lv_obj_t *slot = (lv_obj_t *)lv_obj_get_user_data(header);
  if (slot) lv_obj_add_flag(slot, LV_OBJ_FLAG_HIDDEN);

  lv_obj_t *c = lv_obj_create(header);
  lv_obj_remove_style_all(c);
  lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(c, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(c, 10, 0);
  lv_obj_set_style_text_font(c, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(c, g_palette.accent2, 0);
  lv_obj_align(c, LV_ALIGN_CENTER, 0, 0);
  return c;
}

void header_set_crumbs(lv_obj_t *header, const char *const *segs, int n,
                       void (*on_crumb)(int)) {
  lv_obj_t *slot = (lv_obj_t *)lv_obj_get_user_data(header);
  if (!slot || n < 1) return;
  lv_obj_clean(slot);
  lv_obj_set_user_data(slot, reinterpret_cast<void *>(on_crumb));

  if (n <= 3) {
    for (int i = 0; i < n; i++) {
      if (i) add_sep(slot);
      add_crumb(header, slot, segs[i], i, i == n - 1);
    }
    return;
  }
  // Deep path: root / ... / parent / current
  add_crumb(header, slot, segs[0], 0, false);
  add_sep(slot);
  lv_obj_t *ell = lv_label_create(slot);
  lv_label_set_text(ell, "...");
  lv_obj_set_style_text_opa(ell, LV_OPA_40, 0);
  add_sep(slot);
  add_crumb(header, slot, segs[n - 2], n - 2, false);
  add_sep(slot);
  add_crumb(header, slot, segs[n - 1], n - 1, true);
}
