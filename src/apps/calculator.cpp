#include "apps/calculator.h"
#include "ui/header.h"
#include "ui/nav.h"
#include "ui/theme.h"
#include "config.h"

#include <Arduino.h>
#include <lvgl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {

// --- widgets -------------------------------------------------------

lv_obj_t *s_root = nullptr;
lv_obj_t *s_hdr = nullptr;
lv_obj_t *s_disp = nullptr;
lv_obj_t *s_bm = nullptr;

// --- calculator state (immediate-execution) ----------------------
//
// s_acc is the running left operand; s_op the operator waiting on a right
// operand. While the user types a number it lives in s_buf (s_typing). "="
// remembers the last op + right operand so pressing it again repeats.

double s_acc = 0;
char s_op = 0;       // 0 / '+' / '-' / '*' / '/'
char s_buf[16] = ""; // number being typed
bool s_typing = false;
bool s_err = false;

char s_rep_op = 0; // last "=" operator, for repeat-equals
double s_rep_rhs = 0;

const int kMaxDigits = 12;

// btnmatrix map - ragged rows squared up with per-button widths below so the
// four operator/util keys line up in a column.
const char *kMap[] = {
    "AC", "DEL", "/", "\n",
    "7",  "8",   "9", "*", "\n",
    "4",  "5",   "6", "-", "\n",
    "1",  "2",   "3", "+", "\n",
    "0",  ".",   "=", "",
};

// --- formatting / render ----------------------------------------

void fmt(double v, char *out, size_t cap) {
  snprintf(out, cap, "%.10g", v);
  if (strcmp(out, "-0") == 0) strcpy(out, "0"); // no negative zero
}

void render() {
  if (!s_disp) return;
  if (s_err) {
    lv_label_set_text(s_disp, "Error");
    return;
  }
  if (s_typing) {
    lv_label_set_text(s_disp, s_buf[0] ? s_buf : "0");
    return;
  }
  char out[32];
  fmt(s_acc, out, sizeof(out));
  lv_label_set_text(s_disp, out);
}

// --- arithmetic ------------------------------------------------

bool compute(double a, char op, double b, double *out) {
  switch (op) {
    case '+': *out = a + b; break;
    case '-': *out = a - b; break;
    case '*': *out = a * b; break;
    case '/':
      if (b == 0) return false;
      *out = a / b;
      break;
    default: return false;
  }
  return isfinite(*out);
}

void set_error() {
  s_err = true;
  s_typing = false;
  s_op = s_rep_op = 0;
  render();
}

// --- key handlers --------------------------------------------

void clear_all() {
  s_acc = 0;
  s_op = 0;
  s_buf[0] = '\0';
  s_typing = false;
  s_err = false;
  s_rep_op = 0;
  s_rep_rhs = 0;
}

void on_digit(char c) {
  if (s_err) clear_all();
  if (!s_typing) {
    s_buf[0] = '\0';
    s_typing = true;
    s_rep_op = 0;
  }
  size_t n = strlen(s_buf);
  if (strcmp(s_buf, "0") == 0) {
    if (c == '0') { render(); return; } // no "00..."
    s_buf[0] = c;                        // "0" -> first significant digit
    s_buf[1] = '\0';
  } else if ((int)n < kMaxDigits) {
    s_buf[n] = c;
    s_buf[n + 1] = '\0';
  }
  render();
}

void on_dot() {
  if (s_err) clear_all();
  if (!s_typing) {
    strcpy(s_buf, "0.");
    s_typing = true;
    s_rep_op = 0;
    render();
    return;
  }
  size_t n = strlen(s_buf);
  if (!strchr(s_buf, '.') && (int)n < kMaxDigits) {
    s_buf[n] = '.';
    s_buf[n + 1] = '\0';
  }
  render();
}

void on_op(char op) {
  if (s_err) return;
  if (s_typing) {
    double rhs = atof(s_buf);
    if (s_op) {
      double r;
      if (!compute(s_acc, s_op, rhs, &r)) { set_error(); return; }
      s_acc = r;
    } else {
      s_acc = rhs;
    }
    s_typing = false;
  }
  // (not typing: reuse whatever's already in s_acc as the left operand)
  s_op = op;
  s_rep_op = 0;
  render();
}

void on_equals() {
  if (s_err) return;

  double rhs;
  char op;
  bool from_typing = s_typing;
  if (s_typing) {
    rhs = atof(s_buf);
    s_typing = false;
    op = s_op;
  } else if (s_rep_op) {
    op = s_rep_op; // repeat the last "="
    rhs = s_rep_rhs;
  } else {
    op = s_op;
    rhs = s_acc;
  }

  if (op == 0) {
    if (from_typing) s_acc = rhs;
    render();
    return;
  }

  double r;
  if (!compute(s_acc, op, rhs, &r)) { set_error(); return; }
  s_acc = r;
  s_rep_op = op;
  s_rep_rhs = rhs;
  s_op = 0;
  render();
}

