#include "ui/modal.h"
#include "ui/nav.h"
#include "ui/theme.h"
#include "config.h"

#include <lvgl.h>

// Extracted verbatim from the notes-editor rename modal (the canonical one) so
// the notes rename / delete-confirm modals stay pixel-identical; the settings
// Restart modal now conforms to the same look.

namespace {

void (*s_on_ok)() = nullptr;
void (*s_on_cancel)() = nullptr;
lv_obj_t *s_scrim = nullptr;

void scrim_cb(lv_event_t *e) {
  // Only a direct hit on the scrim (events don't bubble from the panel).
  if (lv_event_get_target(e) == s_scrim && s_on_cancel) s_on_cancel();
}
void ok_cb(lv_event_t *) {
  if (s_on_ok) s_on_ok();
}
void cancel_cb(lv_event_t *) {
  if (s_on_cancel) s_on_cancel();
}

} // namespace

lv_obj_t *modal_open(const char *title, const char *ok_text, bool ok_danger,
                     void (*on_ok)(), void (*on_cancel)()) {
  s_on_ok = on_ok;
  s_on_cancel = on_cancel;

  s_scrim = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_scrim);
  lv_obj_set_size(s_scrim, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_scrim, 0, 0);
  lv_obj_add_flag(s_scrim, LV_OBJ_FLAG_CLICKABLE); // swallow taps behind it
  lv_obj_clear_flag(s_scrim, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(s_scrim, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(s_scrim, LV_OPA_60, 0);
  lv_obj_add_event_cb(s_scrim, scrim_cb, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *panel = lv_obj_create(s_scrim);
  lv_obj_set_size(panel, 264, LV_SIZE_CONTENT);
  lv_obj_center(panel);
  lv_obj_set_style_bg_color(panel, g_palette.bg, 0);
  lv_obj_set_style_border_color(panel, g_palette.accent1, 0);
  lv_obj_set_style_border_width(panel, 2, 0);
  lv_obj_set_style_pad_all(panel, 14, 0);
  lv_obj_set_style_pad_row(panel, 10, 0);
  lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *ttl = lv_label_create(panel);
  lv_label_set_text(ttl, title);
  lv_obj_set_width(ttl, lv_pct(100));
  lv_label_set_long_mode(ttl, LV_LABEL_LONG_DOT); // a long "Delete \"name\"?" ellipsizes
  lv_obj_set_style_text_align(ttl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(ttl, g_palette.accent2, 0);

  lv_obj_t *row = lv_obj_create(panel);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *cancel = lv_btn_create(row);
  lv_obj_add_event_cb(cancel, cancel_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *cl = lv_label_create(cancel);
  lv_label_set_text(cl, "Cancel");
  lv_obj_center(cl);

  lv_obj_t *ok = lv_btn_create(row);
  lv_obj_set_style_bg_color(ok, g_palette.accent1, 0);
  lv_obj_add_event_cb(ok, ok_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *ol = lv_label_create(ok);
  lv_label_set_text(ol, ok_text);
  lv_obj_center(ol);

  nav_push(on_cancel); // one push; no header -> ESC inert
  nav_set_grid_cols(0);
  nav_add(cancel);
  nav_add(ok);
  lv_group_focus_obj(ok_danger ? cancel : ok);

  return panel;
}

void modal_close(lv_obj_t *scrim) {
  nav_pop();
  if (scrim) lv_obj_del(scrim);
  if (scrim == s_scrim) {
    s_scrim = nullptr;
    s_on_ok = s_on_cancel = nullptr;
  }
}
