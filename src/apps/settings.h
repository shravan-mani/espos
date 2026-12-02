// Settings menu.
//
// A static row table (kItems[] in settings.cpp) rendered as an lv_list -
// every row a keypad nav stop and a touch target. Rows so far: Theme (the
// palette editor), Calibrate touchscreen, Refresh SD card. Stage 8 appends
// WiFi join / NTP sync / brightness / system info.
#pragma once

void settings_open();