void on_del() {
  if (s_err) { clear_all(); render(); return; }
  if (s_typing) {
    size_t n = strlen(s_buf);
    if (n > 0) s_buf[n - 1] = '\0';
    if (s_buf[0] == '\0' || strcmp(s_buf, "-") == 0) {
      s_buf[0] = '\0';
      s_typing = false;
    }
  }
  render();
}

void bm_cb(lv_event_t *e) {
  uint32_t id = lv_btnmatrix_get_selected_btn(s_bm);
  if (id == LV_BTNMATRIX_BTN_NONE) return;
  const char *t = lv_btnmatrix_get_btn_text(s_bm, id);
  if (!t) return;

  if (t[1] == '\0' && t[0] >= '0' && t[0] <= '9') {
    on_digit(t[0]);
  } else if (strcmp(t, ".") == 0) {
    on_dot();
  } else if (strcmp(t, "=") == 0) {
    on_equals();
  } else if (strcmp(t, "AC") == 0) {
    clear_all();
    render();
  } else if (strcmp(t, "DEL") == 0) {
    on_del();
  } else { // + - * /
    on_op(t[0]);
  }
}

// --- open / close --------------------------------------------

void calc_close_async(void *);
void calc_leave() { lv_async_call(calc_close_async, nullptr); }

void calc_close_async(void *) {
  if (!s_root) return;
  nav_pop();
  lv_obj_del(s_root);
  s_root = s_hdr = s_disp = s_bm = nullptr;
  Serial.println("calc: closed");
}

} // namespace

void calculator_open() {
  if (s_root) return; // one instance

  clear_all();

  s_root = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, theme_style_screen_bg(), 0);
  lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_root, 0, 0);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

  s_hdr = header_create(s_root, "CALC", calc_leave);

  // Result display: a card strip under the header, value right-aligned.
  lv_obj_t *disp_box = lv_obj_create(s_root);
  lv_obj_remove_style_all(disp_box);
  lv_obj_set_pos(disp_box, 0, HEADER_H);
  lv_obj_set_size(disp_box, SCREEN_W, 46);
  lv_obj_set_style_bg_color(disp_box, lv_color_lighten(g_palette.bg, 24), 0);
  lv_obj_set_style_bg_opa(disp_box, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_right(disp_box, 12, 0);
  lv_obj_clear_flag(disp_box, LV_OBJ_FLAG_SCROLLABLE);

  s_disp = lv_label_create(disp_box);
  lv_label_set_long_mode(s_disp, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_font(s_disp, &lv_font_montserrat_24, 0);
  lv_obj_set_style_text_color(s_disp, g_palette.accent2, 0);
  lv_obj_align(s_disp, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_label_set_text(s_disp, "0");

  // Keypad.
  s_bm = lv_btnmatrix_create(s_root);
  lv_btnmatrix_set_map(s_bm, kMap);
  lv_btnmatrix_set_btn_width(s_bm, 0, 2);  // "AC" spans two columns
  lv_btnmatrix_set_btn_width(s_bm, 15, 2); // "0"  spans two columns
  lv_obj_set_pos(s_bm, 0, HEADER_H + 46);
  lv_obj_set_size(s_bm, SCREEN_W, SCREEN_H - HEADER_H - 46);
  lv_obj_clear_flag(s_bm, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_set_style_bg_opa(s_bm, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(s_bm, 0, 0);
  lv_obj_set_style_pad_all(s_bm, 4, 0);
  lv_obj_set_style_pad_row(s_bm, 4, 0);
  lv_obj_set_style_pad_column(s_bm, 4, 0);

  lv_obj_set_style_radius(s_bm, 4, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(s_bm, lv_color_lighten(g_palette.bg, 24), LV_PART_ITEMS);
  lv_obj_set_style_bg_opa(s_bm, LV_OPA_COVER, LV_PART_ITEMS);
  lv_obj_set_style_text_color(s_bm, g_palette.accent2, LV_PART_ITEMS);
  lv_obj_set_style_text_font(s_bm, &lv_font_montserrat_20, LV_PART_ITEMS);
  lv_obj_set_style_border_width(s_bm, 0, LV_PART_ITEMS);
  // Same accent cue as everything else on focus / press.
  lv_obj_set_style_bg_color(s_bm, g_palette.accent1, LV_PART_ITEMS | LV_STATE_FOCUSED);
  lv_obj_set_style_bg_color(s_bm, g_palette.accent1, LV_PART_ITEMS | LV_STATE_PRESSED);

  lv_obj_add_event_cb(s_bm, bm_cb, LV_EVENT_VALUE_CHANGED, nullptr);

  nav_push(calc_leave);
  nav_add(s_bm); // sole nav stop; btnmatrix's own arrow-nav walks the keys
  lv_group_focus_obj(s_bm);
  nav_attach_header(s_hdr); // ESC -> back chevron, ENTER there leaves

  Serial.println("calc: opened");
}
