// Android: the device's state for Show advanced information (runtime/ui/menu.mm perf_overlay).
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// The battery's charge in percent and its temperature in degrees Celsius. False until the first report: the first call
// asks for them, then the system sends each change (LASRecompActivity.watchBattery). Nothing runs before that call.
bool android_battery(int *percent, float *celsius);
// The chip's temperature in degrees Celsius, from a thermal zone of /sys an app may read; 0: none (many phones let apps
// read none). Reads a file: once a second is plenty.
float android_soc_temp(void);

#ifdef __cplusplus
}
#endif
