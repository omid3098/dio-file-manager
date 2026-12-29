#define _CRT_SECURE_NO_WARNINGS
#undef NDEBUG
#include "shellmenu.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <crtdbg.h>

static sm_row rows[16];
static void row(unsigned i, const char *label, const wchar_t *verb, unsigned flags, unsigned submenu, unsigned cmd) {
    memset(rows + i, 0, sizeof *rows);
    strcpy(rows[i].label, label); wcscpy(rows[i].verb, verb); rows[i].flags = flags; rows[i].submenu = submenu; rows[i].cmd = cmd;
}
static void cleaning(void) {
    char label[768], shortcut[128];
    shellmenu_clean(L"&Open && save (&X)\tCtrl+O", label, sizeof label, shortcut, sizeof shortcut);
    assert(!strcmp(label, "Open & save") && !strcmp(shortcut, "Ctrl+O"));
    shellmenu_clean(L"فشرده‌سازی (&Z)", label, sizeof label, shortcut, sizeof shortcut);
    assert(!strcmp(label, "فشرده‌سازی") && !shortcut[0]);
    shellmenu_clean(L"Ends&", label, sizeof label, shortcut, sizeof shortcut); assert(!strcmp(label, "Ends"));
    shellmenu_clean(L"&&&A", label, sizeof label, shortcut, sizeof shortcut); assert(!strcmp(label, "&A"));
    puts("PASS label cleaning (mnemonics/CJK/Persian/shortcuts)");
}
static void filtering(void) {
    row(0,"",L"",SM_SEPARATOR,0,0);
    row(1,"Open",L"OPEN",0,0,12);
    row(2,"Open with",L"openas",0,71,13);
    row(3,"",L"",SM_SEPARATOR,0,0);
    row(4,"",L"",SM_SEPARATOR,0,0);
    row(5,"PowerRename",L"",0,0,92);
    row(6,"PowerRename",L"{9F156763-7844-4DC4-B2B1-901F640F5155}",0,0,93);
    row(7,"Same",L"one",0,0,94); row(8,"Same",L"two",0,0,95);
    row(9,"Same",L"",0,1,96); row(10,"",L"",SM_SEPARATOR,0,0);
    unsigned n = shellmenu_filter(rows,11,true,false);
    assert(n == 6 && rows[0].submenu == 71 && rows[2].cmd == 93 && rows[3].cmd == 94 && rows[4].cmd == 95 && rows[5].submenu == 1);
    /* A trailing separator is removed; exact command IDs survive compaction. */
    assert(rows[n-1].flags != SM_SEPARATOR);
    row(0,"Open",L"open",0,0,61); assert(shellmenu_filter(rows,1,false,false) == 1 && rows[0].cmd == 61);
    row(0,"Terminal",L"{9F156763-7844-4DC4-B2B1-901F640F5155}",0,0,77);
    assert(shellmenu_filter(rows,1,true,SM_TERMINAL) == 0);
    row(0,"Open",L"open",0,0,1); row(1,"Properties",L"properties",0,0,2);
    row(2,"Copy as path",L"copyaspath",0,0,3); row(3,"Terminal",L"OpenInTerminal",0,0,4);
    row(4,"Format...",L"format",0,0,5);
    assert(shellmenu_filter(rows,5,true,SM_TERMINAL) == 1 && rows[0].cmd == 5);
    row(0,"Terminal",L"OpenInTerminal",0,0,4);
    assert(shellmenu_filter(rows,1,true,0) == 1 && shellmenu_filter(rows,1,false,SM_TERMINAL) == 1);
    row(0,"Eject",L"eject",0,0,6);
    assert(shellmenu_filter(rows,1,true,SM_TERMINAL) == 1 && shellmenu_filter(rows,1,true,SM_EJECT) == 0);
    puts("PASS root-only verbs, submenu preservation, GUID pairs, distinct verbs, separators, command IDs");
}
static void protocol(void) {
    sm_frame f = {SM_MAGIC,sizeof(sm_frame)+sizeof(sm_row),SM_REPLY,1,9,77,1,0,0,0};
    assert(shellmenu_frame_valid(&f,true));
    f.count = SM_ROWS+1; assert(!shellmenu_frame_valid(&f,true)); f.count = 1;
    f.bytes--; assert(!shellmenu_frame_valid(&f,true)); f.bytes = SM_FRAME_MAX+1; assert(!shellmenu_frame_valid(&f,true));
    f.bytes = sizeof f; f.op = SM_INVOKE; f.count = 0; assert(shellmenu_frame_valid(&f,false));
    f.helper = 0; assert(!shellmenu_frame_valid(&f,false)); f.helper = 1; f.op = 99; assert(!shellmenu_frame_valid(&f,false));
    struct { sm_frame f; wchar_t path[12]; } q={{SM_MAGIC,sizeof(sm_frame)+12*sizeof(wchar_t),SM_QUERY,1,1,0,0,0,0,0},L"C:\\Windows\0"};
    assert(shellmenu_query_valid(&q.f));q.path[11]=L'x';assert(!shellmenu_query_valid(&q.f));
    q.path[11]=0;q.f.count=1;assert(!shellmenu_query_valid(&q.f));q.f.count=0;q.path[0]=0;assert(!shellmenu_query_valid(&q.f));
    struct { sm_frame f; wchar_t paths[13]; } item={{SM_MAGIC,sizeof(sm_frame)+13*sizeof(wchar_t),SM_QUERY,1,1,0,1,0,0,0},L"\0C:\\Windows\0"};
    assert(shellmenu_query_valid(&item.f));
    item.paths[1]=0;assert(!shellmenu_query_valid(&item.f));
    puts("PASS virtual-folder single item accepts empty folder, rejects empty item/background");
    unsigned char rgba[] = {16,32,64,128, 0,0,0,0}; shellmenu_pixels(rgba,2); assert(rgba[0] == 127 && rgba[1] == 63 && rgba[2] == 31 && rgba[3] == 128);
    unsigned char opaque[] = {5,6,7,0}; shellmenu_pixels(opaque,1); assert(opaque[0] == 7 && opaque[3] == 255);
    puts("PASS bounded binary frames and straight-alpha pixels");
}
static sm_result *answer(void) {
    ULONGLONG until = GetTickCount64()+6000; sm_result *r;
    while (!(r=shellmenu_take()) && GetTickCount64() < until) Sleep(5);
    assert(r); return r;
}
static void drive_root(void) {
    const char *path = "C:\\";
    assert(!_putenv_s("DFM_TEST_SHELL_MENU",""));
    uint32_t id = shellmenu_open(NULL,path,&path,1,SM_TERMINAL,(POINT){0,0});
    assert(id);
    sm_result *r = answer();
    assert(r->session == id && !r->failed && r->count);
    for (unsigned i = 0; i < r->count; i++) {
        const sm_row *item = &r->rows[i];
        if (item->submenu || (item->flags & SM_SEPARATOR)) continue;
        assert(_wcsicmp(item->verb,L"open") && _wcsicmp(item->verb,L"properties") &&
               _wcsicmp(item->verb,L"copyaspath") && _wcsicmp(item->verb,L"openinterminal") &&
               _wcsicmp(item->verb,L"{9F156763-7844-4DC4-B2B1-901F640F5155}"));
    }
    printf("PASS real C:\\ item returned %u Windows menu rows without duplicate verbs\n", r->count);
    free(r); shellmenu_close(); shellmenu_shutdown();
}
static void isolation(const char *mode, bool fail) {
    _putenv_s("DFM_TEST_SHELL_MENU",mode);
    uint32_t id = shellmenu_open(NULL,"C:\\Windows",NULL,0,0,(POINT){0,0}); assert(id);
    sm_result *r=answer(); assert(r->session == id && r->failed == fail);
    if (!strcmp(mode,"crash")) assert(r->exit_code == 0xC0000005);
    free(r); shellmenu_close(); shellmenu_shutdown();
    printf("PASS helper %s isolation\n",mode);
}
static void invoke_async(void) {
    uint32_t id=shellmenu_open(NULL,"C:\\Windows",NULL,0,0,(POINT){0,0}); sm_result *r=answer(); assert(!r->failed); free(r);
    shellmenu_invoke(id,103); shellmenu_shutdown();
}
static bool logged(const char *path, const char *needle) {
    FILE *f=fopen(path,"rb"); char text[1024]={0};
    if(f) { fread(text,1,sizeof text-1,f); fclose(f); }
    return strstr(text,needle)!=NULL;
}
static void await_log(const char *path, const char *needle) {
    ULONGLONG until=GetTickCount64()+4000;
    while(!logged(path,needle) && GetTickCount64()<until)Sleep(5);
    assert(logged(path,needle));
}
static void expand_burst(const char *log) {
    _putenv_s("DFM_TEST_SHELL_LOG",log);_putenv_s("DFM_TEST_SHELL_MENU","slow-expand");
    uint32_t id=shellmenu_open(NULL,"C:\\Windows",NULL,0,0,(POINT){0,0});sm_result *r=answer();assert(!r->failed);free(r);
    shellmenu_expand(id,1);await_log(log,"expand");
    for(unsigned i=0;i<64;i++)shellmenu_expand(id,2);
    shellmenu_expand(id,3);
    r=answer();assert(!r->failed && r->token==1);free(r);
    r=answer();assert(!r->failed && r->token==3);free(r);
    /* CLOSE must also discard unstarted expansions, preserving the session's query. */
    for(unsigned i=0;i<64;i++)shellmenu_expand(id,2);
    shellmenu_close();await_log(log,"close");shellmenu_shutdown();
    puts("PASS 64-hover bursts retain latest EXPAND and deliver CLOSE");
}
static void parent_exit(const char *log) {
    wchar_t exe[32768],cmd[33000]; STARTUPINFOW si={0}; PROCESS_INFORMATION pi={0}; si.cb=sizeof si;
    assert(GetModuleFileNameW(NULL,exe,32768)); swprintf(cmd,33000,L"\"%s\" --lifetime-parent",exe);
    _putenv_s("DFM_TEST_SHELL_LOG",log); _putenv_s("DFM_TEST_SHELL_MENU","lifetime"); _putenv_s("DFM_TEST_SHELL_ASYNC_MS","1500");
    assert(CreateProcessW(exe,cmd,NULL,NULL,FALSE,CREATE_NO_WINDOW,NULL,NULL,&si,&pi));
    assert(WaitForSingleObject(pi.hProcess,5000)==WAIT_OBJECT_0); CloseHandle(pi.hProcess);CloseHandle(pi.hThread);
    assert(!logged(log,"finished"));
    ULONGLONG until=GetTickCount64()+5000;
    while(!logged(log,"finished") && GetTickCount64()<until)Sleep(10);
    assert(logged(log,"finished")); puts("PASS async action survives actual parent process exit");
}
typedef struct idle_helper {
    HANDLE writer, reader, process;
    ULONGLONG invoked_at;
} idle_helper;

