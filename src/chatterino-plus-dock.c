/*
 * Chatterino+ Dock for OBS Studio 33.0.x (Windows x64).
 * Copyright (C) 2026 kiri3shka1337
 * Author: kiri3shka1337
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Uses the public OBS dock API and Qt's public QWindow::fromWinId and
 * QWidget::createWindowContainer factories. Resolves exact exports at runtime
 * to avoid deploying another Qt runtime. No foreign object layout assumptions.
 */
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdbool.h>
#include <wchar.h>

#define EXPORT __declspec(dllexport)
#define DOCK_VERSION "0.1.24"
#define ID_DOCK "chatterino-plus-dock.v1"
#define ID_ATTACH 101
#define ID_PICK 102
#define ID_DETACH 103
#define ID_TOGGLE 104
#define ID_TITLE 105
#define ID_WINDOW_BUTTONS 106
#define ID_TIMER 1
#define ID_REDRAW 2
#define IDLE_INTERVAL 30000
#define EXTERNAL_MIN_WIDTH 200
#define CHAT_MIN_HEIGHT 150
#define CONTROL_HEIGHT 76
#define PATH_CAP 32768
#define EVENT_EXIT 17
#define EVENT_FINISHED_LOADING 26
#define OBS_33_0_3 ((33u << 24) | 3u)
#define MSG_POLL (WM_APP + 1)
#define MSG_FOCUS (WM_APP + 2)

typedef void (*event_cb)(int,void *);
typedef void *(*get_main_handle_fn)(void);
typedef bool (*add_dock_fn)(const char*,const char*,void*);
typedef void (*remove_dock_fn)(const char*);
typedef void (*callback_fn)(event_cb,void*);
typedef uint32_t (*get_version_fn)(void);
typedef char *(*config_path_fn)(void*,const char*);
typedef void (*free_fn)(void*);
typedef void (*log_fn)(int,const char*,...);
typedef void *(*foreign_window_fn)(uintptr_t);
typedef void *(*container_fn)(void*,void*,int);
typedef uintptr_t (*widget_winid_fn)(void*);
typedef void (*minimum_size_fn)(void*,int,int);
typedef void (*delete_later_fn)(void*);

static HINSTANCE instance;
static void *module_ptr;
static add_dock_fn add_dock;
static remove_dock_fn remove_dock;
static callback_fn add_event, remove_event;
static config_path_fn get_config_path;
static free_fn obs_free;
static log_fn obs_log;
static foreign_window_fn foreign_window;
static container_fn create_container;
static widget_winid_fn widget_winid;
static minimum_size_fn minimum_size;
static delete_later_fn delete_later;
static HWND host, viewport, attach_button, pick_button, detach_button, status_label, toggle_button, embedded;
static HWND title_cover, buttons_cover;
static int title_gap, buttons_width, title_height;
static COLORREF title_color=RGB(14,14,17);
static WNDPROC viewport_proc_original;
static LONG_PTR original_style, original_exstyle;
static HWND original_parent;
static WINDOWPLACEMENT original_placement;
static wchar_t exe_path[PATH_CAP], config_file[PATH_CAP], update_status_path[PATH_CAP];
static DWORD embedded_pid, independent_pid;
static PROCESS_INFORMATION launched, retiring;
static HWINEVENTHOOK show_hook, move_hook, location_hook, activation_hook;
static UINT timer_interval;
static ULONGLONG wait_until;
static ULONGLONG retry_after;
static ULONGLONG restart_after;
static bool auto_connect, registered, stopping, attempted_start, compact_mode, obs_exiting;

static void log_message(const char *s) { if(obs_log) obs_log(300,"[Chatterino+ Dock] %s",s); }
static void set_status(const wchar_t *s) { if(IsWindow(status_label)) SetWindowTextW(status_label,s); }
static void status_error(const wchar_t *s, DWORD code) {
    wchar_t buffer[256]; swprintf(buffer,256,L"%ls (%lu)",s,(unsigned long)code);
    set_status(buffer);
}
static bool chat_name(const wchar_t *name) {
    return !_wcsicmp(name,L"chatterino.exe") || !_wcsicmp(name,L"chatterino+.exe") ||
           !_wcsicmp(name,L"chatterinoplus.exe") || !_wcsicmp(name,L"chatterino-plus.exe");
}
static bool valid_file(const wchar_t *s) {
    if(!s[0] || s[1]!=L':' || s[2]!=L'\\' || !chat_name(wcsrchr(s,L'\\')+1)) return false;
    DWORD a=GetFileAttributesW(s);
    return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY);
}
/* For a running window, only accept the matching installation, even if both exist. */
static bool installed_path(wchar_t *out,const wchar_t *running_path) {
    static const wchar_t *const dirs[]={L"Chatterino+",L"Chatterino by Rish"};
    wchar_t local[MAX_PATH];
    out[0]=0;
    if(FAILED(SHGetFolderPathW(NULL,CSIDL_LOCAL_APPDATA,NULL,SHGFP_TYPE_CURRENT,local))) return false;
    for(size_t i=0;i<sizeof(dirs)/sizeof(dirs[0]);++i) {
        int n=swprintf(out,PATH_CAP,L"%ls\\Programs\\%ls\\chatterino.exe",local,dirs[i]);
        if(n<=0 || n>=PATH_CAP) continue;
        if((!running_path || !_wcsicmp(out,running_path)) && valid_file(out)) return true;
    }
    out[0]=0;
    return false;
}
static bool contains_i(const wchar_t *hay,const wchar_t *needle) {
    size_t n=wcslen(needle);
    for(;*hay;hay++) if(_wcsnicmp(hay,needle,n)==0) return true;
    return false;
}
static bool plus_path(const wchar_t *path) {
    const wchar_t *base=wcsrchr(path,L'\\');
    if(!base || !chat_name(base+1)) return false;
    if(_wcsicmp(base+1,L"chatterino.exe")) return true;
    const wchar_t *dir=base;
    while(dir>path && dir[-1]!=L'\\') --dir;
    return !_wcsicmp(dir,L"Chatterino by Rish\\chatterino.exe") ||
           !_wcsicmp(dir,L"Chatterino+\\chatterino.exe") ||
           !_wcsicmp(dir,L"ChatterinoPlus\\chatterino.exe") ||
           !_wcsicmp(dir,L"Chatterino-Plus\\chatterino.exe") ||
           !_wcsicmp(dir,L"Chatterino Plus\\chatterino.exe");
}
static bool get_process_path(DWORD pid,wchar_t *out) {
    HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!p) return false;
    DWORD count=PATH_CAP; BOOL ok=QueryFullProcessImageNameW(p,0,out,&count);
    CloseHandle(p); return ok!=0;
}
static bool save_config(void) {
    if(!config_file[0] && !get_config_path) return true;
    if(config_file[0] && WritePrivateProfileStringW(L"Dock",L"Executable",exe_path,config_file) &&
       WritePrivateProfileStringW(L"Dock",L"AutoConnect",auto_connect?L"1":L"0",config_file)) return true;
    log_message("Could not save dock settings. Check write access to dock.ini.");
    set_status(L"Настройки не сохранены. Проверьте доступ к dock.ini");
    return false;
}
static void load_config(void) {
    if(!get_config_path || !obs_free) return;
    char *dir=get_config_path(module_ptr,"");
    if(!dir) return;
    wchar_t path[PATH_CAP],wide[PATH_CAP];
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,dir,-1,path,PATH_CAP);
    obs_free(dir);
    if(n<=1) return;
    /* Portable OBS returns a relative path. The shell and INI APIs need an absolute one. */
    DWORD len=GetFullPathNameW(path,PATH_CAP,wide,NULL);
    if(!len || len>=PATH_CAP-32) return;
    int err=SHCreateDirectoryExW(NULL,wide,NULL);
    if(err!=ERROR_SUCCESS && err!=ERROR_ALREADY_EXISTS) return;
    swprintf(config_file,PATH_CAP,L"%ls%lsdock.ini",wide,
      (wide[wcslen(wide)-1]==L'\\')?L"":L"\\");
    swprintf(update_status_path,PATH_CAP,L"%ls%lsupdate-status.txt",wide,
      (wide[wcslen(wide)-1]==L'\\')?L"":L"\\");
    /* Start new INI files in UTF-16LE so paths with Cyrillic survive. */
    HANDLE ini=CreateFileW(config_file,GENERIC_WRITE,FILE_SHARE_READ,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if(ini!=INVALID_HANDLE_VALUE) { WORD bom=0xfeff; DWORD bytes; WriteFile(ini,&bom,sizeof(bom),&bytes,NULL); CloseHandle(ini); }
    GetPrivateProfileStringW(L"Dock",L"Executable",L"",exe_path,PATH_CAP,config_file);
    if(!valid_file(exe_path)) exe_path[0]=0;
    auto_connect=GetPrivateProfileIntW(L"Dock",L"AutoConnect",1,config_file)!=0;
}
struct match { HWND hwnd; DWORD pid; uint64_t area; bool visible; };
static BOOL CALLBACK find_window(HWND w,LPARAM data) {
    struct match *m=(struct match*)data;
    if(GetWindow(w,GW_OWNER) ||
       (GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_TOOLWINDOW)) return TRUE;
    DWORD pid=0; GetWindowThreadProcessId(w,&pid);
    if(!pid || pid==GetCurrentProcessId() || (launched.hProcess && pid!=launched.dwProcessId)) return TRUE;
    bool visible=IsWindowVisible(w)!=0;
    if(!visible && m->visible) return TRUE;
    wchar_t klass[128], title[256];
    if(!GetClassNameW(w,klass,128) || !contains_i(klass,L"QWindow")) return TRUE;
    if(!visible && (!GetWindowTextW(w,title,256) || !contains_i(title,L"Chatterino"))) return TRUE;
    RECT r; if(!GetWindowRect(w,&r)) return TRUE;
    LONG width=r.right-r.left,height=r.bottom-r.top;
    if(IsIconic(w)) {
        WINDOWPLACEMENT p={sizeof(p)};
        if(GetWindowPlacement(w,&p)) { width=p.rcNormalPosition.right-p.rcNormalPosition.left;
          height=p.rcNormalPosition.bottom-p.rcNormalPosition.top; }
    }
    if(width<EXTERNAL_MIN_WIDTH || height<CHAT_MIN_HEIGHT) return TRUE;
    wchar_t path[PATH_CAP]; if(!get_process_path(pid,path)) return TRUE;
    if(exe_path[0] ? _wcsicmp(exe_path,path)!=0 : !plus_path(path)) return TRUE;
    uint64_t area=(uint64_t)width*height;
    if((visible && !m->visible) || area>m->area) {
        m->hwnd=w; m->pid=pid; m->area=area; m->visible=visible;
    }
    return TRUE;
}
static bool embedded_valid(void) {
    DWORD pid=0;
    if(!embedded || !IsWindow(embedded)) return false;
    GetWindowThreadProcessId(embedded,&pid); return pid==embedded_pid;
}
/* A process handle we created proves ownership and stays valid across PID reuse.
 * An existing/previously detached process must keep its independent HWND. */
