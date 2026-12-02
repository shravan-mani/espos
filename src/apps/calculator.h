// Calculator app (stage 11).
//
// A plain four-function calculator: an lv_btnmatrix keypad (digits, "." and
// + - * / with AC / DEL / =) over a right-aligned result display. Immediate
// execution, like a pocket calculator - each operator key applies the pending
// one. Fully touch- and keypad-operable via the shared nav model: the matrix
// is one nav stop, LVGL's own btnmatrix arrow-nav walks the keys, ENTER / tap
// presses one, ESC lifts to the header, its back chevron leaves.
//
// Opened from the launcher's APP_CALC tile.
#pragma once

void calculator_open();
