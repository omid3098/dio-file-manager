#ifndef DFM_RESELECT_H
#define DFM_RESELECT_H
#include <windows.h>
#include "fs.h"

/* Reveals resolve against the entire listing and return a raw index. Rename and
 * new folder resolve only among visible rows and return a visible index. */
static int reselect_index(const fs_list *list, const char *target, bool reveal, const int *vis, int vis_n) {
    int count = reveal ? list->count : vis_n;
    for (int i = 0; i < count; i++)
        if (!strcmp(fs_name(list, reveal ? i : vis[i]), target)) return i;
    /* A case-sensitive directory may contain several ordinal matches. */
    wchar_t want[FS_WPATH_MAX], name[FS_WPATH_MAX];
    if (!fs_u8_to_w(target, want, FS_WPATH_MAX)) return -1;
    int match = -1;
    for (int i = 0; i < count; i++) {
        if (fs_u8_to_w(fs_name(list, reveal ? i : vis[i]), name, FS_WPATH_MAX) &&
            CompareStringOrdinal(name, -1, want, -1, TRUE) == CSTR_EQUAL) {
            if (match >= 0) return -1;
            match = i;
        }
    }
    return match;
}
#endif