static bool owned_chat_pid(DWORD pid) {
    return pid && launched.hProcess && launched.dwProcessId==pid &&
        GetProcessId(launched.hProcess)==pid && WaitForSingleObject(launched.hProcess,0)==WAIT_TIMEOUT;
}
static void independent_chat(DWORD pid) {
    if(pid!=independent_pid) {
        log_message("No dock-owned window. Existing chat left independent.");
        independent_pid=pid;
    }
    attempted_start=true;
    wait_until=retry_after=0;
    set_status(L"В доке нет чата. Нажмите «Подключить» для повторного запуска.");
}
static bool dock_awake(void) {
    return IsWindowVisible(host) && !IsIconic(GetAncestor(host,GA_ROOT));
}
static void update_timer(void) {
    UINT ms=0;
    if(registered && !stopping && auto_connect && IsWindow(host)) {
        if(!dock_awake()) ms=IDLE_INTERVAL;
        else if(embedded_valid()) ms=5000;
        else if(show_hook && attempted_start && !wait_until && !retry_after)
            ms=IDLE_INTERVAL;
        else ms=900;
    }
    if(ms==timer_interval) return;
    if(!ms) KillTimer(host,ID_TIMER);
    else if(!SetTimer(host,ID_TIMER,ms,NULL)) return;
    timer_interval=ms;
}
static void release_process(PROCESS_INFORMATION *p) {
    if(p->hProcess) {
        CloseHandle(p->hThread);
        CloseHandle(p->hProcess);
        *p=(PROCESS_INFORMATION){0};
    }
}
static bool chat_bounds(RECT *r) {
    /* layout() uses a one-pixel placeholder when the dock is collapsed. */
    return GetClientRect(viewport,r) && r->right>1 && r->bottom>=CHAT_MIN_HEIGHT;
}
static bool poll_queued;
static void request_poll(void) {
    if(registered && !stopping && auto_connect && !embedded && !poll_queued && IsWindow(host))
        poll_queued=PostMessageW(host,MSG_POLL,0,0)!=0;
}
static void CALLBACK window_shown(HWINEVENTHOOK hook,DWORD event,HWND w,LONG obj,LONG child_id,DWORD thread,DWORD time) {
    (void)event; (void)thread; (void)time;
    if(hook!=show_hook || !w || obj!=OBJID_WINDOW || child_id!=CHILDID_SELF || poll_queued) return;
    if(w==host || IsChild(w,host)) { request_poll(); return; }
    if(!IsWindowVisible(host) || GetAncestor(w,GA_ROOT)!=w) return;
    /* A show event is only a wake-up. find_window still verifies the executable. */
    wchar_t klass[128];
    if(GetClassNameW(w,klass,128) && contains_i(klass,L"QWindow")) request_poll();
}
static void CALLBACK focus_event(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD);
static void place_title(int w) {
    UINT flags=SWP_NOACTIVATE|SWP_SHOWWINDOW;
    if(title_height && w>title_gap)
        SetWindowPos(title_cover,HWND_TOP,0,0,w-title_gap,title_height,flags);
    else ShowWindow(title_cover,SW_HIDE);
    if(title_height)
        SetWindowPos(buttons_cover,HWND_TOP,w-buttons_width,0,buttons_width,title_height,flags);
    else ShowWindow(buttons_cover,SW_HIDE);
    if(!compact_mode || !embedded_valid()) ShowWindow(toggle_button,SW_HIDE);
    else if(title_height) {
        int size=min(w,min(title_height,buttons_width));
        SetWindowPos(toggle_button,HWND_TOP,w-size,0,size,title_height,flags);
    } else SetWindowPos(toggle_button,HWND_TOP,w>24?(w-24)/3:0,2,min(24,w),22,flags);
}
/* Chatterino+ draws the caption in Qt, but exposes its actual regions to Windows. */
static ULONGLONG probe_deadline;
static int title_hit(POINT origin,int x,int y) {
    DWORD_PTR hit;
    if(GetTickCount64()>=probe_deadline) return HTERROR;
    if(!SendMessageTimeoutW(embedded,WM_NCHITTEST,0,MAKELPARAM(origin.x+x,origin.y+y),
        SMTO_BLOCK|SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT,12,&hit)) return HTERROR;
    return (int)hit;
}
static bool window_button(int hit) {
    return hit==HTMINBUTTON || hit==HTMAXBUTTON || hit==HTCLOSE;
}
static void match_title_color(POINT origin,int x,int height) {
    /* Sample the blank top edge only when the chat itself is visible there. */
    POINT p={origin.x+x,origin.y+2}, cursor;
    if(WindowFromPoint(p)!=embedded || !GetCursorPos(&cursor) ||
       (cursor.y>=origin.y && cursor.y<origin.y+height)) return;
    HDC dc=GetDC(embedded);
    if(!dc) return;
    COLORREF color=GetPixel(dc,x,2);
    ReleaseDC(embedded,dc);
    if(color!=CLR_INVALID) title_color=color;
}
static void refresh_title(bool full) {
    RECT r,v;
    POINT origin={0};
    /* An async resize can leave the chat at its previous width for one frame. */
    if(!embedded_valid() || GetParent(embedded)!=viewport || !IsWindowVisible(embedded) ||
       IsHungAppWindow(embedded) || !chat_bounds(&v) || !GetClientRect(embedded,&r) ||
       !EqualRect(&r,&v) || !ClientToScreen(embedded,&origin)) return;
    int w=r.right, y=MulDiv(14,GetDpiForWindow(embedded),96), x=w-y;
    if(x<y || y<1) return;
    probe_deadline=GetTickCount64()+32;
    int hit=title_hit(origin,x,y);
    if(hit<0) return;
    int gap=0, buttons=0, height=0;
    if(window_button(hit)) {
        /* Reuse the right-aligned controls while their boundaries still match. */
        if(title_height && GetWindow(viewport,GW_CHILD)!=embedded) {
            int left=w-title_gap, right=w-buttons_width;
            if(!full && left==0 && title_hit(origin,y,y)!=HTCAPTION) return;
            if(left>0 && title_hit(origin,left-1,y)==HTCAPTION && title_hit(origin,left,y)==HTCLIENT &&
               title_hit(origin,right-1,y)==HTCLIENT && window_button(title_hit(origin,right,y))) {
                if(!full) return;
                if(window_button(title_hit(origin,x,title_height-1)) &&
                   title_hit(origin,x,title_height)==HTCLIENT) {
                    if(right-left>4) match_title_color(origin,right-3,title_height);
                    return;
                }
            }
        }
        /* Find the bottom of the bar, then the two edges of the usable middle section. */
        int lo=y, hi=min(r.bottom,8*y);
        while(lo<hi) {
            int mid=(lo+hi)/2;
            hit=title_hit(origin,x,mid);
            if(hit<0) return;
            if(window_button(hit)) lo=mid+1; else hi=mid;
        }
        height=lo;
        lo=0; hi=x;
        while(lo<hi) {
            int mid=(lo+hi)/2;
            hit=title_hit(origin,mid,y);
            if(hit<0) return;
            if(window_button(hit)) hi=mid; else lo=mid+1;
        }
        buttons=w-lo;
        bool caption=false;
        hi=lo; lo=0;
        while(lo<hi) {
            int mid=(lo+hi)/2;
            hit=title_hit(origin,mid,y);
            if(hit<0) return;
            if(hit==HTCAPTION) caption=true;
            if(hit==HTCAPTION || hit==HTLEFT) lo=mid+1; else hi=mid;
        }
        gap=caption?w-lo:w;
        /* When only the resize border is left, it hides the first button's edge. */
        if(!caption && lo==w-buttons) buttons=buttons_width>buttons?buttons_width:w;
        if(full && gap-buttons>4) match_title_color(origin,w-buttons-3,height);
    }
    if(gap==title_gap && buttons==buttons_width && height==title_height &&
       GetWindow(viewport,GW_CHILD)!=embedded) return;
    title_gap=gap; buttons_width=buttons; title_height=height;
    place_title(w);
}
static bool queue_chat_redraw(void) {
    if(embedded_valid() && GetParent(embedded)==viewport)
        return SetTimer(host,ID_REDRAW,100,NULL)!=0;
    return false;
}
static bool redraw_chat(void) {
    KillTimer(host,ID_REDRAW);
    RECT v;
    if(!dock_awake() || !embedded_valid() || GetParent(embedded)!=viewport || IsHungAppWindow(embedded)
       || !chat_bounds(&v)) return false;
    refresh_title(true);
    return RedrawWindow(viewport,NULL,NULL,RDW_INVALIDATE|RDW_NOCHILDREN) &&
           RedrawWindow(embedded,NULL,NULL,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_FRAME);
}
static void stop_tracking(void) {
    if(show_hook) UnhookWinEvent(show_hook);
    if(move_hook) UnhookWinEvent(move_hook);
    if(location_hook) UnhookWinEvent(location_hook);
    if(activation_hook) UnhookWinEvent(activation_hook);
    show_hook=move_hook=location_hook=activation_hook=NULL;
    title_gap=buttons_width=title_height=0;
    if(IsWindow(title_cover)) ShowWindow(title_cover,SW_HIDE);
    if(IsWindow(buttons_cover)) ShowWindow(buttons_cover,SW_HIDE);
    if(IsWindow(toggle_button)) ShowWindow(toggle_button,SW_HIDE);
    if(IsWindow(host)) KillTimer(host,ID_REDRAW);
}
static void fit_chat(void) {
    RECT v,outer,client;
    if(!embedded_valid() || GetParent(embedded)!=viewport || !chat_bounds(&v)
       || IsHungAppWindow(embedded) || !GetWindowRect(embedded,&outer)
       || !GetClientRect(embedded,&client)) return;
    MapWindowPoints(NULL,viewport,(POINT*)&outer,2);
    MapWindowPoints(embedded,viewport,(POINT*)&client,2);
    if(!EqualRect(&client,&v)) {
        LONG left=outer.left+v.left-client.left;
        LONG top=outer.top+v.top-client.top;
        LONG right=outer.right+v.right-client.right;
        LONG bottom=outer.bottom+v.bottom-client.bottom;
        /* Don't let the standalone window's tracking minimum override the dock width. */
        SetWindowPos(embedded,NULL,left,top,right-left,bottom-top,
                     SWP_NOZORDER|SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS|SWP_NOSENDCHANGING);
    }
}
static void CALLBACK chat_event(HWINEVENTHOOK hook,DWORD event,HWND w,LONG obj,LONG child_id,DWORD thread,DWORD time) {
    (void)thread; (void)time;
    if(stopping || w!=embedded || !embedded_valid() || GetParent(w)!=viewport || !dock_awake()) return;
    if(hook==move_hook && event==EVENT_SYSTEM_MOVESIZESTART)
        PostMessageW(w,WM_CANCELMODE,0,0);
    else if(hook==location_hook && obj==OBJID_WINDOW && child_id==CHILDID_SELF) {
        fit_chat();
        queue_chat_redraw();
    }
}
static void layout(void) {
    if(!IsWindow(host)) return;
    RECT r; GetClientRect(host,&r);
    bool compact=compact_mode && embedded_valid();
    int w=r.right,h=r.bottom, by=4, top=compact?0:CONTROL_HEIGHT;
    int a=w>=330?96:(w-16)/3; if(a<1)a=1;
    if(!compact) {
        SetWindowTextW(attach_button,embedded_valid()?L"Скрыть":L"Подключить");
        MoveWindow(attach_button,4,by,a,27,TRUE);
        MoveWindow(pick_button,8+a,by,a,27,TRUE);
        MoveWindow(detach_button,12+2*a,by,a,27,TRUE);
        MoveWindow(status_label,5,35,w>10?w-10:1,38,TRUE);
    }
    int show=compact?SW_HIDE:SW_SHOWNOACTIVATE;
    ShowWindow(attach_button,show);
    ShowWindow(pick_button,show);
    ShowWindow(detach_button,show);
    ShowWindow(status_label,show);
    MoveWindow(viewport,0,top,w>0?w:1,h>top?h-top:1,TRUE);
    if(IsWindow(toggle_button)) place_title(w);
    fit_chat();
    queue_chat_redraw();
}
static bool responsive(HWND w);
static bool restore_external(void) {
    HWND w=embedded;
    if(embedded_valid()) {
        /* Detaching is mandatory; cosmetic restoration must never block cleanup.
         * SetParent has no timeout API, so only try after a bounded response probe. */
        bool was_child=IsChild(host,w)!=0;
        if(was_child) {
            DWORD error=0;
            for(int attempt=0;attempt<2 && embedded_valid() && IsChild(host,w);attempt++) {
                if(!responsive(w)) { error=ERROR_TIMEOUT; continue; }
                HWND parent=IsWindow(original_parent)?original_parent:NULL;
                SetLastError(0);
                (void)SetParent(w,parent);
                error=GetLastError();
            }
            if(embedded_valid() && IsChild(host,w)) {
                log_message("Could not safely detach chat; leaving dock intact.");
                status_error(L"Не удалось отсоединить чат",error?error:ERROR_INVALID_WINDOW_HANDLE);
                return false;
            }
        }
        /* If the application moved itself into another container, don't steal it back. */
        if(embedded_valid() && (was_child || GetParent(w)==original_parent || !GetParent(w))) {
            if(responsive(w)) {
                SetLastError(0);
                if(!SetWindowLongPtrW(w,GWL_STYLE,original_style) && GetLastError())
                    log_message("Could not restore chat window style after detach.");
                SetLastError(0);
                if(!SetWindowLongPtrW(w,GWL_EXSTYLE,original_exstyle) && GetLastError())
                    log_message("Could not restore chat extended style after detach.");
                if(!SetWindowPos(w,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED|SWP_ASYNCWINDOWPOS))
                    log_message("Could not restore chat frame after detach.");
                original_placement.flags|=WPF_ASYNCWINDOWPLACEMENT;
                if(!SetWindowPlacement(w,&original_placement))
                    log_message("Could not restore chat placement after detach.");
                ShowWindowAsync(w,original_placement.showCmd==SW_SHOWMINIMIZED?SW_RESTORE:original_placement.showCmd);
            } else log_message("Chat detached; cosmetic restoration skipped because it is not responding.");
        }
    }
    stop_tracking();
    embedded=NULL; embedded_pid=0;
    compact_mode=false;
    return true;
}
static bool responsive(HWND w) {
    DWORD_PTR result;
    return !IsHungAppWindow(w) && SendMessageTimeoutW(w,WM_NULL,0,0,
        SMTO_ABORTIFHUNG|SMTO_BLOCK|SMTO_ERRORONEXIT,100,&result)!=0;
}
static bool dock_window(const struct match *m) {
    HWND w=m->hwnd; if(!IsWindow(w)) return false;
    if(embedded_valid()) return true;
    DWORD pid=0;
    GetWindowThreadProcessId(w,&pid);
    if(pid!=m->pid || !owned_chat_pid(pid)) return false;
    RECT v;
    if(!chat_bounds(&v)) {
        retry_after=GetTickCount64()+900;
        set_status(L"Увеличьте панель для подключения чата");
        return false;
    }
    if(!responsive(w)) {
        retry_after=GetTickCount64()+3000;
        set_status(L"Чат не отвечает. Повтор через 3 с.");
        return false;
    }
    /* Revalidate ownership immediately before changing any window state. */
    DWORD current_pid=0;
    if(!GetWindowThreadProcessId(w,&current_pid) || current_pid!=pid || !owned_chat_pid(pid)) return false;
    original_style=GetWindowLongPtrW(w,GWL_STYLE);
    original_exstyle=GetWindowLongPtrW(w,GWL_EXSTYLE);
    original_parent=GetParent(w);
    original_placement.length=sizeof(original_placement);
    if(!GetWindowPlacement(w,&original_placement)) return false;
    if(IsIconic(w)||IsZoomed(w)) ShowWindowAsync(w,SW_RESTORE);
    SetLastError(0);
    /* Keep WS_BORDER and WS_THICKFRAME so Qt subtracts the same side margins as Chatterino+'s WM_NCCALCSIZE. */
    LONG_PTR style=(original_style & ~(WS_POPUP|WS_DLGFRAME|WS_SYSMENU|WS_MINIMIZEBOX|WS_MAXIMIZEBOX|WS_MINIMIZE|WS_MAXIMIZE)) | WS_CHILD|WS_CLIPSIBLINGS;
    LONG_PTR old=SetWindowLongPtrW(w,GWL_STYLE,style);
    if(!old && GetLastError()) { status_error(L"Не удалось изменить стиль окна",GetLastError()); return false; }
    SetLastError(0);
    HWND previous=SetParent(w,viewport);
    DWORD error=GetLastError();
    if((!previous && error) || GetParent(w)!=viewport) {
        SetWindowLongPtrW(w,GWL_STYLE,original_style);
        SetWindowPos(w,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
        status_error(L"Не удалось встроить окно",error); return false;
    }
    embedded=w; embedded_pid=m->pid;
    stop_tracking();
    move_hook=SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART,EVENT_SYSTEM_MOVESIZESTART,NULL,chat_event,pid,0,WINEVENT_OUTOFCONTEXT);
    location_hook=SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE,EVENT_OBJECT_LOCATIONCHANGE,NULL,chat_event,pid,0,WINEVENT_OUTOFCONTEXT);
    SetWindowLongPtrW(w,GWL_EXSTYLE,original_exstyle & ~(WS_EX_APPWINDOW|WS_EX_TOPMOST|WS_EX_WINDOWEDGE));
    /* Recalculate the frame before fit_chat() sizes the client area. */
    if(!SetWindowPos(w,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|
                     SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED|SWP_ASYNCWINDOWPOS)) {
        DWORD code=GetLastError();
        restore_external();
        status_error(L"Ошибка размера окна чата",code);
        return false;
    }
    ShowWindowAsync(w,SW_SHOW);
    /* Never persist an arbitrary process path discovered by enumeration. */
    if(!exe_path[0]) {
        wchar_t actual[PATH_CAP];
        if(get_process_path(pid,actual)) installed_path(exe_path,actual);
    }
    auto_connect=true; attempted_start=true;
    wait_until=retry_after=0;
    compact_mode=save_config();
    if(compact_mode) set_status(L"Chatterino+ подключён");
    layout();
    refresh_title(true);
    log_message("Attached chat window at dock size.");
    return true;
}
static BOOL CALLBACK check_chat_window(HWND w,LPARAM data) {
    struct match *m=(struct match*)data;
    DWORD pid;
    if(!GetWindowThreadProcessId(w,&pid) || pid!=m->pid) return TRUE;
    wchar_t klass[128];
    if(!GetClassNameW(w,klass,128)) return TRUE;
    if(contains_i(klass,L"TrayIconMessageWindow") ||
       (contains_i(klass,L"QWindow") && !(GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_TOOLWINDOW))) {
        m->hwnd=w;
        return FALSE;
    }
    return TRUE;
}
static BOOL CALLBACK check_chat_tree(HWND w,LPARAM data) {
    if(!check_chat_window(w,data)) return FALSE;
    EnumChildWindows(w,check_chat_window,data);
    return !((struct match*)data)->hwnd;
}
static bool has_chat_window(DWORD pid) {
    /* A hidden Qt window, tray icon or chat docked in another OBS still counts. */
    struct match m={.pid=pid};
    return !EnumWindows(check_chat_tree,(LPARAM)&m);
}
static void quit_windowless(const PROCESS_INFORMATION *p,DWORD timeout) {
    if(WaitForSingleObject(p->hProcess,0)!=WAIT_TIMEOUT ||
       WaitForSingleObject(p->hThread,0)!=WAIT_TIMEOUT || has_chat_window(p->dwProcessId)) return;
    if(!PostThreadMessageW(p->dwThreadId,WM_QUIT,0,0) ||
       (timeout && WaitForSingleObject(p->hProcess,timeout)!=WAIT_OBJECT_0))
        log_message("Chat has not exited yet; no forced termination.");
}
static void retire_windowless_chat(void) {
    if(embedded_valid() || !launched.hProcess) return;
    if(WaitForSingleObject(launched.hProcess,0)==WAIT_OBJECT_0) {
        release_process(&launched);
        return;
    }
    if(wait_until>GetTickCount64() || has_chat_window(launched.dwProcessId)) return;
    /* A delayed quit must not bind the next window search to the old PID. */
    if(retiring.hProcess) {
        if(WaitForSingleObject(retiring.hProcess,0)!=WAIT_OBJECT_0) return;
        release_process(&retiring);
    }
    retiring=launched;
    launched=(PROCESS_INFORMATION){0};
    quit_windowless(&retiring,0);
}
static bool close_embedded_chat(void) {
    stop_tracking();
    if(retiring.hProcess) {
        quit_windowless(&retiring,300);
        release_process(&retiring);
    }
    if(!launched.hProcess) return restore_external();
    HWND w=embedded_valid()?embedded:NULL;
    if(!w) {
        /* A late window can appear even after the startup deadline has expired. */
        WaitForInputIdle(launched.hProcess,500);
        struct match m={0};
        EnumWindows(find_window,(LPARAM)&m);
        w=m.hwnd;
    }
    if(WaitForSingleObject(launched.hProcess,0)==WAIT_TIMEOUT) {
        DWORD pid=0;
        DWORD thread=w?GetWindowThreadProcessId(w,&pid):0;
        if(thread && pid==launched.dwProcessId && (w!=embedded || GetParent(w)==viewport)) {
            DWORD_PTR result;
            /* Allow synchronous replies from the child while it destroys its HWND. */
            if(IsHungAppWindow(w) || !SendMessageTimeoutW(w,WM_CLOSE,0,0,SMTO_ABORTIFHUNG,500,&result))
                log_message("Chat close request timed out.");
        }
        /* Qt may have lost its last window before OBS even started closing. */
        if((!thread || thread==launched.dwThreadId) &&
           WaitForSingleObject(launched.hProcess,w?300:0)==WAIT_TIMEOUT)
            quit_windowless(&launched,300);
    }
    /* A close request may be refused or time out (including close-to-tray).
     * If its HWND survives, detach it before destroying our container. */
    if(!restore_external()) return false;
    release_process(&launched);
    return true;
}
static void start_executable(void) {
    if(launched.hProcess && WaitForSingleObject(launched.hProcess,0)!=WAIT_OBJECT_0) {
        set_status(L"Ожидание окна Chatterino+");
        return;
    }
    release_process(&launched);
    if(!valid_file(exe_path) && !installed_path(exe_path,NULL)) {
        exe_path[0]=0;
        set_status(L"Укажите EXE Chatterino+");
        return;
    }
    wchar_t command[PATH_CAP], working[PATH_CAP];
    if(wcslen(exe_path)+3>=PATH_CAP) { set_status(L"Слишком длинный путь"); return; }
    swprintf(command,PATH_CAP,L"\"%ls\"",exe_path);
    wcscpy(working,exe_path); wchar_t *slash=wcsrchr(working,L'\\'); if(slash)*slash=0;
    STARTUPINFOW si={sizeof(si)}; PROCESS_INFORMATION pi;
    if(CreateProcessW(exe_path,command,NULL,NULL,FALSE,0,NULL,slash?working:NULL,&si,&pi)) {
        launched=pi;
        wait_until=GetTickCount64()+30000; set_status(L"Запускается Chatterino+…");
    } else status_error(L"Не удалось запустить Chatterino+",GetLastError());
}
static void check_chat(void) {
    if(stopping || !auto_connect) return;
    if(retiring.hProcess && WaitForSingleObject(retiring.hProcess,0)==WAIT_OBJECT_0)
        release_process(&retiring);
    if(embedded && !embedded_valid()) {
        stop_tracking();
        embedded=NULL; embedded_pid=0;
        compact_mode=false;
        layout();
        set_status(L"Ожидание окна Chatterino+");
    }
    if(!embedded && launched.hProcess && WaitForSingleObject(launched.hProcess,0)==WAIT_OBJECT_0) {
        DWORD code=0;
        GetExitCodeProcess(launched.hProcess,&code);
        release_process(&launched);
        if(code && GetTickCount64()>=restart_after) {
            attempted_start=false;
            wait_until=0;
            retry_after=GetTickCount64()+1500;
            restart_after=GetTickCount64()+60000;
            set_status(L"Чат завершился с ошибкой. Перезапуск…");
        } else {
            attempted_start=true;
            wait_until=0;
            set_status(L"Чат закрыт. Нажмите «Подключить»");
        }
    }
    /* Subscribe before enumeration so an intervening window show can't be missed. */
    if(!embedded && !show_hook)
        show_hook=SetWinEventHook(EVENT_OBJECT_SHOW,EVENT_OBJECT_SHOW,NULL,window_shown,0,0,WINEVENT_OUTOFCONTEXT);
    if(!dock_awake()) return;
    if(embedded_valid()) {
        if(IsHungAppWindow(embedded)) return;
        fit_chat();
        refresh_title(false);
        if(GetParent(embedded)!=viewport && restore_external()) {
            release_process(&launched);
            retry_after=GetTickCount64()+900;
            set_status(L"Окно отсоединено приложением"); layout();
        }
        else if(embedded_valid() && !IsWindowVisible(embedded) && !IsHungAppWindow(embedded))
            ShowWindowAsync(embedded,SW_SHOWNOACTIVATE);
        return;
    }
    if(GetTickCount64()<retry_after) return;
    retry_after=0;
    RECT bounds;
    if(!chat_bounds(&bounds)) return;
    /* A separate chat never satisfies a launch request. Search only after
     * CreateProcess has established which PID belongs to this dock. */
    if(!attempted_start) {
        attempted_start=true;
        independent_pid=0;
        start_executable();
        return;
    }
    struct match m={0}; EnumWindows(find_window,(LPARAM)&m);
    if(m.hwnd) {
        /* Never reparent a borrowed top-level HWND: if SetParent later fails or
         * its GUI thread hangs, OBS teardown can leave it an invisible child. */
        DWORD pid=0;
        if(!GetWindowThreadProcessId(m.hwnd,&pid) || pid!=m.pid) {
            retry_after=GetTickCount64()+900;
            return;
        }
        if(!owned_chat_pid(pid)) {
            independent_chat(pid);
            return;
        }
        independent_pid=0;
        /* The chosen HWND may disappear between enumeration and SetParent. */
        if(!dock_window(&m) && !retry_after) retry_after=GetTickCount64()+900;
        return;
    }
    if(independent_pid) {
        independent_pid=0;
        set_status(L"Нажмите «Подключить» для запуска чата в доке.");
    }
    if(wait_until && GetTickCount64()>wait_until) {
        wait_until=0; set_status(L"Откройте чат из трея или проверьте путь");
    }
}
static void poll(void) {
    check_chat();
    if(registered && auto_connect && !stopping && !activation_hook)
        activation_hook=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,NULL,focus_event,GetCurrentProcessId(),0,WINEVENT_OUTOFCONTEXT);
    update_timer();
}
static void pick_exe(void) {
    wchar_t name[PATH_CAP]; wcscpy(name,exe_path);
    OPENFILENAMEW ofn={sizeof(ofn)};
    ofn.hwndOwner=host; ofn.lpstrFilter=L"Приложения (*.exe)\0*.exe\0\0";
    ofn.lpstrFile=name; ofn.nMaxFile=PATH_CAP;
    ofn.lpstrTitle=L"Выберите установленный Chatterino+";
    ofn.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if(GetOpenFileNameW(&ofn)) {
        if(!valid_file(name)) { set_status(L"Выберите chatterino.exe"); return; }
        retire_windowless_chat();
        if(!restore_external()) return;
        release_process(&launched);
        wcscpy(exe_path,name);
        retry_after=restart_after=0;
        auto_connect=true; attempted_start=false; wait_until=0;
        poll();
        if(!embedded_valid()) save_config();
    }
}
static HWND child(const wchar_t *klass,const wchar_t *label,DWORD style,int id) {
    HWND w=CreateWindowExW(0,klass,label,WS_CHILD|WS_VISIBLE|style,0,0,0,0,host,(HMENU)(INT_PTR)id,instance,NULL);
    if(w) SendMessageW(w,WM_SETFONT,(WPARAM)GetStockObject(DEFAULT_GUI_FONT),TRUE);
    return w;
}
static bool cursor_over_chat(void) {
    POINT p;
    if(!embedded_valid() || GetParent(embedded)!=viewport || !GetCursorPos(&p)) return false;
    HWND hit=WindowFromPoint(p);
    return hit==embedded || (hit && IsChild(embedded,hit));
}
static void focus_chat(void) {
    if(!embedded_valid() || GetParent(embedded)!=viewport || !responsive(embedded)) return;
    HWND foreground=GetForegroundWindow();
    DWORD foreground_pid=0;
    if(!foreground || !GetWindowThreadProcessId(foreground,&foreground_pid)
       || foreground_pid!=GetCurrentProcessId()) return;
    GUITHREADINFO info={sizeof(info)};
    if(GetGUIThreadInfo(0,&info) && info.hwndFocus
       && (info.hwndFocus==embedded || IsChild(embedded,info.hwndFocus))) return;
    DWORD chat_thread=GetWindowThreadProcessId(embedded,NULL);
    DWORD obs_thread=GetCurrentThreadId();
    if(!chat_thread) return;
    if(chat_thread==obs_thread) { SetFocus(embedded); return; }
    if(!AttachThreadInput(obs_thread,chat_thread,TRUE)) return;
    /* shortcut: brief attachment may reset held keys; revisit if modifier-clicks regress. */
    SetFocus(embedded);
    AttachThreadInput(obs_thread,chat_thread,FALSE);
}
static void CALLBACK focus_event(HWINEVENTHOOK hook,DWORD event,HWND w,LONG obj,LONG child_id,DWORD thread,DWORD time) {
    (void)hook; (void)w; (void)obj; (void)child_id; (void)thread; (void)time;
    if(event!=EVENT_SYSTEM_FOREGROUND || stopping || !auto_connect) return;
    if(!embedded_valid()) { request_poll(); return; }
    if(timer_interval==IDLE_INTERVAL && dock_awake()) {
        update_timer();
        fit_chat();
        queue_chat_redraw();
    }
    /* Activation by Alt+Tab must not redirect keyboard input based on mouse position. */
}
static bool mouse_button_down(UINT msg) {
    return msg==WM_LBUTTONDOWN || msg==WM_MBUTTONDOWN ||
           msg==WM_RBUTTONDOWN || msg==WM_XBUTTONDOWN;
}
static void request_chat_focus(void) {
    if(!stopping && cursor_over_chat())
        PostMessageW(host,MSG_FOCUS,(WPARAM)embedded,0);
}
static LRESULT CALLBACK viewport_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_CTLCOLORSTATIC && ((HWND)lp==title_cover || (HWND)lp==buttons_cover)) {
        SetBkColor((HDC)wp,title_color);
        SetDCBrushColor((HDC)wp,title_color);
        return (LRESULT)GetStockObject(DC_BRUSH);
    }
    if(msg==WM_DRAWITEM && wp==ID_TOGGLE) {
        DRAWITEMSTRUCT *item=(DRAWITEMSTRUCT*)lp;
        HBRUSH brush=GetStockObject(DC_BRUSH);
        SetDCBrushColor(item->hDC,title_color);
        FillRect(item->hDC,&item->rcItem,brush);
        int light=GetRValue(title_color)+2*GetGValue(title_color)+GetBValue(title_color);
        SetDCBrushColor(item->hDC,light>480?RGB(32,32,32):RGB(218,218,222));
        int d=max(2,item->rcItem.bottom/10);
        int x=(item->rcItem.right-5*d)/2, y=(item->rcItem.bottom-d)/2;
        if(item->itemState&ODS_SELECTED) y++;
        for(int i=0;i<3;i++,x+=2*d) {
            RECT dot={x,y,x+d,y+d};
            FillRect(item->hDC,&dot,brush);
        }
        if(item->itemState&ODS_FOCUS) DrawFocusRect(item->hDC,&item->rcItem);
        return TRUE;
    }
    if(msg==WM_MOUSEACTIVATE && cursor_over_chat()) {
        if(mouse_button_down(HIWORD(lp))) request_chat_focus();
        return MA_ACTIVATE;
    }
    if(msg==WM_PARENTNOTIFY && mouse_button_down(LOWORD(wp)))
        request_chat_focus();
    if(msg==WM_COMMAND && LOWORD(wp)==ID_TOGGLE)
        return SendMessageW(host,msg,wp,lp);
    return CallWindowProcW(viewport_proc_original,w,msg,wp,lp);
}
static LRESULT CALLBACK host_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE:
        host=w;
        attach_button=child(L"BUTTON",L"Подключить",BS_PUSHBUTTON,ID_ATTACH);
        pick_button=child(L"BUTTON",L"Выбрать EXE",BS_PUSHBUTTON,ID_PICK);
        detach_button=child(L"BUTTON",L"Отсоединить",BS_PUSHBUTTON,ID_DETACH);
        status_label=child(L"STATIC",get_config_path && !config_file[0]?
            L"Нет доступа к настройкам дока":L"Ожидание Chatterino+",SS_LEFT|SS_NOPREFIX,0);
        viewport=child(L"STATIC",L"",WS_CLIPCHILDREN|WS_CLIPSIBLINGS,0);
        if(viewport)
            viewport_proc_original=(WNDPROC)SetWindowLongPtrW(viewport,GWLP_WNDPROC,(LONG_PTR)viewport_proc);
        if(viewport && viewport_proc_original) {
            DWORD cover=WS_CHILD|WS_CLIPSIBLINGS|SS_NOTIFY;
            title_cover=CreateWindowExW(0,L"STATIC",L"",cover,0,0,0,0,viewport,(HMENU)(INT_PTR)ID_TITLE,instance,NULL);
            buttons_cover=CreateWindowExW(0,L"STATIC",L"",cover,0,0,0,0,viewport,(HMENU)(INT_PTR)ID_WINDOW_BUTTONS,instance,NULL);
            toggle_button=CreateWindowExW(0,L"BUTTON",L"Показать панель управления",WS_CHILD|WS_CLIPSIBLINGS|BS_OWNERDRAW,
                0,0,0,0,viewport,(HMENU)(INT_PTR)ID_TOGGLE,instance,NULL);
        }
        if(!attach_button||!pick_button||!detach_button||!status_label||!viewport||
           !title_cover||!buttons_cover||!toggle_button) return -1;
        return 0;
    case WM_SIZE: {
        RECT before;
        bool was_ready=chat_bounds(&before);
        layout();
        if(!was_ready) request_poll();
        return 0;
    }
    case WM_WINDOWPOSCHANGED:
        if(((WINDOWPOS*)lp)->flags&(SWP_SHOWWINDOW|SWP_HIDEWINDOW)) update_timer();
        break;
    case WM_SHOWWINDOW:
        if(wp) {
            request_poll();
            if(embedded_valid()) queue_chat_redraw();
        }
        break;
    case WM_TIMER:
        if(wp==ID_TIMER) poll();
        else if(wp==ID_REDRAW) (void)redraw_chat();
        return 0;
    case WM_DPICHANGED: queue_chat_redraw(); return 0;
    case MSG_POLL: poll_queued=false; poll(); return 0;
    case MSG_FOCUS:
        if(!stopping && (HWND)wp==embedded) focus_chat();
        return 0;
    case WM_COMMAND:
        if(HIWORD(wp)==BN_CLICKED) { switch(LOWORD(wp)) {
        case ID_ATTACH:
            if(embedded_valid()) { compact_mode=true; layout(); return 0; }
            retire_windowless_chat();
            if(launched.hProcess) { poll(); return 0; }
            auto_connect=true; attempted_start=false; wait_until=retry_after=restart_after=0;
            poll();
            if(!embedded_valid()) save_config();
            return 0;
        case ID_TOGGLE:
            compact_mode=false; layout(); return 0;
        case ID_PICK: pick_exe(); return 0;
        case ID_DETACH:
            compact_mode=false; layout();
            retire_windowless_chat();
            if(restore_external()) {
                release_process(&launched);
                auto_connect=false;
                if(save_config()) set_status(L"Chatterino+ отсоединён");
                update_timer();
                layout();
            }
            return 0;
        } }
        break;
    case WM_CLOSE: ShowWindow(w,SW_HIDE); return 0;
    case WM_DESTROY:
        poll_queued=false;
        KillTimer(w,ID_TIMER);
        timer_interval=0;
        /* This can also be called by Qt independently of close_dock(). */
        if(obs_exiting) {
            if(!close_embedded_chat()) log_message("Host destroyed before the chat could be detached.");
        } else if(!restore_external()) log_message("Host destroyed before the chat could be detached.");
        release_process(&launched);
        release_process(&retiring);
        if(IsWindow(viewport) && viewport_proc_original)
            SetWindowLongPtrW(viewport,GWLP_WNDPROC,(LONG_PTR)viewport_proc_original);
        viewport_proc_original=NULL;
        host=NULL; return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