static void idle_spawn(idle_helper *h, const wchar_t *exe, const char *kind) {
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE in = NULL, out = NULL;
    assert(CreatePipe(&in, &h->writer, &sa, 0) && CreatePipe(&h->reader, &out, &sa, 0));
    assert(SetHandleInformation(h->writer, HANDLE_FLAG_INHERIT, 0));
    assert(SetHandleInformation(h->reader, HANDLE_FLAG_INHERIT, 0));
    wchar_t cmd[33000];
    assert(swprintf(cmd, 33000, L"\"%s\" --shell-menu %llu %llu 1 1", exe,
                    (unsigned long long)(ULONG_PTR)in, (unsigned long long)(ULONG_PTR)out) > 0);
    STARTUPINFOEXW si = {0};
    PROCESS_INFORMATION pi = {0};
    SIZE_T attr_size = 0;
    si.StartupInfo.cb = sizeof si;
    InitializeProcThreadAttributeList(NULL, 1, 0, &attr_size);
    si.lpAttributeList = malloc(attr_size);
    assert(si.lpAttributeList && InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &attr_size));
    HANDLE handles[] = {in, out};
    assert(UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                     handles, sizeof handles, NULL, NULL));
    /* Each synchronous spawn snapshots its own reference kind and only its two pipe ends. */
    assert(!_putenv_s("DFM_TEST_SHELL_REF", kind));
    assert(CreateProcessW(exe, cmd, NULL, NULL, TRUE,
                          CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                          NULL, NULL, &si.StartupInfo, &pi));
    DeleteProcThreadAttributeList(si.lpAttributeList);
    free(si.lpAttributeList);
    CloseHandle(in);
    CloseHandle(out);
    CloseHandle(pi.hThread);
    h->process = pi.hProcess;
}

