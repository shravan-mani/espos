// The home screen: status bar + a data-driven grid of app tiles + a footer
// strip, styled entirely from theme.h's palette. Adding an app later means
// adding one entry to the array in launcher.cpp - the flex-wrap grid
// reflows on its own, no layout rework needed.
#pragma once

// Builds the launcher UI on the currently active LVGL screen. Call once,
// after display_init() and theme_init().
void launcher_build();
