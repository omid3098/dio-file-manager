/* Only small control records cross the pipes. One writer owns each pixel
 * slot until the UI has uploaded it, even if a newer generation supersedes it. */
#include "preview_helper.h"
#include <shellapi.h>
#include <process.h>
#include <stddef.h>
#include <stdlib.h>

enum { PIPE_BYTES=65536, CONTROL_BYTES=offsetof(preview_request,path), TIMEOUT_MS=8000 };
static uint32_t generation;
static bool force_mute;
static struct {
    HWND hwnd;
    HANDLE job,process,wait,command,reply;
    preview_shared *shared;
    uint32_t item;
    bool playing;
    ULONGLONG deadline;
} client;

void preview_test_mute(void) {
    const char *mute=getenv("DFM_TEST_PREVIEW_MUTE");
    force_mute=mute && !strcmp(mute,"1");
}
static void CALLBACK exited(void *hwnd,BOOLEAN timed_out) {
    (void)timed_out;
    PostMessageW(hwnd,WM_DFM_DECODER,0,0);
}
static void watchdog(bool active) {
    if (active) {
        client.deadline=GetTickCount64()+TIMEOUT_MS;
        SetTimer(client.hwnd,WM_DFM_DECODER,TIMEOUT_MS,NULL);
    } else if (client.deadline) {
        KillTimer(client.hwnd,WM_DFM_DECODER);
        client.deadline=0;
    }
}
void preview_timeout(void) {
    if (client.deadline && GetTickCount64()>=client.deadline) {
        TerminateProcess(client.process,ERROR_TIMEOUT);
        watchdog(false);
    }
}
void helper_stop(void) {
    watchdog(false);
    if (client.wait) UnregisterWaitEx(client.wait,INVALID_HANDLE_VALUE);
    if (client.job) CloseHandle(client.job);
    if (client.process) {
        WaitForSingleObject(client.process,150);
        CloseHandle(client.process);
    }
    if (client.command) CloseHandle(client.command);
    if (client.reply) CloseHandle(client.reply);
    if (client.shared) UnmapViewOfFile(client.shared);
    memset(&client,0,sizeof client);
}
static bool launch(HWND hwnd) {
    SECURITY_ATTRIBUTES sa={sizeof sa,NULL,TRUE};
    STARTUPINFOEXW si={0};
    PROCESS_INFORMATION pi={0};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits={0};
    wchar_t exe[32768],cmd[33000],system[MAX_PATH];
    SIZE_T size=0;
    bool ok=false;
    HANDLE pass[3]={0};
    client.hwnd=hwnd;
    client.job=CreateJobObjectW(NULL,NULL);
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!client.job || !SetInformationJobObject(client.job,JobObjectExtendedLimitInformation,&limits,sizeof limits) ||
        !CreatePipe(&pass[0],&client.command,&sa,PIPE_BYTES) || !CreatePipe(&client.reply,&pass[1],&sa,PIPE_BYTES) ||
        !SetHandleInformation(client.command,HANDLE_FLAG_INHERIT,0) || !SetHandleInformation(client.reply,HANDLE_FLAG_INHERIT,0)) goto done;
    pass[2]=CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(preview_shared),NULL);
    if (!pass[2] || !(client.shared=MapViewOfFile(pass[2],FILE_MAP_WRITE,0,0,sizeof(preview_shared)))) goto done;
    if (!GetModuleFileNameW(NULL,exe,32768) || !GetSystemDirectoryW(system,MAX_PATH)) goto done;
    _snwprintf_s(cmd,33000,_TRUNCATE,L"\"%s\" --preview-helper %llu %llu %llu",exe,
                 (ULONG_PTR)pass[0],(ULONG_PTR)pass[1],(ULONG_PTR)pass[2]);
    si.StartupInfo.cb=sizeof si;
    InitializeProcThreadAttributeList(NULL,1,0,&size);
    si.lpAttributeList=malloc(size);
    if (!si.lpAttributeList || !InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&size)) goto done;
    if (UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,pass,sizeof pass,NULL,NULL) &&
        CreateProcessW(exe,cmd,NULL,NULL,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED|EXTENDED_STARTUPINFO_PRESENT,
                       NULL,system,&si.StartupInfo,&pi)) {
        client.process=pi.hProcess;
        ok=AssignProcessToJobObject(client.job,pi.hProcess) &&
           RegisterWaitForSingleObject(&client.wait,pi.hProcess,exited,hwnd,INFINITE,WT_EXECUTEONLYONCE) &&
           ResumeThread(pi.hThread)!=MAXDWORD;
        if (!ok) TerminateProcess(pi.hProcess,1);
        CloseHandle(pi.hThread);
    }
    DeleteProcThreadAttributeList(si.lpAttributeList);
