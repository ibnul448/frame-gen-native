#pragma once
#include <string>
#include <EGL/egl.h>

struct FgConfig {
    bool enabled = false;
    int mult = 2;        // pengali maks
    int quality = 1;     // 0 hemat (ME 1/4), 1 normal (1/2), 2 tinggi (penuh)
    int refresh = 120;   // Hz layar (ditulis oleh action.sh)
    std::string pkg;
    std::string profile;
};
extern FgConfig g_cfg;

void fg_start_hooking();   // hook.cpp

extern "C" {
EGLBoolean fg_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf);
EGLBoolean fg_eglSwapBuffersWithDamage(EGLDisplay dpy, EGLSurface surf, EGLint* rects, EGLint n);
__eglMustCastToProperFunctionPointerType fg_eglGetProcAddress(const char* name);
}
