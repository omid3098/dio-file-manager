#include <windows.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fs.h"
#include "quicklook.h"

/* QuickLook names its pipe after the signed-in user's SID, so each user's Dio talks to that user's QuickLook. */
static wchar_t pipe_name[160];
static bool named;

static bool name_pipe(void) {
    if (named) return pipe_name[0] != 0;
    named = true;
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    union { TOKEN_USER user; BYTE bytes[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)]; } info;
    DWORD n;
    wchar_t *sid = NULL;
    if (GetTokenInformation(token, TokenUser, &info, sizeof info, &n) && ConvertSidToStringSidW(info.user.User.Sid, &sid)) {
        _snwprintf_s(pipe_name, _countof(pipe_name), _TRUNCATE, L"\\\\.\\pipe\\QuickLook.App.Pipe.%s", sid);
        LocalFree(sid);
    }
    CloseHandle(token);
    return pipe_name[0] != 0;
}

/* One message per connection, as QuickLook reads it: a line of UTF-8. The pipe has one instance, so a connection that
 * finds it busy (QuickLook still reading the previous message) waits a moment for it. */
static bool ql_send(const char *verb, const char *path) {
    if (!path || !name_pipe()) return false;
    HANDLE pipe = CreateFileW(pipe_name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(pipe_name, 200))
        pipe = CreateFileW(pipe_name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (pipe == INVALID_HANDLE_VALUE) return false;
    char line[FS_PATH_MAX + 64];
    int len = snprintf(line, sizeof line, "QuickLook.App.PipeMessages.%s|%s\r\n", verb, path);
    DWORD written = 0;
    bool ok = len > 0 && len < (int)sizeof line && WriteFile(pipe, line, (DWORD)len, &written, NULL) && written == (DWORD)len;
    CloseHandle(pipe);
    return ok;
}

bool quicklook_toggle(const char *path) { return ql_send("Toggle", path); }
bool quicklook_switch(const char *path) { return ql_send("Switch", path); }
