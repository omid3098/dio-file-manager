#ifndef DFM_STARTFOLDER_H
#define DFM_STARTFOLDER_H
/* The folder a new window opens in when nothing names one (the Start menu, the taskbar, Win+E): Home unless the user
 * picked another with Main Menu > Start in This Folder. Kept in HKCU\Software\Dio File Manager\StartFolder. */
#include <stdbool.h>
#include <stddef.h>

const char *start_folder(void);           /* UTF-8 path, or "" for Home */
void start_folder_set(const char *path);  /* NULL or "" goes back to Home */
#endif
