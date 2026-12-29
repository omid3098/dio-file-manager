#pragma once
#include <cui/cui_app.h>

enum { WINPLACE_MIN_WIDTH = 360, WINPLACE_MIN_HEIGHT = 280 };

bool winplace_restore(cui_window_placement *p, const wchar_t *window_property);
bool winplace_save(const cui_window_placement *p);
