#include "ui/touch_calibrate.h"
#include "hal/touch.h"
#include "hal/touch_cal.h"
#include "ui/theme.h"
#include "ui/nav.h"
#include "config.h"
#include <Arduino.h>
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>

namespace {

// Five targets: four inset corners + centre. The corner inset keeps taps off
// the panel's nonlinear edge; the centre point conditions the least-squares
// fit so a slightly sloppy corner tap can't tilt the whole map.
const lv_point_t kTargets[] = {
    {30, 26},
    {SCREEN_W - 30, 26},
    {SCREEN_W - 30, SCREEN_H - 26},
    {30, SCREEN_H - 26},
    {SCREEN_W / 2, SCREEN_H / 2},
};
const int kN = (int)(sizeof(kTargets) / sizeof(kTargets[0]));

const int kStableNeeded = 10;    // consecutive in-tolerance samples locks a point
const int kReleaseNeeded = 6;    // consecutive released reads before the next point
const long kJitterTol = 90;      // max raw drift (counts) while "holding still"
const uint32_t kCancelHoldMs = 3000;
const float kMaxResidualPx = 22.0f;

enum Phase { CAL_PRESS, CAL_RELEASE, CAL_WARN, CAL_VERIFY };

// Button handlers only raise one of these; poll_cb (timer context, not event
// context) performs the actual teardown/rebuild, so we never delete an
// object from inside its own event dispatch.
enum Pending { PEND_NONE, PEND_REDO, PEND_ACCEPT, PEND_CANCEL };

struct CalState {
  bool active;
  Phase phase;
  Pending pending;
  void (*done)(bool);

  lv_obj_t *root;
  lv_obj_t *cross;
  lv_obj_t *info;
  lv_obj_t *panel;      // warn/verify button bar (dynamic)
  lv_obj_t *dot;        // verify follow-finger marker (dynamic)
  lv_obj_t *cancel_btn; // persistent Cancel (touch + keypad), shown while collecting
  lv_timer_t *timer;
  bool nav_pushed;      // we own a nav level (keypad focus scope) for the flow

  int idx;
  int stable;
  int released;
  long acc_x, acc_y;
  int acc_n;
  long ref_x, ref_y;
  uint32_t press_start;

