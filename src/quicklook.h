#ifndef DFM_QUICKLOOK_H
#define DFM_QUICKLOOK_H
/* QuickLook (github.com/QL-Win/QuickLook), the Space-bar preview many people install for Explorer. It listens on a named
 * pipe for one line per connection, "QuickLook.App.PipeMessages.<Verb>|<path>": Toggle opens the path's preview or closes
 * it when that path is already shown, and Switch changes an open preview to another path and does nothing while none is
 * open. Both return false when QuickLook is not running, so the caller can keep its own meaning for the key. */
#include <stdbool.h>

bool quicklook_toggle(const char *path);   /* UTF-8 path */
bool quicklook_switch(const char *path);
#endif