static bool close_dock(void) {
    stopping=true;
    stop_tracking();
    if(IsWindow(host)) KillTimer(host,ID_TIMER);
    timer_interval=0;
    bool detached=obs_exiting?close_embedded_chat():restore_external();
    if(!detached || (embedded_valid() && IsChild(host,embedded))) {
        log_message("Dock cleanup deferred; chat is still attached.");
        return false;
    }
    release_process(&launched);
    release_process(&retiring);
    if(registered && remove_dock) { registered=false; remove_dock(ID_DOCK); }
    if(IsWindow(host)) DestroyWindow(host);
    return true;
}
static void log_update_status(void) {
    if(!update_status_path[0]) return;
    HANDLE file=CreateFileW(update_status_path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file==INVALID_HANDLE_VALUE) return;
    char message[2048];
    DWORD bytes=0;
    BOOL ok=ReadFile(file,message,sizeof(message)-1,&bytes,NULL);
    CloseHandle(file);
    if(!ok || !bytes) return;
    for(DWORD i=0;i<bytes;i++) if((unsigned char)message[i]<32) message[i]=' ';
    message[bytes]=0;
    if(obs_log) obs_log(300,"[Chatterino+ Dock] Previous update: %s",message);
}
/* Windows filenames cannot contain a double quote. Escape apostrophes for the
 * PowerShell single-quoted literal, including user/profile paths. */
