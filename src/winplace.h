#ifndef DFM_WINPLACE_H
#define DFM_WINPLACE_H
/* A new window opens where the last one closed, at its size, and maximized if it was. Kept in
 * HKCU\Software\Dio File Manager\WindowPlacement. */
#include <stdbool.h>

void winplace_save(void *hwnd);
bool winplace_restore(void *hwnd);   /* before the window is shown; true when it should open maximized */
#endif
