#pragma once
#include "fs.h"

/* Names are internal leaf names below %APPDATA%\dio-file-manager. */
bool profile_path(wchar_t path[FS_PATH_MAX], const wchar_t *name);
bool profile_write(const wchar_t *name, const char *buf, size_t len);

/* A literal UTF-8 folder. An empty value restores Home. */
bool profile_load_start(char folder[FS_PATH_MAX]);
bool profile_save_start(const char *folder);
