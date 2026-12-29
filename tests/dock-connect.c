/* Use build.cmd's Zig flags and libraries, building a console exe instead of a DLL. */
#undef NDEBUG
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static BOOL WINAPI enumerate_windows(WNDENUMPROC,LPARAM);
static HWND WINAPI test_set_parent(HWND,HWND);
static BOOL WINAPI test_cursor(POINT*);
static HWND WINAPI test_hit(POINT);
static HWND WINAPI test_foreground(void);
static LRESULT WINAPI test_send_timeout(HWND,UINT,WPARAM,LPARAM,UINT,UINT,PDWORD_PTR);
#define EnumWindows enumerate_windows
#define SetParent test_set_parent
#define GetCursorPos test_cursor
#define WindowFromPoint test_hit
#define GetForegroundWindow test_foreground
#define SendMessageTimeoutW test_send_timeout
/* Only spawn_chat may create a process here. Real launches use dock-lifetime.c. */
#define CreateProcessW(...) (SetLastError(ERROR_ACCESS_DENIED),FALSE)
#include "../src/chatterino-plus-dock.c"
#undef CreateProcessW
#undef EnumWindows
#undef SetParent
#undef GetCursorPos
#undef WindowFromPoint
#undef GetForegroundWindow
#undef SendMessageTimeoutW
#include <assert.h>
#include <stdio.h>

static char portable_dir[96];
static char *portable_path(void *module,const char *file) {
    assert(!module && !*file);
    return _strdup(portable_dir);
}
static HANDLE close_after_search;
static HWND reject_detach, reject_response, pointer_chat;
static unsigned detach_attempts, focus_attempts;
static HWND WINAPI test_set_parent(HWND window,HWND parent) {
    if(window==reject_detach && parent!=viewport) {
        detach_attempts++;
        SetLastError(ERROR_ACCESS_DENIED);
        return NULL;
    }
    return SetParent(window,parent);
}
static BOOL WINAPI test_cursor(POINT *p) {
    if(pointer_chat) { *p=(POINT){0,0}; return TRUE; }
    return GetCursorPos(p);
}
static HWND WINAPI test_hit(POINT p) {
    return pointer_chat?pointer_chat:WindowFromPoint(p);
}
static LRESULT WINAPI test_send_timeout(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT flags,UINT timeout,PDWORD_PTR result) {
    if(w==reject_response && msg==WM_NULL) {
        SetLastError(ERROR_TIMEOUT);
        return 0;
    }
    return SendMessageTimeoutW(w,msg,wp,lp,flags,timeout,result);
}
static HWND WINAPI test_foreground(void) {
    if(pointer_chat) { focus_attempts++; return NULL; }
    return GetForegroundWindow();
}
static BOOL WINAPI enumerate_windows(WNDENUMPROC callback,LPARAM data) {
    BOOL result=EnumWindows(callback,data);
    if(callback==find_window && close_after_search) {
        HWND w=((struct match*)data)->hwnd;
        assert(w && PostMessageW(w,WM_CLOSE,0,0));
        assert(WaitForSingleObject(close_after_search,1500)==WAIT_OBJECT_0 && !IsWindow(w));
        close_after_search=NULL;
    }
    return result;
}

static const wchar_t klass[]=L"DockTestQWindow";

static HWND spawn_chat(wchar_t *desktop,bool background,PROCESS_INFORMATION *pi) {
    static int sequence;
    wchar_t event[80],command[120];
    swprintf(event,80,L"%ls-%d",desktop,++sequence);
    swprintf(command,120,L"dock-connect %ls%ls",event,background?L" background":L"");
    HANDLE ready=CreateEventW(NULL,TRUE,FALSE,event);
    STARTUPINFOW si={.cb=sizeof(si),.lpDesktop=desktop};
    assert(ready && CreateProcessW(exe_path,command,NULL,NULL,FALSE,0,NULL,NULL,&si,pi));
    assert(WaitForSingleObject(ready,4000)==WAIT_OBJECT_0);
    CloseHandle(ready);
    HWND chat=NULL;
    DWORD pid;
    do {
        chat=FindWindowExW(NULL,chat,klass,NULL);
        assert(chat && GetWindowThreadProcessId(chat,&pid));
    } while(pid!=pi->dwProcessId);
    return chat;
}

