// The settings dialog.
#pragma once

#include <windows.h>

#include "config.h"
#include "crypto_win.h"

// Shows the settings dialog. cfg and keys are updated and saved when the
// user presses OK; returns false if cancelled. The mode can only be chosen
// while cfg.mode is Unset (first run); after that it is shown read-only and
// can only be changed by editing the INI file and restarting.
bool run_settings_dialog(HWND parent, Config& cfg, Keys& keys, bool keys_valid);
