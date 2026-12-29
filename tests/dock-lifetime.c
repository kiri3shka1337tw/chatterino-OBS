/* Separate chat, host and driver processes on a private Windows desktop.
 * The deny scenario injects only the persistent SetParent error. The HWNDs,
 * real hung GUI thread, host process exit and visibility checks are native. */
#undef NDEBUG
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdarg.h>
static HWND WINAPI test_set_parent(HWND,HWND);
#define SetParent test_set_parent
#include "../src/chatterino-plus-dock.c"
#undef SetParent

static HWND denied_window;
static unsigned denied_calls;
static HANDLE hang_entered,hang_release;
static const wchar_t chat_class[]=L"DockLifetimeQWindow";
static const wchar_t host_class[]=L"DockLifetimeHost";
static void lifetime_log(int level,const char *fmt,...) {
    (void)level; va_list ap; va_start(ap,fmt); vfprintf(stderr,fmt,ap); va_end(ap); fputc('\n',stderr);
}
#define MSG_HANG (WM_APP+28)

static HWND WINAPI test_set_parent(HWND w,HWND parent) {
    if(w==denied_window && parent!=viewport) {
        denied_calls++;
        SetLastError(ERROR_ACCESS_DENIED);
        return NULL;
    }
    return SetParent(w,parent);
}
static LRESULT CALLBACK chat_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==MSG_HANG) {
        assert(SetEvent(hang_entered));
        /* This is an actually blocked GUI thread, not a responsive() mock. */
        assert(WaitForSingleObject(hang_release,20000)==WAIT_OBJECT_0);
        return 0;
    }
    if(msg==WM_CLOSE) {
        fprintf(stderr,"fixture pid=%lu received WM_CLOSE\n",GetCurrentProcessId());
        DestroyWindow(w); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
static int chat_child(wchar_t **args) {
    HANDLE ready=OpenEventW(EVENT_MODIFY_STATE,FALSE,args[2]);
    hang_entered=OpenEventW(EVENT_MODIFY_STATE,FALSE,args[3]);
    hang_release=OpenEventW(SYNCHRONIZE,FALSE,args[4]);
    assert(ready && hang_entered && hang_release);
    WNDCLASSW wc={.hInstance=instance,.lpfnWndProc=chat_proc,.lpszClassName=chat_class};
    assert(RegisterClassW(&wc));
    HWND chat=CreateWindowW(chat_class,L"Chatterino lifetime fixture",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
        20,20,450,640,NULL,NULL,instance,NULL);
    assert(chat && IsWindowVisible(chat));
    assert(SetEvent(ready));
    CloseHandle(ready);
    UINT_PTR watchdog=SetTimer(NULL,0,35000,NULL);
    assert(watchdog);
    MSG msg;
    /* Losing a window must not automatically exit this fixture process. */
    while(GetMessageW(&msg,NULL,0,0)>0) {
        if(msg.message==WM_TIMER && !msg.hwnd && msg.wParam==watchdog) break;
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    CloseHandle(hang_entered); CloseHandle(hang_release);
    return 0;
}
static int host_child(wchar_t **args) {
    HWND chat=(HWND)(uintptr_t)wcstoull(args[2],NULL,16);
    HANDLE ready=OpenEventW(EVENT_MODIFY_STATE,FALSE,args[3]);
    HANDLE leave=OpenEventW(SYNCHRONIZE,FALSE,args[4]);
    assert(chat && IsWindow(chat) && ready && leave);
    if(!wcscmp(args[5],L"deny")) denied_window=chat;
    assert(GetModuleFileNameW(NULL,exe_path,PATH_CAP));
    WNDCLASSW wc={.hInstance=instance,.lpfnWndProc=host_proc,.lpszClassName=host_class};
    assert(RegisterClassW(&wc));
    assert(CreateWindowW(host_class,L"OBS lifetime fixture",WS_POPUP|WS_VISIBLE,
        100,100,360,600,NULL,NULL,instance,NULL));
    assert(host);
    registered=auto_connect=attempted_start=true;
    /* Discover a real already-running external chat, not a launched.hProcess. */
    poll();
    fprintf(stderr,"host initial: embedded=%d parent=%p\n",embedded==chat,(void*)GetParent(chat));
    assert(SetEvent(ready));
    CloseHandle(ready);
    assert(WaitForSingleObject(leave,15000)==WAIT_OBJECT_0);
    CloseHandle(leave);
    /* Same normal-exit callback and unload used by OBS. Do not repair HWND
     * from the driver after this point until we observe the final state. */
    frontend_event(EVENT_EXIT,NULL);
    obs_module_unload();
    fprintf(stderr,"host exit: SetParent denied calls=%u\n",denied_calls);
    return 0; /* The OS really tears down this process and its windows. */
}
static bool spawn(const wchar_t *desktop,wchar_t *cmd,PROCESS_INFORMATION *pi) {
    wchar_t path[PATH_CAP];
    if(!GetModuleFileNameW(NULL,path,PATH_CAP)) return false;
    STARTUPINFOW si={.cb=sizeof(si),.lpDesktop=(wchar_t*)desktop};
    return CreateProcessW(path,cmd,NULL,NULL,FALSE,0,NULL,NULL,&si,pi)!=0;
}
static HWND find_fixture(DWORD pid) {
    HWND w=NULL;
    while((w=FindWindowExW(NULL,w,chat_class,NULL))!=NULL) {
        DWORD actual=0; GetWindowThreadProcessId(w,&actual);
        if(actual==pid) return w;
    }
    return NULL;
}
static bool run_case(const wchar_t *desktop,const wchar_t *mode) {
    wchar_t chat_ready[128],hang_hit[128],hang_go[128],host_ready[128],host_go[128],cmd[768];
    swprintf(chat_ready,128,L"Local\\DockLifetime-%lu-%ls-chat",GetCurrentProcessId(),mode);
    swprintf(hang_hit,128,L"Local\\DockLifetime-%lu-%ls-hung",GetCurrentProcessId(),mode);
    swprintf(hang_go,128,L"Local\\DockLifetime-%lu-%ls-unhang",GetCurrentProcessId(),mode);
    swprintf(host_ready,128,L"Local\\DockLifetime-%lu-%ls-host",GetCurrentProcessId(),mode);
    swprintf(host_go,128,L"Local\\DockLifetime-%lu-%ls-exit",GetCurrentProcessId(),mode);
    HANDLE cr=CreateEventW(NULL,TRUE,FALSE,chat_ready),hh=CreateEventW(NULL,TRUE,FALSE,hang_hit),
           hg=CreateEventW(NULL,TRUE,FALSE,hang_go),hr=CreateEventW(NULL,TRUE,FALSE,host_ready),
           he=CreateEventW(NULL,TRUE,FALSE,host_go);
    assert(cr&&hh&&hg&&hr&&he);
    PROCESS_INFORMATION cp={0},hp={0};
    swprintf(cmd,768,L"dock-lifetime chat %ls %ls %ls",chat_ready,hang_hit,hang_go);
    assert(spawn(desktop,cmd,&cp));
    assert(WaitForSingleObject(cr,5000)==WAIT_OBJECT_0);
    HWND chat=find_fixture(cp.dwProcessId);
    assert(chat && IsWindowVisible(chat) && !GetParent(chat));
    swprintf(cmd,768,L"dock-lifetime host %llx %ls %ls %ls",
        (unsigned long long)(uintptr_t)chat,host_ready,host_go,mode);
    assert(spawn(desktop,cmd,&hp));
    assert(WaitForSingleObject(hr,5000)==WAIT_OBJECT_0);
    bool top_before=!GetParent(chat) && !(GetWindowLongPtrW(chat,GWL_STYLE)&WS_CHILD);
    assert(IsWindowVisible(chat));
    if(!wcscmp(mode,L"hung")) {
        assert(PostMessageW(chat,MSG_HANG,0,0));
        assert(WaitForSingleObject(hh,5000)==WAIT_OBJECT_0);
        DWORD_PTR result=0;
        assert(!SendMessageTimeoutW(chat,WM_NULL,0,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,150,&result));
    }
    assert(SetEvent(he));
    DWORD wait=WaitForSingleObject(hp.hProcess,10000);
    DWORD code=0;
    if(wait==WAIT_OBJECT_0) assert(GetExitCodeProcess(hp.hProcess,&code));
    bool host_exited=wait==WAIT_OBJECT_0 && code==0;
    bool alive=WaitForSingleObject(cp.hProcess,0)==WAIT_TIMEOUT;
    bool present=IsWindow(chat)!=0;
    bool visible=present&&IsWindowVisible(chat);
    bool top=present&&!GetParent(chat)&&!(GetWindowLongPtrW(chat,GWL_STYLE)&WS_CHILD);
    fprintf(stderr,"%ls: before_top=%d host_exit=%d chat_alive=%d hwnd=%d visible=%d top_level=%d\n",
        mode,top_before,host_exited,alive,present,visible,top);
    bool safe=host_exited&&alive&&present&&visible&&top&&top_before;
    /* All observations are captured before unblocking the test chat. Cleanup
     * only our own fixture; a destroyed HWND can still leave its thread alive. */
    assert(SetEvent(hg));
    if(!host_exited) WaitForSingleObject(hp.hProcess,5000);
    if(alive) {
        /* Do not rely on the orphaned child HWND to accept WM_CLOSE. */
        PostThreadMessageW(cp.dwThreadId,WM_QUIT,0,0);
        if(WaitForSingleObject(cp.hProcess,5000)!=WAIT_OBJECT_0) {
            fprintf(stderr,"Cleaning up our own unresponsive test chat process.\n");
            assert(TerminateProcess(cp.hProcess,99));
            assert(WaitForSingleObject(cp.hProcess,5000)==WAIT_OBJECT_0);
        }
    }
    CloseHandle(cp.hThread); CloseHandle(cp.hProcess); CloseHandle(hp.hThread); CloseHandle(hp.hProcess);
    CloseHandle(cr); CloseHandle(hh); CloseHandle(hg); CloseHandle(hr); CloseHandle(he);
    return safe;
}
/* Exercise the real plugin CreateProcessW path with a private executable copy
 * named chatterino.exe. The fixture never creates a window on the user desktop. */
static int owned_fixture(void) {
    wchar_t desktop_name[64];
    DWORD n=GetEnvironmentVariableW(L"DOCK_LIFETIME_DESKTOP",desktop_name,64);
    assert(n && n<64);
    HDESK desktop=OpenDesktopW(desktop_name,0,FALSE,GENERIC_ALL);
    assert(desktop && SetThreadDesktop(desktop));
    wchar_t gate_name[128];
    n=GetEnvironmentVariableW(L"DOCK_LIFETIME_HANDOFF",gate_name,128);
    if(n && n<128) {
        /* A launcher that delegates to an existing instance has no chat HWND. */
        fprintf(stderr,"fixture pid=%lu launcher mode\n",GetCurrentProcessId());
        HANDLE gate=OpenEventW(SYNCHRONIZE,FALSE,gate_name);
        assert(gate && WaitForSingleObject(gate,12000)==WAIT_OBJECT_0);
        CloseHandle(gate); return 0;
    }
    WNDCLASSW wc={.hInstance=instance,.lpfnWndProc=chat_proc,.lpszClassName=chat_class};
    assert(RegisterClassW(&wc));
    HWND main_window=CreateWindowW(chat_class,L"Owned Chatterino fixture main",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
        20,20,450,640,NULL,NULL,instance,NULL);
    assert(main_window);
    fprintf(stderr,"fixture pid=%lu main_hwnd=%p\n",GetCurrentProcessId(),(void*)main_window);
    assert(CreateWindowW(chat_class,L"Owned Chatterino fixture small",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
        220,50,250,260,NULL,NULL,instance,NULL));
    UINT_PTR watchdog=SetTimer(NULL,0,18000,NULL);
    assert(watchdog);
    /* IME windows can deliver their own timers while the chat is starting. */
    assert(PostMessageW(main_window,WM_TIMER,1,0));
    MSG msg;
    while(GetMessageW(&msg,NULL,0,0)>0) {
        if(msg.message==WM_TIMER && !msg.hwnd && msg.wParam==watchdog) {
            fprintf(stderr,"fixture pid=%lu timer exit\n",GetCurrentProcessId());
            break;
        }
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    fprintf(stderr,"fixture pid=%lu exited loop\n",GetCurrentProcessId());
    return 0;
}
static void new_test_host(void) {
    WNDCLASSW wc={.hInstance=instance,.lpfnWndProc=host_proc,.lpszClassName=host_class};
    assert(RegisterClassW(&wc));
    assert(CreateWindowW(host_class,L"Owned launch fixture",WS_POPUP|WS_VISIBLE,
        100,100,360,600,NULL,NULL,instance,NULL));
    registered=auto_connect=true;
    obs_log=lifetime_log;
    attempted_start=stopping=obs_exiting=false;
    wait_until=retry_after=restart_after=0;
}
static HWND start_external_fixture(const wchar_t *path,const wchar_t *desktop,PROCESS_INFORMATION *pi) {
    wchar_t cmd[PATH_CAP];
    assert(swprintf(cmd,PATH_CAP,L"\"%ls\"",path)>0);
    STARTUPINFOW si={.cb=sizeof(si),.lpDesktop=(wchar_t*)desktop};
    assert(CreateProcessW(path,cmd,NULL,NULL,FALSE,0,NULL,NULL,&si,pi));
    ULONGLONG deadline=GetTickCount64()+5000;
    HWND w=NULL;
    while(GetTickCount64()<deadline) {
        w=find_fixture(pi->dwProcessId);
        if(w && IsWindowVisible(w) && !GetParent(w)) break;
        Sleep(20);
    }
    assert(w && IsWindowVisible(w) && !GetParent(w));
    return w;
}
static void close_external_fixture(HWND w,PROCESS_INFORMATION *pi) {
    assert(PostMessageW(w,WM_CLOSE,0,0));
    if(WaitForSingleObject(pi->hProcess,5000)!=WAIT_OBJECT_0) {
        /* This handle can only refer to the private fixture we just spawned. */
        TerminateProcess(pi->hProcess,99);
        assert(WaitForSingleObject(pi->hProcess,5000)==WAIT_OBJECT_0);
    }
    CloseHandle(pi->hThread); CloseHandle(pi->hProcess);
}
static HANDLE own_process_handle(void) {
    HANDLE process=NULL,self=GetCurrentProcess();
    assert(launched.hProcess && owned_chat_pid(launched.dwProcessId));
    assert(DuplicateHandle(self,launched.hProcess,self,&process,0,FALSE,DUPLICATE_SAME_ACCESS));
    return process;
}
static void pump_owned_window(void) {
    ULONGLONG deadline=GetTickCount64()+6000;
    while(!embedded_valid() && GetTickCount64()<deadline) {
        MsgWaitForMultipleObjectsEx(0,NULL,200,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        MSG msg;
        while(GetTickCount64()<deadline && !embedded_valid() && PeekMessageW(&msg,NULL,0,0,PM_REMOVE))
            DispatchMessageW(&msg);
        if(!embedded_valid() && GetTickCount64()<deadline) poll();
    }
}
static bool run_owned(const wchar_t *desktop_name) {
    wchar_t tmp[MAX_PATH],dir[MAX_PATH],copy[MAX_PATH],self[PATH_CAP];
    assert(GetTempPathW(MAX_PATH,tmp));
    assert(swprintf(dir,MAX_PATH,L"%lsDockLifetime-%lu-%llu",tmp,GetCurrentProcessId(),
        (unsigned long long)GetTickCount64())>0);
    assert(CreateDirectoryW(dir,NULL));
    assert(swprintf(copy,MAX_PATH,L"%ls\\chatterino.exe",dir)>0);
    assert(GetModuleFileNameW(NULL,self,PATH_CAP));
    assert(CopyFileW(self,copy,TRUE));
    assert(SetEnvironmentVariableW(L"DOCK_LIFETIME_DESKTOP",desktop_name));
    wcscpy(exe_path,copy);
    /* A visible external chat must not prevent a second, dock-owned launch. */
    PROCESS_INFORMATION ext;
    HWND external=start_external_fixture(copy,desktop_name,&ext);
    LONG_PTR external_style=GetWindowLongPtrW(external,GWL_STYLE);
    new_test_host();
    poll();
    if(!launched.hProcess) {
        close_external_fixture(external,&ext);
        fprintf(stderr,"FAIL: external window blocked automatic launch\n");
        return false;
    }
    DWORD launched_pid=launched.dwProcessId;
    assert(launched_pid!=ext.dwProcessId);
    SendMessageW(host,WM_COMMAND,ID_ATTACH,0);
    assert(launched.dwProcessId==launched_pid && IsWindowVisible(external) && !GetParent(external));
    HANDLE process=own_process_handle();
    pump_owned_window();
    bool attached=embedded_valid() && embedded_pid==launched.dwProcessId && GetParent(embedded)==viewport;
    wchar_t title[128]={0};
    if(attached) GetWindowTextW(embedded,title,128);
    bool largest=attached && wcsstr(title,L"main")!=NULL;
    frontend_event(EVENT_EXIT,NULL);
    obs_module_unload();
    assert(UnregisterClassW(host_class,instance));
    bool exited=WaitForSingleObject(process,5000)==WAIT_OBJECT_0;
    assert(WaitForSingleObject(ext.hProcess,0)==WAIT_TIMEOUT && IsWindowVisible(external));
    assert(!GetParent(external) && GetWindowLongPtrW(external,GWL_STYLE)==external_style);
    close_external_fixture(external,&ext);
    if(!exited) {
        TerminateProcess(process,99);
        assert(WaitForSingleObject(process,5000)==WAIT_OBJECT_0);
    }
    CloseHandle(process);

    /* A real launch can hand off to another process between discovery and the
     * first window. Simulate that race with a launcher that actually exits. */
    wchar_t gate_name[128];
    swprintf(gate_name,128,L"Local\\DockLifetime-%lu-handoff",GetCurrentProcessId());
    HANDLE gate=CreateEventW(NULL,TRUE,FALSE,gate_name);
    assert(gate && SetEnvironmentVariableW(L"DOCK_LIFETIME_HANDOFF",gate_name));
    new_test_host();
    poll();
    HANDLE launcher=own_process_handle();
    DWORD old_pid=launched.dwProcessId;
    assert(SetEnvironmentVariableW(L"DOCK_LIFETIME_HANDOFF",NULL));
    external=start_external_fixture(copy,desktop_name,&ext);
    assert(!owned_chat_pid(ext.dwProcessId));
    /* A mismatched numeric PID alone cannot turn a foreign process into ours. */
    launched.dwProcessId=ext.dwProcessId;
    assert(!owned_chat_pid(ext.dwProcessId));
    launched.dwProcessId=old_pid;
    assert(SetEvent(gate));
    assert(WaitForSingleObject(launcher,5000)==WAIT_OBJECT_0);
    assert(!owned_chat_pid(old_pid)); /* Dead process handle never proves ownership. */
    poll();
    bool handoff=!launched.hProcess && !embedded && independent_pid==ext.dwProcessId &&
        IsWindowVisible(external) && !GetParent(external);
    frontend_event(EVENT_EXIT,NULL);
    obs_module_unload();
    assert(UnregisterClassW(host_class,instance));
    handoff=handoff && WaitForSingleObject(ext.hProcess,0)==WAIT_TIMEOUT &&
        IsWindowVisible(external) && !GetParent(external);
    CloseHandle(launcher); CloseHandle(gate);
    close_external_fixture(external,&ext);

    assert(SetEnvironmentVariableW(L"DOCK_LIFETIME_DESKTOP",NULL));
    assert(DeleteFileW(copy));
    assert(RemoveDirectoryW(dir));
    fprintf(stderr,"owned: real CreateProcess dock=%d largest_window=%d normal_exit=%d single_instance_handoff=%d\n",
        attached,largest,exited,handoff);
    return attached&&largest&&exited&&handoff;
}
static bool run_automatic(const wchar_t *desktop_name) {
    wchar_t tmp[MAX_PATH],dir[MAX_PATH],copy[MAX_PATH],self[PATH_CAP];
    assert(GetTempPathW(MAX_PATH,tmp));
    assert(swprintf(dir,MAX_PATH,L"%lsDockLifetime-%lu-%llu",tmp,GetCurrentProcessId(),
        (unsigned long long)GetTickCount64())>0);
    assert(CreateDirectoryW(dir,NULL));
    assert(swprintf(copy,MAX_PATH,L"%ls\\chatterino.exe",dir)>0);
    assert(GetModuleFileNameW(NULL,self,PATH_CAP));
    assert(CopyFileW(self,copy,TRUE));
    assert(SetEnvironmentVariableW(L"DOCK_LIFETIME_DESKTOP",desktop_name));
    wcscpy(exe_path,copy);
    /* Normal automatic launch (no Connect click), followed by an explicit
     * manual detach. Ownership must not be reacquired just from the PID. */
    new_test_host();
    poll();
    HANDLE automatic=own_process_handle();
    pump_owned_window();
    bool auto_attached=embedded_valid() && owned_chat_pid(embedded_pid);
    HWND detached=embedded;
    if(!auto_attached) {
        DWORD pid=GetProcessId(automatic),code=0;
        GetExitCodeProcess(automatic,&code);
        HWND found=find_fixture(pid);
        struct match m={0}; EnumWindows(find_window,(LPARAM)&m);
        RECT bounds={0}; bool fits=chat_bounds(&bounds);
        wchar_t label[256]={0}; GetWindowTextW(status_label,label,256);
        fprintf(stderr,"auto failure: pid=%lu active=%lu launched=%lu found=%p match=%p fit=%d viewport=%ldx%ld awake=%d retry=%llu status=%ls\n",
            pid,code,launched.dwProcessId,(void*)found,(void*)m.hwnd,fits,bounds.right,bounds.bottom,dock_awake(),(unsigned long long)retry_after,label);
        frontend_event(EVENT_EXIT,NULL); obs_module_unload();
        if(WaitForSingleObject(automatic,5000)!=WAIT_OBJECT_0) {
            TerminateProcess(automatic,99); WaitForSingleObject(automatic,5000);
        }
        CloseHandle(automatic);
        DeleteFileW(copy); RemoveDirectoryW(dir);
        return false;
    }
    SendMessageW(host,WM_COMMAND,ID_DETACH,0);
    bool detached_safe=!launched.hProcess && !embedded && IsWindowVisible(detached) && !GetParent(detached);
    SendMessageW(host,WM_COMMAND,ID_ATTACH,0);
    HANDLE replacement=own_process_handle();
    pump_owned_window();
    detached_safe=detached_safe && embedded_valid() && embedded!=detached &&
        embedded_pid==GetProcessId(replacement) && embedded_pid!=GetProcessId(automatic) &&
        IsWindowVisible(detached) && !GetParent(detached);
    frontend_event(EVENT_EXIT,NULL);
    obs_module_unload();
    assert(WaitForSingleObject(replacement,5000)==WAIT_OBJECT_0);
    CloseHandle(replacement);
    assert(UnregisterClassW(host_class,instance));
    detached_safe=detached_safe && WaitForSingleObject(automatic,0)==WAIT_TIMEOUT &&
        IsWindowVisible(detached) && !GetParent(detached);
    if(IsWindow(detached)) PostMessageW(detached,WM_CLOSE,0,0);
    if(WaitForSingleObject(automatic,5000)!=WAIT_OBJECT_0) {
        TerminateProcess(automatic,99);
        assert(WaitForSingleObject(automatic,5000)==WAIT_OBJECT_0);
    }
    CloseHandle(automatic);
    assert(SetEnvironmentVariableW(L"DOCK_LIFETIME_DESKTOP",NULL));
    assert(DeleteFileW(copy));
    assert(RemoveDirectoryW(dir));
    fprintf(stderr,"automatic: native dock=%d manual_detach_reconnect_preserves_window=%d\n",auto_attached,detached_safe);
    return auto_attached&&detached_safe;
}

int main(void) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    instance=GetModuleHandleW(NULL);
    int argc=0; wchar_t **args=CommandLineToArgvW(GetCommandLineW(),&argc);
    assert(args);
    wchar_t self[PATH_CAP];
    assert(GetModuleFileNameW(NULL,self,PATH_CAP));
    const wchar_t *base=wcsrchr(self,L'\\');
    if(argc==1 && base && !_wcsicmp(base+1,L"chatterino.exe")) {
        LocalFree(args); return owned_fixture();
    }
    bool automatic_only=argc==2 && !wcscmp(args[1],L"automatic");
    if(argc>1 && !automatic_only) {
        int result;
        if(!wcscmp(args[1],L"chat")) { assert(argc==5); result=chat_child(args); }
        else { assert(argc==6 && !wcscmp(args[1],L"host")); result=host_child(args); }
        LocalFree(args); return result;
    }
    LocalFree(args);
    wchar_t desktop_name[64];
    swprintf(desktop_name,64,L"DockLifetime%lu",GetCurrentProcessId());
    HDESK desktop=CreateDesktopW(desktop_name,NULL,NULL,0,GENERIC_ALL,NULL);
    assert(desktop && SetThreadDesktop(desktop));
    if(automatic_only) return run_automatic(desktop_name)?0:1;
    bool deny=run_case(desktop_name,L"deny");
    bool hung=run_case(desktop_name,L"hung");
    bool owned=run_owned(desktop_name);
    /* A fresh process reproduces a normal OBS start with zeroed DLL globals. */
    wchar_t command[]=L"dock-lifetime automatic";
    PROCESS_INFORMATION ap={0};
    assert(spawn(desktop_name,command,&ap));
    DWORD wait=WaitForSingleObject(ap.hProcess,35000),code=1;
    if(wait==WAIT_OBJECT_0) GetExitCodeProcess(ap.hProcess,&code);
    bool automatic=wait==WAIT_OBJECT_0 && code==0;
    if(wait!=WAIT_OBJECT_0) {
        TerminateProcess(ap.hProcess,99);
        WaitForSingleObject(ap.hProcess,5000);
    }
    CloseHandle(ap.hThread); CloseHandle(ap.hProcess);
    fprintf(stderr,"Lifetime preservation: deny=%s hung=%s owned=%s automatic=%s\n",deny?"PASS":"FAIL",hung?"PASS":"FAIL",owned?"PASS":"FAIL",automatic?"PASS":"FAIL");
    return deny&&hung&&owned&&automatic?0:1;
}