  int32_t raw_x[kN], raw_y[kN];
  int32_t scr_x[kN], scr_y[kN];
  TouchCal prev;
  TouchCal cand;
};

// Resident only while the flow is on screen: malloc'd in touch_calibrate_start,
// freed in teardown. Keeps the ~250-byte state block out of .bss for the (vast)
// majority of runtime when nobody is calibrating.
CalState *s_state = nullptr;
#define S (*s_state)

void show_point(int i);
void finish_collection();
void enter_verify();
void enter_warn(const char *msg, bool allow_use);
void restart_collection();
void clear_dynamic();
void request_cancel();
void cal_key_cb(lv_event_t *e);
void cal_nav_add(lv_obj_t *a, lv_obj_t *b, lv_obj_t *c);

void teardown(bool ok) {
  if (S.timer) {
    lv_timer_del(S.timer);
    S.timer = nullptr;
  }
  if (S.nav_pushed) { // hand keypad focus back to the screen underneath
    nav_pop();
    S.nav_pushed = false;
  }
  if (S.root) {
    lv_obj_del(S.root); // frees every child
    S.root = nullptr;
  }
  S.cross = S.info = S.panel = S.dot = S.cancel_btn = nullptr;
  S.active = false;
  void (*cb)(bool) = S.done;
  S.done = nullptr;
  free(s_state);
  s_state = nullptr;
  if (cb) cb(ok);
}

// Raised from a button CLICKED or an ESC keypress anywhere in the flow; poll_cb
// does the actual restore + teardown next tick (never mid event-dispatch).
void request_cancel() {
  if (s_state && S.pending == PEND_NONE) S.pending = PEND_CANCEL;
}

void cal_key_cb(lv_event_t *e) {
  if (lv_event_get_key(e) == LV_KEY_ESC) request_cancel();
}

// Put the phase's on-screen buttons into our nav level and focus the first, so
// the keypad can reach them. Callers reset the level (while the old buttons are
// still alive) before deleting/rebuilding - see clear_dynamic / show_point.
void cal_nav_add(lv_obj_t *a, lv_obj_t *b, lv_obj_t *c) {
  if (!S.nav_pushed) return;
  if (a) nav_add(a);
  if (b) nav_add(b);
  if (c) nav_add(c);
  lv_obj_t *f = a ? a : (b ? b : c);
  if (f) lv_group_focus_obj(f);
}

void build_root() {
  S.root = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(S.root);
  lv_obj_set_size(S.root, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(S.root, 0, 0);
  lv_obj_add_flag(S.root, LV_OBJ_FLAG_CLICKABLE); // swallow taps meant for screens below
  lv_obj_clear_flag(S.root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(S.root, g_palette.bg, 0);
  lv_obj_set_style_bg_opa(S.root, LV_OPA_COVER, 0);

  S.info = lv_label_create(S.root);
  lv_obj_set_style_text_color(S.info, g_palette.accent2, 0);
  lv_obj_set_style_text_font(S.info, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_align(S.info, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_width(S.info, SCREEN_W - 40);
  lv_label_set_long_mode(S.info, LV_LABEL_LONG_WRAP);
  // Sits above the Cancel button / button-bar zone and clears every crosshair.
  lv_obj_align(S.info, LV_ALIGN_BOTTOM_MID, 0, -84);

  // Explicit Cancel: a clear target for touch (better than the hold-anywhere
  // gesture, which stays as a fallback) and the keypad's focus target + ENTER;
  // ESC anywhere in the flow also cancels. Visible only while collecting the
  // five points - the REDO/ACCEPT bar takes this spot on warn/verify.
  S.cancel_btn = lv_btn_create(S.root);
  lv_obj_set_size(S.cancel_btn, 120, 40);
  lv_obj_align(S.cancel_btn, LV_ALIGN_BOTTOM_MID, 0, -10);
  lv_obj_set_style_bg_color(S.cancel_btn, lv_color_lighten(g_palette.bg, 30), 0);
  lv_obj_add_event_cb(S.cancel_btn, [](lv_event_t *) { request_cancel(); },
                      LV_EVENT_CLICKED, nullptr);
  lv_obj_add_event_cb(S.cancel_btn, cal_key_cb, LV_EVENT_KEY, nullptr);
  lv_obj_t *cl = lv_label_create(S.cancel_btn);
  lv_label_set_text(cl, "Cancel");
  lv_obj_center(cl);
}

void bar(lv_obj_t *parent, lv_coord_t w, lv_coord_t h) {
  lv_obj_t *b = lv_obj_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_set_size(b, w, h);
  lv_obj_center(b);
  lv_obj_set_style_bg_color(b, g_palette.accent1, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
}

void make_crosshair() {
  S.cross = lv_obj_create(S.root);
  lv_obj_remove_style_all(S.cross);
  lv_obj_clear_flag(S.cross, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(S.cross, 44, 44);
  bar(S.cross, 44, 2);
  bar(S.cross, 2, 44);
  lv_obj_t *ring = lv_obj_create(S.cross);
  lv_obj_remove_style_all(ring);
  lv_obj_set_size(ring, 18, 18);
  lv_obj_center(ring);
  lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_color(ring, g_palette.accent2, 0);
  lv_obj_set_style_border_width(ring, 2, 0);
}

void show_point(int i) {
  S.stable = 0;
  S.acc_n = 0;
  S.acc_x = S.acc_y = 0;
  S.released = 0;
  lv_obj_clear_flag(S.cross, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_pos(S.cross, kTargets[i].x - 22, kTargets[i].y - 22);
  char b[64];
  snprintf(b, sizeof(b), "Tap and hold the crosshair\n%d / %d   (or Cancel to abort)", i + 1, kN);
  lv_label_set_text(S.info, b);
  // Collecting: the Cancel button is the only nav target. Reset first (cancel_btn
  // is persistent, so this only strips a stale event cb, never touches a freed
  // object) then re-add so repeated show_point calls don't stack duplicates.
  if (S.nav_pushed) nav_reset_level();
  if (S.cancel_btn) {
    lv_obj_clear_flag(S.cancel_btn, LV_OBJ_FLAG_HIDDEN);
    cal_nav_add(S.cancel_btn, nullptr, nullptr);
  }
}

void clear_dynamic() {
  // Drop nav's pointers to the buttons about to be deleted while they're still
  // alive (nav_reset_level walks the remembered objects). The caller re-adds the
  // live set right after via cal_nav_add / show_point.
  if (S.nav_pushed) nav_reset_level();
  if (S.panel) {
    lv_obj_del(S.panel);
    S.panel = nullptr;
  }
  if (S.dot) {
    lv_obj_del(S.dot);
    S.dot = nullptr;
  }
}

lv_obj_t *make_btn(lv_obj_t *parent, const char *text, bool accent, lv_event_cb_t cb) {
  lv_obj_t *btn = lv_btn_create(parent);
  lv_obj_set_size(btn, 132, 42);
  if (accent) lv_obj_set_style_bg_color(btn, g_palette.accent1, 0);
  lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_add_event_cb(btn, cal_key_cb, LV_EVENT_KEY, nullptr); // ESC = cancel the flow
  lv_obj_t *l = lv_label_create(btn);
  lv_label_set_text(l, text);
  lv_obj_center(l);
  return btn;
}

lv_obj_t *make_button_bar() {
  lv_obj_t *bar = lv_obj_create(S.root);
  lv_obj_remove_style_all(bar);
  lv_obj_set_size(bar, SCREEN_W, 56);
  lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  return bar;
}

void on_redo(lv_event_t *) {
  if (S.pending == PEND_NONE) S.pending = PEND_REDO;
}
void on_accept(lv_event_t *) {
  if (S.pending == PEND_NONE) S.pending = PEND_ACCEPT;
}

void enter_warn(const char *msg, bool allow_use) {
  clear_dynamic();
  if (allow_use) touch_set_cal(S.cand, false); // make the buttons hittable
  lv_obj_add_flag(S.cross, LV_OBJ_FLAG_HIDDEN);
  if (S.cancel_btn) lv_obj_add_flag(S.cancel_btn, LV_OBJ_FLAG_HIDDEN);
  lv_obj_clear_flag(S.info, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text(S.info, msg);

  S.panel = make_button_bar();
  lv_obj_t *redo = make_btn(S.panel, "REDO", false, on_redo);
  lv_obj_t *use = allow_use ? make_btn(S.panel, "USE ANYWAY", true, on_accept) : nullptr;
  cal_nav_add(redo, use, nullptr); // keypad: arrow between them, ENTER activates, ESC cancels
  S.phase = CAL_WARN;
}

void enter_verify() {
  clear_dynamic();
  touch_set_cal(S.cand, /*persist=*/false); // preview only until ACCEPT
  lv_obj_add_flag(S.cross, LV_OBJ_FLAG_HIDDEN);
  if (S.cancel_btn) lv_obj_add_flag(S.cancel_btn, LV_OBJ_FLAG_HIDDEN);
  lv_obj_clear_flag(S.info, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text(S.info, "Check it - the dot should sit under your finger");

  S.dot = lv_obj_create(S.root);
  lv_obj_remove_style_all(S.dot);
  lv_obj_clear_flag(S.dot, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(S.dot, 22, 22);
  lv_obj_set_style_radius(S.dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(S.dot, g_palette.accent1, 0);
  lv_obj_set_style_bg_opa(S.dot, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(S.dot, g_palette.accent2, 0);
  lv_obj_set_style_border_width(S.dot, 2, 0);
  lv_obj_add_flag(S.dot, LV_OBJ_FLAG_HIDDEN);

  S.panel = make_button_bar();
  lv_obj_t *redo = make_btn(S.panel, "REDO", false, on_redo);
  lv_obj_t *accept = make_btn(S.panel, "ACCEPT", true, on_accept);
  cal_nav_add(redo, accept, nullptr);
  S.phase = CAL_VERIFY;
}

void finish_collection() {
  if (!touch_cal_solve(S.raw_x, S.raw_y, S.scr_x, S.scr_y, kN, &S.cand)) {
    Serial.println("touch calibration: solve failed (degenerate points)");
    enter_warn("Couldn't compute a calibration.\nLet's try again.", /*allow_use=*/false);
    return;
  }
  float res = touch_cal_max_residual(S.cand, S.raw_x, S.raw_y, S.scr_x, S.scr_y, kN);
  Serial.printf("touch calibration: fit ok, max residual %.1f px\n", res);
  Serial.printf("  ax=%.5f bx=%.5f cx=%.2f\n", S.cand.ax, S.cand.bx, S.cand.cx);
  Serial.printf("  ay=%.5f by=%.5f cy=%.2f\n", S.cand.ay, S.cand.by, S.cand.cy);
  if (res > kMaxResidualPx) {
    char b[96];
    snprintf(b, sizeof(b), "Fit is loose (~%.0f px off).\nRedo for a tighter result?", res);
    enter_warn(b, /*allow_use=*/true);
    return;
  }
  enter_verify();
}

void restart_collection() {
  clear_dynamic();
  touch_set_cal(S.prev, false);
  S.idx = 0;
  S.stable = S.released = S.acc_n = 0;
  S.acc_x = S.acc_y = 0;
  S.press_start = 0;
  S.pending = PEND_NONE;
  S.phase = CAL_PRESS;
  show_point(0);
}

void poll_cb(lv_timer_t *) {
  // Deferred button actions (raised from event context, run here).
  if (S.pending == PEND_ACCEPT) {
    S.pending = PEND_NONE;
    touch_set_cal(S.cand, /*persist=*/true);
    teardown(true);
    return;
  }
  if (S.pending == PEND_REDO) {
    restart_collection(); // clears S.pending
    return;
  }
  if (S.pending == PEND_CANCEL) {
    S.pending = PEND_NONE;
    Serial.println("touch calibration: cancelled");
    touch_set_cal(S.prev, false);
    teardown(false);
    return;
  }

  int16_t rx = 0, ry = 0;
  bool down = touch_read_raw(&rx, &ry);

  // Hold-to-cancel: available while collecting points and on the warn screen
  // (so a wedged fit can always be escaped), not during verify.
  if (S.phase != CAL_VERIFY) {
    if (down) {
      if (!S.press_start) S.press_start = millis();
      if (millis() - S.press_start > kCancelHoldMs) {
        Serial.println("touch calibration: cancelled");
        touch_set_cal(S.prev, false);
        teardown(false);
        return;
      }
    } else {
      S.press_start = 0;
    }
  }

  switch (S.phase) {
    case CAL_PRESS: {
      if (!down) {
        S.stable = 0;
        S.acc_n = 0;
        return;
      }
      if (S.acc_n == 0) { // first contact for this point
        S.ref_x = rx;
        S.ref_y = ry;
        S.acc_x = rx;
        S.acc_y = ry;
        S.acc_n = 1;
        S.stable = 1;
        return;
      }
      if (labs((long)rx - S.ref_x) <= kJitterTol && labs((long)ry - S.ref_y) <= kJitterTol) {
        S.acc_x += rx;
        S.acc_y += ry;
        S.acc_n++;
        S.ref_x = S.acc_x / S.acc_n;
        S.ref_y = S.acc_y / S.acc_n;
        if (++S.stable >= kStableNeeded) {
          S.raw_x[S.idx] = S.acc_x / S.acc_n;
          S.raw_y[S.idx] = S.acc_y / S.acc_n;
          S.scr_x[S.idx] = kTargets[S.idx].x;
          S.scr_y[S.idx] = kTargets[S.idx].y;
          Serial.printf("touch calibration: point %d/%d raw=%ld,%ld\n", S.idx + 1, kN,
                        (long)S.raw_x[S.idx], (long)S.raw_y[S.idx]);
          lv_obj_add_flag(S.cross, LV_OBJ_FLAG_HIDDEN);
          lv_label_set_text(S.info, "Lift your finger");
          S.released = 0;
          S.phase = CAL_RELEASE;
        }
      } else { // finger moved - re-seed accumulation at the new spot
        S.ref_x = rx;
        S.ref_y = ry;
        S.acc_x = rx;
        S.acc_y = ry;
        S.acc_n = 1;
        S.stable = 1;
      }
      break;
    }
    case CAL_RELEASE: {
      if (down) {
        S.released = 0;
        break;
      }
      if (++S.released < kReleaseNeeded) break;
      if (++S.idx < kN) {
        S.phase = CAL_PRESS;
        S.acc_n = 0;
        S.stable = 0;
        show_point(S.idx);
      } else {
        finish_collection();
      }
      break;
    }
    case CAL_VERIFY: {
      TouchSample t;
      if (touch_sample(&t)) {
        lv_obj_clear_flag(S.dot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(S.dot, t.x - 11, t.y - 11);
      } else {
        lv_obj_add_flag(S.dot, LV_OBJ_FLAG_HIDDEN);
      }
      break;
    }
    case CAL_WARN:
      break;
  }
}

} // namespace

void touch_calibrate_start(void (*done_cb)(bool ok)) {
  if (s_state) return; // already running
  s_state = (CalState *)malloc(sizeof(CalState));
  if (!s_state) {
    Serial.println("touch calibration: out of memory, cannot start");
    if (done_cb) done_cb(false);
    return;
  }
  *s_state = CalState{};
  S.active = true;
  S.done = done_cb;
  S.prev = *touch_get_cal();
  S.phase = CAL_PRESS;

  build_root();
  make_crosshair();
  // Own a nav level so the keypad drives the calibration buttons, not the screen
  // underneath. Restored in teardown. (No header here, so nav's back handler is
  // only a safety net - point it at cancel.) nav_push silently no-ops if the
  // stack is full, so confirm it took by watching the active group change.
  lv_group_t *g0 = nav_group();
  nav_push(request_cancel);
  S.nav_pushed = (nav_group() != g0);
  show_point(0);
  S.timer = lv_timer_create(poll_cb, 20, nullptr);
  Serial.println("touch calibration: started (5 points; Cancel / ESC to abort)");
}

#undef S
