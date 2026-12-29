#ifndef DFM_SEARCH_H
#define DFM_SEARCH_H
/* Recursive UTF-8 name search. keymatch.h folds the names and the query:
   case, Arabic and Persian letter forms, digits and separators do not matter. Never follows reparse points.
   Worker queues results (paced when undrained); drain transfers owned hits, so results stream without
   executing UI code on the worker. Free each hit.path, then the array with free().
   Free cancels and joins. Hidden and protected directories are pruned independently.
   errors counts inaccessible paths; last_error retains the last Win32 error. */
#include <stddef.h>
#include <stdint.h>
enum { SEARCH_QUEUE_CAP = 1024 };
typedef struct search_job search_job;
typedef struct search_hit {
    char *path;
    uint32_t attrs;   /* Win32 dwFileAttributes from WIN32_FIND_DATAW */
    uint64_t size;
    uint64_t mtime;   /* FILETIME */
} search_hit;
typedef struct search_state { int finished, cancelled; unsigned errors, last_error, alt_hits; } search_state;
search_job *search_start(const char *folder, const char *query, int show_hidden);
/* cross 0 matches the typed text only; otherwise its reading on the other keyboard layout too (keymatch.h).
   alt_hits counts the results found only through that reading. */
search_job *search_start_ex(const char *folder, const char *query, int show_hidden, int show_system, int cross);
search_hit *search_drain(search_job *job, size_t *count, search_state *state);
void search_cancel(search_job *job);
void search_free(search_job *job);
#endif
