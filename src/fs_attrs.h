/* Shared by the UTF-16 search walker and UTF-8 listings. */
#ifndef DFM_FS_ATTRS_H
#define DFM_FS_ATTRS_H
#include <windows.h>
#include "fs.h"

static inline uint32_t fs_entry_flags(DWORD attrs, bool dot) {
    return ((attrs & FILE_ATTRIBUTE_DIRECTORY) ? FS_DIR : 0) |
           ((attrs & FILE_ATTRIBUTE_HIDDEN) || dot ? FS_HIDDEN : 0) |
           ((attrs & FILE_ATTRIBUTE_SYSTEM) ? FS_SYSTEM : 0) |
           ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) ? FS_LINK : 0);
}
#endif