static bool ps_literal(wchar_t *out,size_t cap,const wchar_t *path) {
    size_t i=0;
    for(;*path;path++) {
        if(*path==L'"' || *path<32 || i+(*path==L'\''?2u:1u)>=cap) return false;
        out[i++]=*path;
        if(*path==L'\'') out[i++]=*path;
    }
    out[i]=0; return true;
}
static void check_updates_on_exit(void) {
    if(!module_ptr || !config_file[0] || !GetPrivateProfileIntW(L"Dock",L"AutoUpdate",1,config_file)) return;
    wchar_t common[MAX_PATH],installed[PATH_CAP],expected[PATH_CAP],system[MAX_PATH],ps[MAX_PATH+64];
    if(FAILED(SHGetFolderPathW(NULL,CSIDL_COMMON_APPDATA,NULL,SHGFP_TYPE_CURRENT,common))) return;
    swprintf(expected,PATH_CAP,L"%ls\\obs-studio\\plugins\\chatterino-plus-dock\\chatterino-plus-dock.dll",common);
    DWORD len=GetModuleFileNameW(instance,installed,PATH_CAP);
    if(!len || len>=PATH_CAP || _wcsicmp(installed,expected)) return;
    UINT size=GetSystemDirectoryW(system,MAX_PATH);
    if(!size || size>=MAX_PATH) return;
    swprintf(ps,MAX_PATH+64,L"%ls\\WindowsPowerShell\\v1.0\\powershell.exe",system);
    /* Only the script built into this DLL runs. No downloaded commands or user paths. */
    static const char script[]={
        #embed "update.ps1" suffix(,)
        0
    };
    wchar_t command[PATH_CAP], quoted_status[PATH_CAP];
    if(!ps_literal(quoted_status,PATH_CAP,update_status_path)) return;
    int n=swprintf(command,PATH_CAP,
        L"\"%ls\" -NoLogo -NoProfile -NonInteractive -Command \"& {\n%hs\n} %lu '%hs' '%ls'\"",
        ps,script,GetCurrentProcessId(),DOCK_VERSION,quoted_status);
    if(n<=0 || n>=PATH_CAP) return;
    STARTUPINFOW si={sizeof(si)};
    PROCESS_INFORMATION process;
    if(!CreateProcessW(ps,command,NULL,NULL,FALSE,CREATE_NO_WINDOW,NULL,system,&si,&process)) {
        log_message("Could not start the GitHub update check.");
        return;
    }
    release_process(&process);
    log_message("Scheduled a GitHub update check after OBS exits.");
}
static void frontend_event(int event,void *unused) {
    (void)unused;
    if(event==EVENT_FINISHED_LOADING) request_poll();
    else if(event==EVENT_EXIT && !obs_exiting) {
        obs_exiting=true;
        (void)close_dock();
        check_updates_on_exit();
    }
}
EXPORT void obs_module_set_pointer(void *p) { module_ptr=p; }
EXPORT uint32_t obs_module_ver(void) { return OBS_33_0_3; }
EXPORT const char *obs_module_name(void) { return "Chatterino+ Dock"; }
EXPORT const char *obs_module_description(void) { return "Embeds the installed Chatterino+ window in a native OBS dock."; }
EXPORT const char *obs_module_author(void) { return "kiri3shka1337"; }
#define RESOLVE(dst,lib,name) do { (dst)=(void*)GetProcAddress((lib),(name)); if(!(dst))return false; }while(0)
static bool prepare_container(void *container) {
    /* A native container keeps the Win32 host below the dock in the HWND tree,
       so raising a tab cannot stack its background over the chat. */
    minimum_size(container,0,CHAT_MIN_HEIGHT+CONTROL_HEIGHT);
    return widget_winid(container)!=0;
}
EXPORT bool obs_module_load(void) {
    HMODULE frontend=GetModuleHandleW(L"obs-frontend-api.dll"), obs=GetModuleHandleW(L"obs.dll");
    HMODULE gui=GetModuleHandleW(L"Qt6Gui.dll"), widgets=GetModuleHandleW(L"Qt6Widgets.dll"), core=GetModuleHandleW(L"Qt6Core.dll");
    if(!frontend||!obs||!gui||!widgets||!core)return false;
    get_version_fn get_version;
    RESOLVE(get_version,obs,"obs_get_version");
    RESOLVE(obs_log,obs,"blog");
    uint32_t version=get_version();
    if(version<OBS_33_0_3 || (version>>16)!=(OBS_33_0_3>>16)) {
        log_message("Requires OBS 33.0.x x64, patch 3 or newer."); return false;
    }
    get_main_handle_fn get_main_handle;
    RESOLVE(get_main_handle,frontend,"obs_frontend_get_main_window_handle");
    HWND main_window=(HWND)get_main_handle();
    if(!main_window || GetWindowThreadProcessId(main_window,NULL)!=GetCurrentThreadId()) {
        log_message("OBS frontend is not on the current GUI thread; refusing to create the dock.");
        return false;
    }
    RESOLVE(add_dock,frontend,"obs_frontend_add_dock_by_id");
    RESOLVE(remove_dock,frontend,"obs_frontend_remove_dock");
    RESOLVE(add_event,frontend,"obs_frontend_add_event_callback");
    RESOLVE(remove_event,frontend,"obs_frontend_remove_event_callback");
    RESOLVE(get_config_path,obs,"obs_module_get_config_path");
    RESOLVE(obs_free,obs,"bfree");
    RESOLVE(foreign_window,gui,"?fromWinId@QWindow@@SAPEAV1@_K@Z");
    RESOLVE(create_container,widgets,"?createWindowContainer@QWidget@@SAPEAV1@PEAVQWindow@@PEAV1@V?$QFlags@W4WindowType@Qt@@@@@Z");
    RESOLVE(widget_winid,widgets,"?winId@QWidget@@QEBA_KXZ");
    RESOLVE(minimum_size,widgets,"?setMinimumSize@QWidget@@QEAAXHH@Z");
    RESOLVE(delete_later,core,"?deleteLater@QObject@@QEAAXXZ");
    WNDCLASSEXW wc={sizeof(wc)};
    wc.hInstance=instance; wc.lpfnWndProc=host_proc; wc.lpszClassName=L"ChatterinoPlusDockHostV1";
    wc.hCursor=LoadCursorW(NULL,IDC_ARROW); wc.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1);
    if(!RegisterClassExW(&wc)) return false;
    load_config();
    log_update_status();
    host=CreateWindowExW(WS_EX_TOOLWINDOW,wc.lpszClassName,L"Chatterino+",
      WS_POPUP|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,0,0,400,600,NULL,NULL,instance,NULL);
    if(!host) { UnregisterClassW(wc.lpszClassName,instance); return false; }
    void *window=foreign_window((uintptr_t)host);
    if(!window) { DestroyWindow(host); UnregisterClassW(wc.lpszClassName,instance); return false; }
    void *container=create_container(window,NULL,0);
    if(!container) { delete_later(window); DestroyWindow(host); UnregisterClassW(wc.lpszClassName,instance); return false; }
    if(!add_dock(ID_DOCK,"Chatterino+",container)) {
        delete_later(container); DestroyWindow(host); UnregisterClassW(wc.lpszClassName,instance); return false;
    }
    /* A parentless winId creates a top-level HWND with screen coordinates. */
    if(!prepare_container(container)) {
        remove_dock(ID_DOCK);
        if(IsWindow(host)) DestroyWindow(host);
        UnregisterClassW(wc.lpszClassName,instance); return false;
    }
    registered=true; stopping=false;
    add_event(frontend_event,NULL);
    request_poll();
    update_timer();
    log_message(DOCK_VERSION ": native dock container registered.");
    return true;
}
EXPORT void obs_module_unload(void) {
    if(remove_event) remove_event(frontend_event,NULL);
    if(!close_dock() && IsWindow(host)) {
        /* OBS owns final Qt teardown. Do not explicitly destroy a foreign child,
         * and do not leave a window procedure pointing into an unloaded DLL. */
        if(IsWindow(viewport) && viewport_proc_original)
            SetWindowLongPtrW(viewport,GWLP_WNDPROC,(LONG_PTR)viewport_proc_original);
        SetWindowLongPtrW(host,GWLP_WNDPROC,(LONG_PTR)DefWindowProcW);
        SetClassLongPtrW(host,GCLP_WNDPROC,(LONG_PTR)DefWindowProcW);
        release_process(&launched);
        release_process(&retiring);
    }
    UnregisterClassW(L"ChatterinoPlusDockHostV1",instance);
}
BOOL WINAPI DllMain(HINSTANCE dll,DWORD reason,LPVOID reserved) {
    (void)reserved;
    if(reason==DLL_PROCESS_ATTACH) { instance=dll; DisableThreadLibraryCalls(dll); }
    return TRUE;
}