static PROCESS_INFORMATION test_owned(const PROCESS_INFORMATION *p) {
    PROCESS_INFORMATION copy=*p;
    HANDLE self=GetCurrentProcess();
    assert(DuplicateHandle(self,p->hProcess,self,&copy.hProcess,0,FALSE,DUPLICATE_SAME_ACCESS));
    assert(DuplicateHandle(self,p->hThread,self,&copy.hThread,0,FALSE,DUPLICATE_SAME_ACCESS));
    return copy;
}
static void pump_until(bool attached, DWORD timeout) {
    ULONGLONG end=GetTickCount64()+timeout;
    while(embedded_valid()!=attached) {
        ULONGLONG now=GetTickCount64();
        if(now>=end) break;
        MsgWaitForMultipleObjectsEx(0,NULL,(DWORD)(end-now),QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        MSG msg;
        while(PeekMessageW(&msg,NULL,0,0,PM_REMOVE)) DispatchMessageW(&msg);
    }
}

int main(int argc,char **argv) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    wchar_t quoted[64];
    assert(ps_literal(quoted,64,L"C:\\Users\\O'Neil\\update-status.txt"));
    assert(!wcscmp(quoted,L"C:\\Users\\O''Neil\\update-status.txt"));
    assert(!ps_literal(quoted,2,L"O'"));
    instance=GetModuleHandleW(NULL);
    if(argc>=2) {
        WNDCLASSW wc={.hInstance=instance,.lpfnWndProc=DefWindowProcW,.lpszClassName=klass};
        assert(RegisterClassW(&wc));
        HWND chat=CreateWindowW(klass,L"",WS_OVERLAPPEDWINDOW,0,0,460,700,NULL,NULL,instance,NULL);
        /* The host may exit on a failed assertion, destroying the embedded HWND. */
    UINT_PTR watchdog=SetTimer(NULL,0,8000,NULL);
    assert(chat && watchdog);
    assert(PostMessageW(chat,WM_TIMER,1,0)); /* Unrelated window timer. */
        HANDLE ready=OpenEventA(EVENT_MODIFY_STATE,FALSE,argv[1]);
        assert(ready && SetEvent(ready));
        CloseHandle(ready);
        MSG msg;
        /* In the exit test the GUI loop outlives the window, as it can in Qt. */
        bool ignore_quit=false;
        while(argc==3 || IsWindow(chat)) {
            int result=GetMessageW(&msg,NULL,0,0);
            if(!result && ignore_quit) { ignore_quit=false; continue; }
        if(result<=0 || (msg.message==WM_TIMER && !msg.hwnd && msg.wParam==watchdog)) break;
            if(msg.message==WM_APP+10) return 7;
            if(msg.message==WM_APP+11) return 0;
            if(msg.message==WM_APP+12) ignore_quit=true;
            if(msg.message==WM_APP+13) {
                wc.lpszClassName=L"TestTrayIconMessageWindow";
                assert(RegisterClassW(&wc));
                assert(CreateWindowW(wc.lpszClassName,L"",WS_POPUP,0,0,0,0,NULL,NULL,instance,NULL));
            }
            DispatchMessageW(&msg);
        }
        return 0;
    }
    /* A separate desktop and executable path keep this test away from the user's chat. */
    wchar_t name[64];
    swprintf(name,64,L"DockConnect%lu",GetCurrentProcessId());
    HDESK desktop=CreateDesktopW(name,NULL,NULL,0,GENERIC_ALL,NULL);
    assert(desktop && SetThreadDesktop(desktop));
    snprintf(portable_dir,sizeof(portable_dir),"./DockTest-%lu",GetCurrentProcessId());
    assert(CreateDirectoryA(portable_dir,NULL));
    get_config_path=portable_path;
    obs_free=free;
    load_config();
    assert(config_file[1]==L':' && update_status_path[1]==L':' && auto_connect);
    auto_connect=false;
    assert(save_config());
    auto_connect=true;
    load_config();
    assert(!auto_connect && DeleteFileW(config_file) && RemoveDirectoryA(portable_dir));
    get_config_path=NULL; obs_free=NULL;
    config_file[0]=update_status_path[0]=0;
    assert(GetModuleFileNameW(NULL,exe_path,PATH_CAP));
    PROCESS_INFORMATION pi;
    HWND chat=spawn_chat(name,false,&pi);
    DWORD pid=pi.dwProcessId;
    /* A hidden main window still belongs to a usable instance, unlike a leftover tooltip. */
    assert(has_chat_window(pid));
    WNDCLASSW wc={.hInstance=instance,.lpfnWndProc=host_proc,.lpszClassName=L"DockTestHost"};
    assert(RegisterClassW(&wc));
    assert(CreateWindowW(wc.lpszClassName,L"",WS_POPUP|WS_VISIBLE,0,0,360,600,NULL,NULL,instance,NULL));
    registered=auto_connect=attempted_start=true;
    /* Model a process created by the dock, without sharing fixture handles. */
    launched=test_owned(&pi);
    wait_until=GetTickCount64()+30000;
    poll();
    assert(timer_interval==900);
    assert(!embedded && !config_file[0] && show_hook);
    assert(KillTimer(host,ID_TIMER));
    timer_interval=0;
    /* No periodic timer: a successful attach must come from the show notification. */
    ULONGLONG start=GetTickCount64();
    assert(ShowWindowAsync(chat,SW_SHOWNOACTIVATE));
    pump_until(true,1800);
    ULONGLONG elapsed=GetTickCount64()-start;
    fprintf(stderr,"Visible window attached in %llu ms\n",elapsed);
    assert(embedded==chat && GetParent(chat)==viewport && !show_hook);
    assert(timer_interval==5000);
    ShowWindow(host,SW_HIDE);
    assert(timer_interval==30000);
    ShowWindow(host,SW_SHOWNOACTIVATE);
    assert(timer_interval==5000);
    assert(has_chat_window(pid));
    wchar_t temp[MAX_PATH],status[128];
    assert(GetTempPathW(MAX_PATH,temp) && GetTempFileNameW(temp,L"c2d",0,config_file));
    save_config();
    assert(GetPrivateProfileIntW(L"Dock",L"AutoConnect",2,config_file)==1);
    HANDLE lock=CreateFileW(config_file,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
    assert(lock!=INVALID_HANDLE_VALUE);
    SendMessageW(host,WM_COMMAND,ID_DETACH,0);
    assert(!auto_connect && !GetParent(chat) && !show_hook);
    assert(!timer_interval);
    assert(IsWindowVisible(status_label) && GetWindowTextW(status_label,status,128));
    assert(wcsstr(status,L"Настройки не сохранены"));
    SendMessageW(host,WM_COMMAND,ID_ATTACH,0);
    assert(GetModuleFileNameW(NULL,exe_path,PATH_CAP));
    /* Detaching relinquishes ownership; an already-running window must stay independent. */
    assert(!embedded && !launched.hProcess && !GetParent(chat) && !compact_mode && IsWindowVisible(status_label));
    assert(GetWindowTextW(status_label,status,128) && wcsstr(status,L"Настройки не сохранены"));
    struct match independent={.hwnd=chat,.pid=pid};
    LONG_PTR style_before=GetWindowLongPtrW(chat,GWL_STYLE);
    assert(!dock_window(&independent) && !GetParent(chat) && GetWindowLongPtrW(chat,GWL_STYLE)==style_before);
    CloseHandle(lock);
    SendMessageW(host,WM_COMMAND,ID_DETACH,0);
    assert(!auto_connect && GetPrivateProfileIntW(L"Dock",L"AutoConnect",2,config_file)==0);
    assert(GetWindowTextW(status_label,status,128) && !wcsstr(status,L"не сохранены"));
    assert(DeleteFileW(config_file));
    config_file[0]=0;
    ShowWindow(host,SW_HIDE);
    ShowWindow(host,SW_SHOWNOACTIVATE);
    NotifyWinEvent(EVENT_OBJECT_SHOW,chat,OBJID_WINDOW,CHILDID_SELF);
    pump_until(true,100);
    assert(!embedded && !GetParent(chat));
    ShowWindow(host,SW_HIDE);
    auto_connect=true;
    poll();
    assert(!embedded);
    ShowWindow(host,SW_SHOWNOACTIVATE);
    poll();
    assert(!embedded && independent_pid==pid && !GetParent(chat) && IsWindowVisible(chat));
    assert(timer_interval==IDLE_INTERVAL);
    assert(GetWindowTextW(status_label,status,128) && wcsstr(status,L"повторного запуска"));
    close_dock();
    assert(!timer_interval);
    assert(!GetParent(chat) && !host && !config_file[0] && !show_hook);
    ShowWindowAsync(chat,SW_HIDE);
    SetWindowLongPtrW(chat,GWL_EXSTYLE,GetWindowLongPtrW(chat,GWL_EXSTYLE)|WS_EX_TOOLWINDOW);
    assert(!has_chat_window(pid));
    PostMessageW(chat,WM_CLOSE,0,0);
    assert(WaitForSingleObject(pi.hProcess,2000)==WAIT_OBJECT_0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    enum { CRASH, SECOND_CRASH, EXIT_DOCKED, TWO_CHATS, EARLY_EXIT, LATE_WINDOW,
           WINDOW_GONE, RECONNECT, DETACH_GONE, SLOW_QUIT, TRAY, EXISTING, DETACHED, CLOSED, VANISHED };
    for(int i=CRASH;i<=VANISHED;i++) {
        chat=spawn_chat(name,i!=VANISHED,&pi);
        pid=pi.dwProcessId;
        assert(CreateWindowW(wc.lpszClassName,L"",WS_POPUP|WS_VISIBLE,0,0,360,600,NULL,NULL,instance,NULL));
        registered=attempted_start=auto_connect=true;
        stopping=obs_exiting=false;
        wait_until=retry_after=0;
        if(i==VANISHED) {
            ShowWindow(chat,SW_SHOWNOACTIVATE);
            close_after_search=pi.hProcess;
            poll();
            assert(!close_after_search && auto_connect && show_hook && timer_interval==900 && !embedded);
            close_dock();
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            continue;
        }
        if(i!=EXISTING) launched=pi;
        PROCESS_INFORMATION other={0};
        HWND second=NULL;
        if(i==TWO_CHATS) {
            second=spawn_chat(name,false,&other);
            assert(SetWindowPos(second,NULL,0,0,800,900,SWP_SHOWWINDOW|SWP_NOACTIVATE));
            poll();
            assert(!embedded && launched.dwProcessId==pid);
        }
        if(i==LATE_WINDOW) {
            wait_until=GetTickCount64()-1;
            poll();
            assert(!wait_until && !embedded && launched.dwProcessId==pid);
        }
        ShowWindow(chat,SW_SHOWNOACTIVATE);
        if(i==EARLY_EXIT) wait_until=GetTickCount64()+30000;
        else if(i!=LATE_WINDOW) {
            poll();
            if(i==EXISTING) {
                assert(!embedded && !GetParent(chat) && IsWindowVisible(chat) && independent_pid==pid);
            } else assert(embedded==chat && embedded_pid==pid);
        }
        HANDLE child=OpenProcess(SYNCHRONIZE,FALSE,pid);
        assert(child);
        if(i==CRASH || i==SECOND_CRASH || i==CLOSED) {
            if(i==CLOSED) restart_after=0;
            assert(PostMessageW(chat,i==CLOSED?WM_APP+11:WM_APP+10,0,0));
            pump_until(false,1500);
            assert(WaitForSingleObject(child,1000)==WAIT_OBJECT_0);
            poll();
            if(i==CLOSED) {
                assert(attempted_start && !restart_after && !retry_after && !launched.hProcess);
                assert(auto_connect && show_hook && timer_interval==30000);
            } else assert(attempted_start==(i==SECOND_CRASH) && restart_after>GetTickCount64());
            close_dock();
        } else {
            if(i>=WINDOW_GONE && i<=TRAY) {
                if(i==SLOW_QUIT) assert(PostMessageW(chat,WM_APP+12,0,0));
                if(i==TRAY) assert(PostMessageW(chat,WM_APP+13,0,0));
                assert(PostMessageW(chat,WM_CLOSE,0,0));
                pump_until(false,1000);
                poll();
                assert(!embedded && WaitForSingleObject(child,0)==WAIT_TIMEOUT);
                assert(timer_interval==30000 && show_hook && has_chat_window(pid)==(i==TRAY));
                if(i!=WINDOW_GONE) {
                    second=spawn_chat(name,false,&other);
                    ShowWindow(second,SW_SHOWNOACTIVATE);
                    if(i==DETACH_GONE) SendMessageW(host,WM_COMMAND,ID_DETACH,0);
                    SendMessageW(host,WM_COMMAND,ID_ATTACH,0);
                    assert(GetModuleFileNameW(NULL,exe_path,PATH_CAP));
                    poll();
                    if(i==TRAY) {
                        assert(!embedded && launched.dwProcessId==pid && IsWindow(second));
                    } else {
                        assert(!embedded && !GetParent(second) && IsWindowVisible(second) && !launched.hProcess);
                        assert(independent_pid==other.dwProcessId);
                        assert(WaitForSingleObject(child,500)==(i==SLOW_QUIT?WAIT_TIMEOUT:WAIT_OBJECT_0));
                    }
                }
            }
            if(i==DETACHED) SendMessageW(host,WM_COMMAND,ID_DETACH,0);
            frontend_event(EVENT_EXIT,NULL);
            if(second) {
                assert(IsWindow(second) && !GetParent(second) && PostMessageW(second,WM_CLOSE,0,0));
                assert(WaitForSingleObject(other.hProcess,1500)==WAIT_OBJECT_0);
                CloseHandle(other.hProcess);
                CloseHandle(other.hThread);
            }
            if(i==TRAY) {
                assert(WaitForSingleObject(child,0)==WAIT_TIMEOUT);
                assert(PostThreadMessageW(pi.dwThreadId,WM_QUIT,0,0));
            }
            if(i==EXISTING || i==DETACHED) {
                assert(IsWindow(chat) && !GetParent(chat) && PostThreadMessageW(pi.dwThreadId,WM_QUIT,0,0));
                if(i==EXISTING) { CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
            }
            assert(WaitForSingleObject(child,1500)==WAIT_OBJECT_0);
        }
        assert(!launched.hProcess && !launched.hThread && !timer_interval);
        CloseHandle(child);
    }
    /* A dock-owned window must not be explicitly destroyed on failed unload detach. */
    chat=spawn_chat(name,false,&pi);
    pid=pi.dwProcessId;
    assert(CreateWindowW(wc.lpszClassName,L"",WS_POPUP|WS_VISIBLE,0,0,360,600,NULL,NULL,instance,NULL));
    registered=attempted_start=auto_connect=true;
    stopping=obs_exiting=false;
    wait_until=retry_after=0;
    launched=test_owned(&pi);
    ShowWindow(chat,SW_SHOWNOACTIVATE);
    poll();
    assert(embedded==chat && owned_chat_pid(pid));
    /* Mock the pointer over the chat and observe calls to focus_chat's foreground check.
     * Returning from Alt+Tab must not focus it, whereas a real button event queues focus. */
    pointer_chat=chat;
    focus_event(activation_hook,EVENT_SYSTEM_FOREGROUND,host,0,0,0,0);
    assert(!focus_attempts);
    SendMessageW(viewport,WM_PARENTNOTIFY,WM_LBUTTONDOWN,0);
    assert(!focus_attempts);
    MSG focus_msg;
    assert(PeekMessageW(&focus_msg,host,WM_APP+2,WM_APP+2,PM_REMOVE));
    DispatchMessageW(&focus_msg);
    assert(focus_attempts==1);
    pointer_chat=NULL;
    reject_detach=chat;
    obs_exiting=false;
    close_dock();
    assert(IsWindow(host) && IsWindow(chat) && embedded==chat && GetParent(chat)==viewport);
    assert(detach_attempts==2);
    reject_detach=NULL;
    reject_response=chat;
    close_dock();
    assert(IsWindow(host) && IsWindow(chat) && embedded==chat && GetParent(chat)==viewport);
    reject_response=NULL;
    close_dock();
    assert(!host && IsWindow(chat) && !GetParent(chat));
    assert(PostMessageW(chat,WM_CLOSE,0,0));
    assert(WaitForSingleObject(pi.hProcess,2000)==WAIT_OBJECT_0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    puts("PASS: owned launch, independent windows, detach, multiple processes, recovery, early exit, idle, reconnect, slow quit, tray, safe shutdown and click focus");
}