done:
    for (int i=0;i<3;i++) if (pass[i]) CloseHandle(pass[i]);
    free(si.lpAttributeList);
    if (!ok) helper_stop();
    return ok;
}

bool helper_send(HWND hwnd,preview_kind kind,const char *path,const char *name,preview_control control) {
    if (path && client.process && WaitForSingleObject(client.process,0)!=WAIT_TIMEOUT) helper_stop();
    if (!client.process && (!path || !launch(hwnd))) return false;
    preview_request q={0};
    q.gen=++generation;
    q.kind=kind; q.control=control; q.hwnd=hwnd; q.force_mute=force_mute;
    DWORD size=CONTROL_BYTES,n;
    if (path) {
        client.item=q.gen;
        strcpy_s(q.path,sizeof q.path,path);
        if (kind>=PV_VIDEO) snprintf(q.ext,sizeof q.ext,"%s",fs_ext_of(name));
        size=sizeof q;
    }
    q.item=client.item;
    InterlockedExchange(&client.shared->wanted,q.gen);
    client.playing=kind>=PV_VIDEO && !control.paused && !control.hidden;
    /* Never block the window on a full pipe if the child has hung. */
    if (InterlockedAdd(&client.shared->queued,(LONG)size)>PIPE_BYTES/2 ||
        !WriteFile(client.command,&q,size,&n,NULL) || n!=size) {
        helper_stop();
        return false;
    }
    if (kind!=PV_INFO) watchdog(!control.hidden);
    return true;
}
void helper_consumed(int slot) {
    if (slot>=0 && slot<2) InterlockedExchange(&client.shared->busy[slot],0);
}
int helper_next(preview_reply *r,const void **pixels,preview_tags *tags) {
    DWORD n;
    if (!client.process || WaitForSingleObject(client.process,0)!=WAIT_TIMEOUT) return -1;
    for (;;) {
        if (!PeekNamedPipe(client.reply,NULL,0,NULL,&n,NULL)) return -1;
        if (n<sizeof *r) return 0;
        if (!ReadFile(client.reply,r,sizeof *r,&n,NULL) || n!=sizeof *r) return -1;
        if (r->gen!=generation) { helper_consumed(r->slot); continue; }
        if (r->slot < -1 || r->slot>=2 || (r->slot>=0 &&
            (r->w<=0 || r->w>FRAME_W || r->h<=0 || r->h>FRAME_H || r->src_w<=0 || r->src_h<=0)) ||
            (unsigned)r->error>PV_CRASH) return -1;
        *pixels=r->slot<0?NULL:client.shared->pixels[r->slot];
        if (tags) {
            *tags=client.shared->tags;
            tags->title[255]=tags->artist[255]=tags->album[255]=0;
        }
        watchdog(client.playing && !r->error && !r->ended);
        return 1;
    }
}
void helper_release(bool sync) {
    if (!client.item) return;
    watchdog(false);
    if (!helper_send(client.hwnd,PV_INFO,NULL,NULL,(preview_control){0})) return;
    client.item=0;
    if (sync) {
        ULONGLONG until=GetTickCount64()+150;
        while ((uint32_t)client.shared->released!=generation) {
            if (GetTickCount64()>=until || WaitForSingleObject(client.process,1)!=WAIT_TIMEOUT) {
                helper_stop();
                break;
            }
        }
    }
}

/* Media Foundation can take tens of milliseconds to tear down a decoder.
 * Mute the output first. A stuck engine still dies with the job. */
