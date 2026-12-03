#ifndef DFM_GLASS_H
#define DFM_GLASS_H
/* Glass: Windows 11's Acrylic backdrop behind the window, the blurred desktop showing through the sidebar and, dimmed, through
 * the file list. Main Menu > Style > Glass turns it on (HKCU\Software\Dio File Manager\Glass, off by default). It needs the OpenGL
 * renderer, which writes the window's alpha (cmake/cui-patches.cmake lets CUI clear to a see-through background); with the
 * software renderer the theme stays opaque. */
#include <stdbool.h>

bool glass_on(void);                       /* chosen and possible */
bool glass_chosen(void);                   /* chosen, for the menu's check */
void glass_init(void *hwnd, bool possible);
void glass_set(bool on);
void glass_tint(void *theme, bool dark);   /* after theme_apply: makes the backgrounds see-through; a cui_theme * */
#endif
