// Theme editor - a Settings screen for the app-wide palette.
//
// Three colours (Background / Primary / Secondary). Each has a label, a
// continuous hue slider below it, a live sample swatch beside it, and Black
// / White snap buttons. Every control is a keypad nav stop as well as a
// touch target (dual-operability rule). Changes apply live via
// theme_set_palette(); leaving the screen (back chevron / Done) persists
// them with theme_save().
//
// Opened from the Settings menu (src/apps/settings.cpp) and, for bench
// testing, the Serial 't' key.
#pragma once

void theme_editor_open();