LONGLONG helper_silence(void) {
    if (!client.playing || !helper_send(client.hwnd,PV_INFO,NULL,NULL,(preview_control){.muted=true})) return 0;
    for (int i=0;i<8 && !client.shared->silenced;i++)
        if (WaitForSingleObject(client.process,1)!=WAIT_TIMEOUT) break;
    return client.shared->silenced;
}

/* Child. A blocking reader coalesces input while a decoder is busy. Media
 * notifications and commands signal the same event. No polling at rest. */
static struct {
    HANDLE in,out,wake;
    preview_shared *shared;
    SRWLOCK lock;
    preview_request latest;
    HWND hwnd;
} child;
static bool read_exact(void *out,DWORD count) {
    DWORD n;
    while (count) {
        if (!ReadFile(child.in,out,count,&n,NULL) || !n) return false;
        count-=n; out=(BYTE *)out+n;
    }
    return true;
}
static unsigned __stdcall listen_commands(void *unused) {
    (void)unused;
    preview_request q={0};
    DWORD parent=0,owner=0;
    if (!GetNamedPipeServerProcessId(child.in,&parent)) ExitProcess(2);
    while (read_exact(&q,CONTROL_BYTES)) {
        DWORD size=CONTROL_BYTES;
        if (q.gen==q.item) {
            if (!read_exact(q.path,sizeof q-CONTROL_BYTES)) break;
            size=sizeof q;
            if (q.path[sizeof q.path-1] || q.ext[sizeof q.ext-1]) break;
        }
        GetWindowThreadProcessId(q.hwnd,&owner);
        if (!q.gen || owner!=parent || (q.kind!=PV_INFO && (q.kind<PV_PDF || q.kind>PV_AUDIO))) break;
        InterlockedAdd(&child.shared->queued,-(LONG)size);
        AcquireSRWLockExclusive(&child.lock);
        child.latest=q;
        ReleaseSRWLockExclusive(&child.lock);
        SetEvent(child.wake);
    }
    ExitProcess(0);
}
bool decoder_command(preview_request *request) {
    AcquireSRWLockShared(&child.lock);
    bool changed=child.latest.gen!=request->gen;
    if (changed) {
        *request=child.latest;
        child.hwnd=request->hwnd;
    }
    ReleaseSRWLockShared(&child.lock);
    return changed;
}
void decoder_reply(preview_reply *r) {
    DWORD n;
    if (!WriteFile(child.out,r,sizeof *r,&n,NULL) || n!=sizeof *r) ExitProcess(1);
    PostMessageW(child.hwnd,WM_DFM_DECODER,0,0);
}
bool preview_helper_main(int *result) {
    int argc;
    wchar_t **argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    bool match=argv && argc>1 && !wcscmp(argv[1],L"--preview-helper");
    if (!match) { LocalFree(argv); return false; }
    SetErrorMode(SEM_NOGPFAULTERRORBOX|SEM_FAILCRITICALERRORS);
    *result=2;
    HANDLE pass[3];
    for (int i=0;i<3;i++) {
        wchar_t *end;
        DWORD flags;
        if (argc!=5) return true;
        pass[i]=(HANDLE)(ULONG_PTR)_wcstoui64(argv[i+2],&end,10);
        if (*end || !GetHandleInformation(pass[i],&flags) || !(flags&HANDLE_FLAG_INHERIT) ||
            (i<2 && GetFileType(pass[i])!=FILE_TYPE_PIPE)) return true;
        SetHandleInformation(pass[i],HANDLE_FLAG_INHERIT,0);
    }
    LocalFree(argv);
    child.in=pass[0]; child.out=pass[1];
    child.shared=MapViewOfFile(pass[2],FILE_MAP_WRITE,0,0,sizeof(preview_shared));
    child.wake=CreateEventW(NULL,FALSE,FALSE,NULL);
    if (child.shared && child.wake) {
        HANDLE thread=(HANDLE)_beginthreadex(NULL,0,listen_commands,NULL,0,NULL);
        if (thread) { CloseHandle(thread); decoder_run(child.shared,child.wake); }
    }
    return true;
}
