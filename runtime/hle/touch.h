// The host's virtual touch screen (runtime/hle/touch.c): what nn::hid::GetTouchScreenState(s) report.
#pragma once
#include <stdint.h>
#define TOUCH_MAX 16
typedef struct { int x, y, id; } TouchPoint;  // 1280x720 touch screen coordinates
void touch_set(int n, const TouchPoint *pts);  // the fingers down now (n = 0: none)
