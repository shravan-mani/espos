#include "ui/nav.h"
#include "ui/header.h"
#include "ui/theme.h"
#include "hal/keypad.h"

#include <stdlib.h>

struct Level {
  lv_group_t *group;
  // Row-major, for the grid handler. Must cover the busiest screen or the tail
  // of a long list goes keypad-unreachable (only widgets recorded here get the
  // key handler): the file list adds up to 48 rows + a sort button - see
  // kMaxRows in filelist.cpp.
  lv_obj_t *items[52];
  int count;
  int cols; // 0 = linear
  void (*on_back)();

  // Header nav: the header's clickable icons/crumbs, joined to `group` but kept
  // out of items[] so the grid handler ignores them. ESC moves focus from the
  // content up into this set; ESC again moves it back (see key_event_cb /
  // hdr_key_event_cb). That app <-> header switch is ESC's *only* job.
  // 8 = back chevron + a collapsed breadcrumb + a few action icons, with slack.
  lv_obj_t *hdr[8];
  int hdr_count;
  int hdr_focus;
  bool in_hdr;                // focus is currently up in the header
  bool hdr_suspend;           // while set, ESC on the content does nothing (the
                              // reader's overlay owns ESC via its own handler)
  lv_obj_t *content_focus;    // where to return focus when leaving header nav
};

static Level s_stack[4]; // launcher -> app list -> editor -> modal (notes rename) is the deepest nest
static int s_top = -1;
static lv_indev_t *s_keypad = nullptr;

static Level *top_level() { return s_top >= 0 ? &s_stack[s_top] : nullptr; }

static int hdr_index_of(const Level *L, const lv_obj_t *o) {
  for (int i = 0; i < L->hdr_count; i++)
    if (L->hdr[i] == o) return i;
  return -1;
}

// Leave header nav, putting focus back on the app content.
static void exit_header(Level *L) {
  L->in_hdr = false;
  lv_obj_t *back = (L->content_focus && lv_obj_is_valid(L->content_focus))
                       ? L->content_focus
                       : (L->count > 0 ? L->items[0] : nullptr);
  if (back) lv_group_focus_obj(back);
}

// LV_EVENT_KEY on a focused header icon/crumb while header nav is active:
// arrows step along the header, ESC drops back to the content. ENTER is handled
// by LVGL itself (CLICKED on the focused clickable widget).
static void hdr_key_event_cb(lv_event_t *e) {
  Level *L = top_level();
  if (!L) return;
  const int i = hdr_index_of(L, lv_event_get_target(e));
  if (i < 0) return;
  const uint32_t key = lv_event_get_key(e);

  if (key == LV_KEY_ESC) { exit_header(L); return; }

  int ni = i;
  if (key == LV_KEY_LEFT || key == LV_KEY_UP || key == LV_KEY_PREV)
    ni = (i - 1 + L->hdr_count) % L->hdr_count;
  else if (key == LV_KEY_RIGHT || key == LV_KEY_DOWN || key == LV_KEY_NEXT)
    ni = (i + 1) % L->hdr_count;
  else
    return;

  L->in_hdr = true;
  L->hdr_focus = ni;
  if (ni != i) lv_group_focus_obj(L->hdr[ni]);
}

static int index_of(const Level *L, const lv_obj_t *o) {
  for (int i = 0; i < L->count; i++)
    if (L->items[i] == o) return i;
  return -1;
}

