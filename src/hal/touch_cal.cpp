#include "hal/touch_cal.h"
#include "config.h"
#include <Arduino.h>
#include <Preferences.h>
#include <math.h>
#include <string.h>

// --- 3x3 linear solve (Cramer's rule) -------------------------------------

static double det3(const double m[3][3]) {
  return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
         m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
         m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

static bool solve3(const double M[3][3], const double v[3], double out[3]) {
  double d = det3(M);
  if (fabs(d) < 1e-6) return false; // singular / ill-conditioned
  for (int i = 0; i < 3; i++) {
    double Mi[3][3];
    memcpy(Mi, M, sizeof(Mi));
    for (int r = 0; r < 3; r++) Mi[r][i] = v[r];
    out[i] = det3(Mi) / d;
  }
  return true;
}

// --- fit -----------------------------------------------------------------

bool touch_cal_solve(const int32_t *rx, const int32_t *ry, const int32_t *sx,
                     const int32_t *sy, int n, TouchCal *out) {
  if (n < 3) return false;

  // Normal equations for  s = a*rx + b*ry + c  (shared M for the x and y fit).
  double Sxx = 0, Sxy = 0, Sx = 0, Syy = 0, Sy = 0;
  double vx[3] = {0, 0, 0}, vy[3] = {0, 0, 0};
  for (int i = 0; i < n; i++) {
    double X = rx[i], Y = ry[i];
    Sxx += X * X;
    Sxy += X * Y;
    Sx += X;
    Syy += Y * Y;
    Sy += Y;
    vx[0] += X * sx[i];
    vx[1] += Y * sx[i];
    vx[2] += sx[i];
    vy[0] += X * sy[i];
    vy[1] += Y * sy[i];
    vy[2] += sy[i];
  }
  double M[3][3] = {{Sxx, Sxy, Sx}, {Sxy, Syy, Sy}, {Sx, Sy, (double)n}};

  double cx[3], cy[3];
  if (!solve3(M, vx, cx)) return false;
  if (!solve3(M, vy, cy)) return false;

  out->magic = kTouchCalMagic;
  out->ax = cx[0];
  out->bx = cx[1];
  out->cx = cx[2];
  out->ay = cy[0];
  out->by = cy[1];
  out->cy = cy[2];
  return true;
}

float touch_cal_max_residual(const TouchCal &c, const int32_t *rx,
                             const int32_t *ry, const int32_t *sx,
                             const int32_t *sy, int n) {
  float worst = 0.0f;
  for (int i = 0; i < n; i++) {
    float px = c.ax * rx[i] + c.bx * ry[i] + c.cx;
    float py = c.ay * rx[i] + c.by * ry[i] + c.cy;
    float e = sqrtf((px - sx[i]) * (px - sx[i]) + (py - sy[i]) * (py - sy[i]));
    if (e > worst) worst = e;
  }
  return worst;
}

void touch_cal_apply(const TouchCal &c, int16_t rx, int16_t ry, int16_t *sx,
                     int16_t *sy) {
  long x = lroundf(c.ax * rx + c.bx * ry + c.cx);
  long y = lroundf(c.ay * rx + c.by * ry + c.cy);
  *sx = (int16_t)constrain((int)x, 0, SCREEN_W - 1);
  *sy = (int16_t)constrain((int)y, 0, SCREEN_H - 1);
}

// --- default from config.h constants ------------------------------------

TouchCal touch_cal_default() {
  // Reproduce the old explicit map(): optional plate swap, then a linear
  // per-axis map from TOUCH_CAL_*_MIN/MAX onto the screen, then optional
  // mirror. Expressed as affine coefficients.
  float kx = (float)(SCREEN_W - 1) / (TOUCH_CAL_X_MAX - TOUCH_CAL_X_MIN);
  float ky = (float)(SCREEN_H - 1) / (TOUCH_CAL_Y_MAX - TOUCH_CAL_Y_MIN);
  float ox = -kx * TOUCH_CAL_X_MIN;
  float oy = -ky * TOUCH_CAL_Y_MIN;
#if TOUCH_INVERT_X
  kx = -kx;
  ox = (SCREEN_W - 1) - ox;
#endif
#if TOUCH_INVERT_Y
  ky = -ky;
  oy = (SCREEN_H - 1) - oy;
#endif

  TouchCal c = {};
  c.magic = kTouchCalMagic;
#if TOUCH_CAL_SWAP
  // screen_x comes from raw_y, screen_y from raw_x
  c.ax = 0;   c.bx = kx;  c.cx = ox;
  c.ay = ky;  c.by = 0;   c.cy = oy;
#else
  c.ax = kx;  c.bx = 0;   c.cx = ox;
  c.ay = 0;   c.by = ky;  c.cy = oy;
#endif
  return c;
}

// --- NVS ---------------------------------------------------------------

bool touch_cal_load(TouchCal *out) {
  Preferences p;
  if (!p.begin(NVS_NAMESPACE, /*readOnly=*/true)) return false;
  TouchCal c = {};
  size_t got = p.getBytes(NVS_KEY_TOUCHCAL, &c, sizeof(c));
  p.end();
  if (got != sizeof(c) || c.magic != kTouchCalMagic) return false;
  *out = c;
  return true;
}

void touch_cal_save(const TouchCal &c) {
  Preferences p;
  if (!p.begin(NVS_NAMESPACE, /*readOnly=*/false)) {
    Serial.println("touch_cal: NVS open failed, not saved");
    return;
  }
  p.putBytes(NVS_KEY_TOUCHCAL, &c, sizeof(c));
  p.end();
  Serial.println("touch_cal: saved to NVS");
}

void touch_cal_clear() {
  Preferences p;
  if (!p.begin(NVS_NAMESPACE, /*readOnly=*/false)) return;
  p.remove(NVS_KEY_TOUCHCAL);
  p.end();
}
