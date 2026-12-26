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
    if(argc==2) {
        WNDCLASSW wc={.hInstance=instance,.lpfnWndProc=DefWindowProcW,.lpszClassName=klass};
        assert(RegisterClassW(&wc));
        HWND chat=CreateWindowW(klass,L"",WS_OVERLAPPEDWINDOW,0,0,460,700,NULL,NULL,instance,NULL);
        /* The host may exit on a failed assertion, destroying the embedded HWND. */
        assert(chat && SetTimer(NULL,0,8000,NULL));
        HANDLE ready=OpenEventA(EVENT_MODIFY_STATE,FALSE,argv[1]);
        assert(ready && SetEvent(ready));
        CloseHandle(ready);
        MSG msg;
        while(IsWindow(chat) && GetMessageW(&msg,NULL,0,0)>0 && msg.message!=WM_TIMER)
            DispatchMessageW(&msg);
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
    assert(!embedded && !config_file[0] && show_hook);
    /* No periodic timer: a successful attach must come from the show notification. */
    ULONGLONG start=GetTickCount64();
    assert(ShowWindowAsync(chat,SW_SHOWNOACTIVATE));
    pump_until(true,1800);
    ULONGLONG elapsed=GetTickCount64()-start;
    fprintf(stderr,"Visible window attached in %llu ms\n",elapsed);
    assert(embedded==chat && GetParent(chat)==viewport && !show_hook);
    assert(has_chat_window(pid));
    SendMessageW(host,WM_COMMAND,ID_DETACH,0);
    assert(!auto_connect && !GetParent(chat) && !show_hook);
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
    puts("PASS: window show, manual detach, dock show without timer, unload");
}
