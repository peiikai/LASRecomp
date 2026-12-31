// Android: the device's state for Show advanced information (android_device.h). From LASRecompAndroid by mamcjr (MIT).
#include "android_device.h"

#include <jni.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "android_storage.h"

static _Atomic int g_percent = -1, g_decidegrees;

JNIEXPORT void JNICALL Java_com_lasrecomp_LASRecompActivity_nativeBattery(JNIEnv *env, jclass cls, jint percent, jint decidegrees) {
    (void)env, (void)cls;
    atomic_store(&g_decidegrees, decidegrees);
    atomic_store(&g_percent, percent);
}

bool android_battery(int *percent, float *celsius) {
    static bool asked;
    if (!asked) asked = true, android_call("watchBattery");
    *percent = atomic_load(&g_percent);
    *celsius = atomic_load(&g_decidegrees) / 10.0f;
    return *percent >= 0;
}

static bool read_line(const char *path, char *buf, int size) {
    FILE *f = fopen(path, "re");
    bool ok = f && fgets(buf, size, f);
    if (f) fclose(f);
    if (ok) buf[strcspn(buf, "\n")] = 0;
    return ok;
}

static float zone_temp(int z) {  // (thousandths of a degree; 0: not readable, or not a temperature)
    char path[64], v[32];
    snprintf(path, sizeof path, "/sys/class/thermal/thermal_zone%d/temp", z);
    float t = read_line(path, v, sizeof v) ? (float)atol(v) / 1000 : 0;
    return t > 1 && t < 150 ? t : 0;
}

float android_soc_temp(void) {
    static int zone = -2;  // (-1: none)
    if (zone == -2) {
        zone = -1;
        char name[64] = "", type[64], path[64];
        for (int z = 0, best = 0; z < 128; z++) {
            snprintf(path, sizeof path, "/sys/class/thermal/thermal_zone%d/type", z);
            if (!read_line(path, type, sizeof type)) continue;
            int score = strstr(type, "cpu") ? 2 : strstr(type, "soc") || strstr(type, "aoss") ? 1 : 0;
            if (score > best && zone_temp(z) > 0) best = score, zone = z, snprintf(name, sizeof name, "%s", type);
        }
        if (zone >= 0) LOG("[android] chip temperature: thermal zone %d (%s)\n", zone, name);
        else LOG("[android] chip temperature: no thermal zone an app may read\n");
    }
    return zone >= 0 ? zone_temp(zone) : 0;
}