// LVGL forwards UP/DOWN/LEFT/RIGHT/ESC (keys the group doesn't consume itself)
// to the focused object as LV_EVENT_KEY. This handler is on every nav_add'd
// widget; it moves focus by grid geometry and lifts ESC into the header.
static void key_event_cb(lv_event_t *e) {
  Level *L = top_level();
  if (!L) return;
  const uint32_t key = lv_event_get_key(e);

  if (key == LV_KEY_ESC) {
    // ESC's only job is to switch between the app content and its header
    // ("app menu"): this first ESC lifts focus into the header, a second ESC
    // (hdr_key_event_cb) drops it back. ESC never leaves a screen or pops a
    // level - that's ENTER on the header back-chevron, or touch. Modal
    // dialogs (notes rename, reader menu/overlay) wire their own ESC-to-close.
    if (L->hdr_count > 0 && !L->hdr_suspend && !L->in_hdr) {
      L->content_focus = lv_event_get_target(e);
      L->in_hdr = true;
      L->hdr_focus = 0;
      lv_group_focus_obj(L->hdr[0]);
    }
    return;
  }

  const int i = index_of(L, lv_event_get_target(e));
  if (i < 0 || L->count <= 1) return;

  int target = -1;
  if (L->cols <= 0) {
    if (key == LV_KEY_LEFT || key == LV_KEY_UP || key == LV_KEY_PREV)
      target = (i - 1 + L->count) % L->count;
    else if (key == LV_KEY_RIGHT || key == LV_KEY_DOWN || key == LV_KEY_NEXT)
      target = (i + 1) % L->count;
  } else {
    const int rows = (L->count + L->cols - 1) / L->cols;
    int row = i / L->cols;
    int col = i % L->cols;
    switch (key) {
      case LV_KEY_LEFT:  col = (col - 1 + L->cols) % L->cols; break;
      case LV_KEY_RIGHT: col = (col + 1) % L->cols;           break;
      case LV_KEY_UP:    row = (row - 1 + rows) % rows;        break;
      case LV_KEY_DOWN:  row = (row + 1) % rows;               break;
      default: return;
    }
    target = row * L->cols + col;
    if (target >= L->count) target = L->count - 1; // short last row -> nearest tile
  }

  if (target >= 0 && target != i) lv_group_focus_obj(L->items[target]);
}

static void push_level(void (*on_back)()) {
  s_top++;
  Level *L = &s_stack[s_top];
  L->group = lv_group_create();
  lv_group_set_wrap(L->group, true);
  L->count = 0;
  L->cols = 0;
  L->on_back = on_back;
  L->hdr_count = 0;
  L->hdr_focus = 0;
  L->in_hdr = false;
  L->hdr_suspend = false;
  L->content_focus = nullptr;
  if (s_keypad) lv_indev_set_group(s_keypad, L->group);
  keypad_flush(); // input buffered for the old level must not act on the new one
}

void nav_init(lv_indev_t *keypad) {
  s_keypad = keypad;
  s_top = -1;
  push_level(nullptr); // base level = launcher, no back
}

lv_group_t *nav_group() {
  Level *L = top_level();
  return L ? L->group : nullptr;
}

void nav_add(lv_obj_t *obj) {
  Level *L = top_level();
  if (!L || !obj) return;
  lv_group_add_obj(L->group, obj);
  if (L->count < (int)(sizeof(L->items) / sizeof(L->items[0]))) {
    L->items[L->count++] = obj;
    lv_obj_add_event_cb(obj, key_event_cb, LV_EVENT_KEY, nullptr);
  }
}

void nav_set_grid_cols(int cols) {
  Level *L = top_level();
  if (L) L->cols = cols;
}

void nav_push(void (*on_back)()) {
  if (s_top + 1 >= (int)(sizeof(s_stack) / sizeof(s_stack[0]))) return;
  push_level(on_back);
}

void nav_pop() {
  Level *L = top_level();
  if (s_top <= 0 || !L) return; // never pop the base level
  lv_group_del(L->group);        // objects survive; the caller deletes its own UI
  s_top--;
  s_stack[s_top].in_hdr = false; // revealed level starts back in its content
  if (s_keypad) lv_indev_set_group(s_keypad, s_stack[s_top].group);
  keypad_flush(); // e.g. the 2nd of a CR/LF Enter pair after a back-chevron activate
}

