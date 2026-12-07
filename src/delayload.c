/* Minimal thread-safe MSVC x64 delay-load helper (replaces delayimp.lib's ~2 KB C++ helper). */
#include <windows.h>
#include <delayimp.h>
#include <stdint.h>

extern IMAGE_DOS_HEADER __ImageBase;

FARPROC WINAPI __delayLoadHelper2(PCImgDelayDescr pidd, FARPROC *ppfnIATEntry) {
    const char *base = (const char *)&__ImageBase;
    HMODULE *pmod = (HMODULE *)(base + pidd->rvaHmod);
    HMODULE mod = (HMODULE)InterlockedCompareExchangePointer((PVOID *)pmod, NULL, NULL);
    if (!mod) {
        mod = LoadLibraryExA(base + pidd->rvaDLLName, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mod) {
            RaiseException(VcppException(ERROR_SEVERITY_ERROR, ERROR_MOD_NOT_FOUND), EXCEPTION_NONCONTINUABLE, 0, NULL);
            return NULL;
        }
        HMODULE prev = (HMODULE)InterlockedCompareExchangePointer((PVOID *)pmod, mod, NULL);
        if (prev) {
            FreeLibrary(mod);
            mod = prev;
        }
    }
    FARPROC *iat = (FARPROC *)(base + pidd->rvaIAT);
    const IMAGE_THUNK_DATA64 *ent = (const IMAGE_THUNK_DATA64 *)(base + pidd->rvaINT) + (ppfnIATEntry - iat);
    LPCSTR spec = IMAGE_SNAP_BY_ORDINAL64(ent->u1.Ordinal)
        ? (LPCSTR)(uintptr_t)IMAGE_ORDINAL64(ent->u1.Ordinal)
        : (LPCSTR)(base + (uint32_t)ent->u1.AddressOfData + 2U);
    FARPROC fn = GetProcAddress(mod, spec);
    if (!fn) {
        RaiseException(VcppException(ERROR_SEVERITY_ERROR, ERROR_PROC_NOT_FOUND), EXCEPTION_NONCONTINUABLE, 0, NULL);
        return NULL;
    }
    InterlockedExchangePointer((PVOID *)ppfnIATEntry, (PVOID)fn);
    return fn;
}