static void idle_reply(HANDLE reader) {
    sm_frame reply;
    DWORD done;
    assert(ReadFile(reader, &reply, sizeof reply, &done, NULL) && done == sizeof reply);
    assert(shellmenu_frame_valid(&reply, true) && reply.count);
    DWORD remaining = reply.bytes - (DWORD)sizeof reply;
    char scratch[4096];
    while (remaining) {
        DWORD chunk = remaining < sizeof scratch ? remaining : (DWORD)sizeof scratch;
        assert(ReadFile(reader, scratch, chunk, &done, NULL) && done);
        remaining -= done;
    }
}

static DWORD time_left(ULONGLONG deadline) {
    ULONGLONG now = GetTickCount64();
    return now < deadline ? (DWORD)(deadline - now) : 0;
}

static void idle_lifetimes(void) {
    static const char *const kinds[2] = {"thread", "process"};
    wchar_t exe[32768];
    assert(GetModuleFileNameW(NULL, exe, 32768));
    /* Clear any log path left by earlier checks so concurrent helpers never contend on one file. */
    assert(!_putenv_s("DFM_TEST_SHELL_LOG", ""));
    assert(!_putenv_s("DFM_TEST_SHELL_MENU", "lifetime"));
    assert(!_putenv_s("DFM_TEST_SHELL_ASYNC_MS", "33000"));

    idle_helper h[2] = {0};
    for (unsigned i = 0; i < 2; i++) idle_spawn(&h[i], exe, kinds[i]);
    assert(!_putenv_s("DFM_TEST_SHELL_REF", ""));
    assert(!_putenv_s("DFM_TEST_SHELL_ASYNC_MS", ""));
    assert(!_putenv_s("DFM_TEST_SHELL_MENU", ""));

    /* Finish both QUERY/REPLY handshakes first so startup skew does not shift the two 33-second timers apart. */
    struct { sm_frame f; wchar_t path[12]; } q = {
        {SM_MAGIC, sizeof(sm_frame) + 12 * sizeof(wchar_t), SM_QUERY, 1, 1, 0, 0, 0, 0, 0},
        L"C:\\Windows\0"
    };
    DWORD done;
    for (unsigned i = 0; i < 2; i++)
        assert(WriteFile(h[i].writer, &q, q.f.bytes, &done, NULL) && done == q.f.bytes);
    for (unsigned i = 0; i < 2; i++) idle_reply(h[i].reader);

    /* Send both INVOKE frames back-to-back and check each helper against its own invoke timestamp. */
    sm_frame invoke = {SM_MAGIC, sizeof(sm_frame), SM_INVOKE, 1, 1, 103, 0, 0, 0, 0};
    for (unsigned i = 0; i < 2; i++) {
        assert(WriteFile(h[i].writer, &invoke, sizeof invoke, &done, NULL) && done == sizeof invoke);
        h[i].invoked_at = GetTickCount64();
    }

    /* Check both are still alive before waiting for either to exit. Keep both pipes open throughout. */
    for (unsigned i = 0; i < 2; i++)
        assert(WaitForSingleObject(h[i].process, time_left(h[i].invoked_at + 31000)) == WAIT_TIMEOUT);
    for (unsigned i = 0; i < 2; i++) {
        assert(WaitForSingleObject(h[i].process, time_left(h[i].invoked_at + 37000)) == WAIT_OBJECT_0);
        DWORD code = 1;
        assert(GetExitCodeProcess(h[i].process, &code) && code == 0);
        CloseHandle(h[i].writer);
        CloseHandle(h[i].reader);
        CloseHandle(h[i].process);
        printf("PASS %s reference survives real 30-second idle timeout; helper exits after release\n", kinds[i]);
    }
}
static void lost_ack(const char *log) {
    _putenv_s("DFM_TEST_SHELL_LOG",log);_putenv_s("DFM_TEST_SHELL_MENU","lost-ack");invoke_async();Sleep(300);
    assert(logged(log,"invoke"));
    FILE *f=fopen(log,"rb");assert(f);char text[128]={0};fread(text,1,sizeof text-1,f);fclose(f);
    assert(!strcmp(text,"invoke\n"));puts("PASS lost ACK action runs exactly once and shutdown drains INVOKE");
}
static void inflight_shutdown(const char *log) {
    _putenv_s("DFM_TEST_SHELL_LOG",log);_putenv_s("DFM_TEST_SHELL_MENU","slow-expand");
    uint32_t id=shellmenu_open(NULL,"C:\\Windows",NULL,0,0,(POINT){0,0});sm_result *r=answer();assert(!r->failed);free(r);
    shellmenu_expand(id,1);await_log(log,"expand");
    for(unsigned i=0;i<64;i++)shellmenu_expand(id,2);
    shellmenu_invoke(id,103);shellmenu_shutdown();
    ULONGLONG until=GetTickCount64()+4000;while(!logged(log,"invoke") && GetTickCount64()<until)Sleep(10);
    assert(logged(log,"invoke"));puts("PASS 64-hover burst during outstanding EXPAND preserves INVOKE at shutdown");
}
static void lifetime(void) {
    char tmp[MAX_PATH], log[MAX_PATH];
    assert(GetTempPathA(MAX_PATH,tmp)); snprintf(log,sizeof log,"%sshellmenu-lifetime-%lu.txt",tmp,GetCurrentProcessId());
    _putenv_s("DFM_TEST_SHELL_LOG",log); _putenv_s("DFM_TEST_SHELL_MENU","lifetime");
    uint32_t id=shellmenu_open(NULL,"C:\\Windows",NULL,0,0,(POINT){0,0}); sm_result *r=answer(); assert(!r->failed); free(r);
    shellmenu_invoke(id,103); shellmenu_shutdown();
    ULONGLONG until=GetTickCount64()+4000; bool finished=false;
    do {
        FILE *f=fopen(log,"rb"); if(f) { char text[64]={0}; fread(text,1,sizeof text-1,f); fclose(f); if(strstr(text,"finished"))finished=true; }
        if(!finished)Sleep(10);
    } while(!finished && GetTickCount64()<until);
    assert(finished); puts("PASS detached async invocation keeps both shell references across parent pipe EOF");
}
int main(int argc, char **argv) {
    int rc; if(shellmenu_helper_main(&rc)) return rc;
    SetErrorMode(SEM_NOGPFAULTERRORBOX); _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    shellmenu_test_mode(true);
    if(argc==2 && !strcmp(argv[1],"--lifetime-parent")) { invoke_async();ExitProcess(0); }
    cleaning(); filtering(); protocol();
    char appdata[MAX_PATH], crash[MAX_PATH];assert(GetTempPathA(MAX_PATH,appdata));
    snprintf(crash,sizeof crash,"%sno-crash-%lu",appdata,GetCurrentProcessId());assert(CreateDirectoryA(crash,NULL));_putenv_s("APPDATA",crash);
    strncat(crash,"\\dio-file-manager\\last-crash.txt",sizeof crash-strlen(crash)-1);
    drive_root();
    isolation("fixture",false); isolation("crash",true); isolation("hang",true); lifetime();
    char tmp[MAX_PATH],log[MAX_PATH];assert(GetTempPathA(MAX_PATH,tmp));
    snprintf(log,sizeof log,"%sparent-exit-%lu.txt",tmp,GetCurrentProcessId());parent_exit(log);
    snprintf(log,sizeof log,"%slost-ack-%lu.txt",tmp,GetCurrentProcessId());lost_ack(log);
    snprintf(log,sizeof log,"%sinflight-%lu.txt",tmp,GetCurrentProcessId());inflight_shutdown(log);
    snprintf(log,sizeof log,"%sexpand-burst-%lu.txt",tmp,GetCurrentProcessId());expand_burst(log);
    idle_lifetimes();
    assert(GetFileAttributesA(crash)==INVALID_FILE_ATTRIBUTES);puts("PASS helper crash leaves no last-crash.txt");
    puts("PASS shell menu console checks"); return 0;
}
