/* Dio uses cui_app_create, which presents opaque windows with OpenGL or GDI. */
#include "cui_win32_composition.h"

cui__win32_comp *cui__win32_comp_create(HWND hwnd, int width, int height) {
    (void)hwnd; (void)width; (void)height;
    return NULL;
}

void cui__win32_comp_destroy(cui__win32_comp *c) { (void)c; }
bool cui__win32_comp_blur(cui__win32_comp *c, bool enabled) { (void)c; (void)enabled; return false; }
bool cui__win32_comp_blur_attached(const cui__win32_comp *c) { (void)c; return false; }
bool cui__win32_comp_update_blur(cui__win32_comp *c) { (void)c; return false; }

bool cui__win32_comp_present(cui__win32_comp *c, const void *pixels, int width, int height,
                             int stride, int radius, bool round_top) {
    (void)c; (void)pixels; (void)width; (void)height;
    (void)stride; (void)radius; (void)round_top;
    return false;
}