void nav_attach_header(lv_obj_t *header) {
  Level *L = top_level();
  if (!L) return;

  // Detach anything from a previous call that's still alive (a rebuilt
  // breadcrumb deletes its old crumb labels - those pointers just go stale).
  for (int i = 0; i < L->hdr_count; i++) {
    lv_obj_t *o = L->hdr[i];
    if (o && lv_obj_is_valid(o)) {
      lv_obj_remove_event_cb(o, hdr_key_event_cb);
      lv_group_remove_obj(o);
    }
  }
  L->hdr_count = 0;
  L->in_hdr = false;
  L->hdr_focus = 0;
  L->content_focus = nullptr;
  if (!header) return;

  L->hdr_count = header_focus_items(header, L->hdr,
                                   (int)(sizeof(L->hdr) / sizeof(L->hdr[0])));
  for (int i = 0; i < L->hdr_count; i++) {
    lv_group_add_obj(L->group, L->hdr[i]);
    lv_obj_add_event_cb(L->hdr[i], hdr_key_event_cb, LV_EVENT_KEY, nullptr);
  }
}

void nav_suspend_header(bool suspend) {
  Level *L = top_level();
  if (!L) return;
  L->hdr_suspend = suspend;
  if (suspend && L->in_hdr) exit_header(L);
}

void nav_focus_ring(lv_obj_t *w, lv_coord_t pad) {
  if (!w) return;
  lv_obj_set_style_outline_color(w, g_palette.accent1, LV_STATE_FOCUSED);
  lv_obj_set_style_outline_width(w, 2, LV_STATE_FOCUSED);
  lv_obj_set_style_outline_opa(w, LV_OPA_COVER, LV_STATE_FOCUSED);
  lv_obj_set_style_outline_pad(w, pad, LV_STATE_FOCUSED);
}

// --- slider keypad adapter ------------------------------------------
// The "LEFT/RIGHT = step + swallow; UP/DOWN -> PREV/NEXT" handler that every
// keypad-navigable slider needs (theme editor, brightness, paint brush size).
// Only the step size and setter differ between callers, so those are passed in.

struct SliderStep {
  void (*fn)(int dir, void *ud);
  void *ud;
};

static void slider_step_key_cb(lv_event_t *e) {
  uint32_t *kp = (uint32_t *)lv_event_get_param(e);
  if (!kp) return;
  SliderStep *s = (SliderStep *)lv_event_get_user_data(e);
  switch (*kp) {
    case LV_KEY_LEFT:
      if (s && s->fn) s->fn(-1, s->ud);
      lv_event_stop_processing(e);
      break;
    case LV_KEY_RIGHT:
      if (s && s->fn) s->fn(+1, s->ud);
      lv_event_stop_processing(e);
      break;
    case LV_KEY_UP:
      *kp = LV_KEY_PREV;
      break;
    case LV_KEY_DOWN:
      *kp = LV_KEY_NEXT;
      break;
    default:
      break;
  }
}

static void slider_step_del_cb(lv_event_t *e) {
  free(lv_event_get_user_data(e));
}

void nav_slider_add(lv_obj_t *slider, void (*on_step)(int, void *), void *ud) {
  if (!slider) return;
  SliderStep *s = (SliderStep *)malloc(sizeof(SliderStep));
  if (s) {
    s->fn = on_step;
    s->ud = ud;
    lv_obj_add_event_cb(slider, slider_step_key_cb,
                        (lv_event_code_t)(LV_EVENT_KEY | LV_EVENT_PREPROCESS), s);
    lv_obj_add_event_cb(slider, slider_step_del_cb, LV_EVENT_DELETE, s);
  }
  nav_add(slider); // adds nav's own KEY handler after the PREPROCESS one
}

void nav_reset_level() {
  Level *L = top_level();
  if (!L) return;
  // Strip our key handler so a widget that outlives the rebuild (e.g. a
  // persistent bottom-bar button) doesn't collect a duplicate on re-add.
  for (int i = 0; i < L->count; i++)
    lv_obj_remove_event_cb(L->items[i], key_event_cb);
  for (int i = 0; i < L->hdr_count; i++)
    if (L->hdr[i] && lv_obj_is_valid(L->hdr[i]))
      lv_obj_remove_event_cb(L->hdr[i], hdr_key_event_cb);
  lv_group_remove_all_objs(L->group);
  L->count = 0;
  L->hdr_count = 0;
  L->in_hdr = false;
}
