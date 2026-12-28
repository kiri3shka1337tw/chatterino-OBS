/* Use build.cmd's Zig flags and libraries, building a console exe instead of a DLL. */
#undef NDEBUG
#include "../src/chatterino-plus-dock.c"
#include <assert.h>
#include <stdio.h>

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
    instance=GetModuleHandleW(NULL);
    const wchar_t *klass=L"DockTestQWindow";
    if(argc>=2) {
        WNDCLASSW wc={.hInstance=instance,.lpfnWndProc=DefWindowProcW,.lpszClassName=klass};
        assert(RegisterClassW(&wc));
        HWND chat=CreateWindowW(klass,L"",WS_OVERLAPPEDWINDOW,0,0,460,700,NULL,NULL,instance,NULL);
        /* The host may exit on a failed assertion, destroying the embedded HWND. */
        assert(chat && SetTimer(NULL,0,8000,NULL));
        HANDLE ready=OpenEventA(EVENT_MODIFY_STATE,FALSE,argv[1]);
        assert(ready && SetEvent(ready));
        CloseHandle(ready);
        MSG msg;
        /* In the exit test the GUI loop outlives the window, as it can in Qt. */
        while((argc==3 || IsWindow(chat)) && GetMessageW(&msg,NULL,0,0)>0 && msg.message!=WM_TIMER) {
            if(msg.message==WM_APP+10) return 7;
            DispatchMessageW(&msg);
        }
        return 0;
    }
    /* A separate desktop and executable path keep this test away from the user's chat. */
    wchar_t name[64],command[96];
    swprintf(name,64,L"DockConnect%lu",GetCurrentProcessId());
    swprintf(command,96,L"dock-connect %ls",name);
    HDESK desktop=CreateDesktopW(name,NULL,NULL,0,GENERIC_ALL,NULL);
    assert(desktop && SetThreadDesktop(desktop));
    HANDLE ready=CreateEventW(NULL,TRUE,FALSE,name);
    assert(ready);
    assert(GetModuleFileNameW(NULL,exe_path,PATH_CAP));
    STARTUPINFOW si={.cb=sizeof(si),.lpDesktop=name};
    PROCESS_INFORMATION pi;
    assert(CreateProcessW(exe_path,command,NULL,NULL,FALSE,0,NULL,NULL,&si,&pi));
    assert(WaitForSingleObject(ready,4000)==WAIT_OBJECT_0);
    CloseHandle(ready);
    HWND chat=FindWindowW(klass,NULL);
    DWORD pid;
    assert(chat && GetWindowThreadProcessId(chat,&pid) && pid==pi.dwProcessId);
    /* A hidden main window still belongs to a usable instance, unlike a leftover tooltip. */
    assert(has_chat_window(pid));
    assert(executable_running(&wait_until) && !wait_until);
    WNDCLASSW wc={.hInstance=instance,.lpfnWndProc=host_proc,.lpszClassName=L"DockTestHost"};
    assert(RegisterClassW(&wc));
    assert(CreateWindowW(wc.lpszClassName,L"",WS_POPUP|WS_VISIBLE,0,0,360,600,NULL,NULL,instance,NULL));
    registered=attempted_start=auto_connect=true;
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
    assert(timer_interval==15000);
    ShowWindow(host,SW_SHOWNOACTIVATE);
    assert(timer_interval==5000);
    assert(has_chat_window(pid));
    SendMessageW(host,WM_COMMAND,ID_DETACH,0);
    assert(!auto_connect && !GetParent(chat) && !show_hook);
    assert(!timer_interval);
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
    pump_until(true,600);
    assert(embedded==chat && GetParent(chat)==viewport);
    close_dock();
    assert(!timer_interval);
    assert(!GetParent(chat) && !host && !config_file[0] && !show_hook);
    ShowWindowAsync(chat,SW_HIDE);
    SetWindowLongPtrW(chat,GWL_EXSTYLE,GetWindowLongPtrW(chat,GWL_EXSTYLE)|WS_EX_TOOLWINDOW);
    assert(!has_chat_window(pid));
    /* A windowless helper gets one short grace period, even if it stays alive. */
    assert(executable_running(&wait_until));
    assert(wait_until>GetTickCount64() && wait_until<=GetTickCount64()+900);
    wait_until=GetTickCount64(); /* Simulate poll() reaching the deadline. */
    assert(!executable_running(&wait_until));
    PostMessageW(chat,WM_CLOSE,0,0);
    assert(WaitForSingleObject(pi.hProcess,2000)==WAIT_OBJECT_0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    for(int i=0;i<3;i++) {
        ready=CreateEventW(NULL,TRUE,FALSE,name);
        swprintf(command,96,L"dock-connect %ls background",name);
        assert(ready && CreateProcessW(exe_path,command,NULL,NULL,FALSE,0,NULL,NULL,&si,&pi));
        assert(WaitForSingleObject(ready,4000)==WAIT_OBJECT_0);
        CloseHandle(ready);
        chat=FindWindowW(klass,NULL);
        assert(chat && GetWindowThreadProcessId(chat,&pid) && pid==pi.dwProcessId);
        assert(CreateWindowW(wc.lpszClassName,L"",WS_POPUP|WS_VISIBLE,0,0,360,600,NULL,NULL,instance,NULL));
        registered=attempted_start=auto_connect=true;
        stopping=false;
        launched=pi;
        struct match m={.hwnd=chat,.pid=pid};
        assert(dock_window(&m));
        HANDLE child=OpenProcess(SYNCHRONIZE,FALSE,pid);
        assert(child);
        if(i<2) {
            assert(PostMessageW(chat,WM_APP+10,0,0));
            pump_until(false,1500);
            assert(WaitForSingleObject(child,1000)==WAIT_OBJECT_0);
            poll();
            assert(attempted_start==(i==1) && restart_after>GetTickCount64());
            close_dock();
        } else {
            frontend_event(EVENT_EXIT,NULL);
            assert(WaitForSingleObject(child,1500)==WAIT_OBJECT_0);
        }
        assert(!launched.hProcess && !launched.hThread && !timer_interval);
        CloseHandle(child);
    }
    puts("PASS: window show, manual detach, dock show without timer, unload");
}
