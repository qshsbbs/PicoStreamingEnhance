#pragma once
#include <windows.h>

// 只约束交互窗口。SteamVR 的控制进程、注册命令和安装器有各自的生命周期。
namespace SingleInstance {
struct Identity {
    const wchar_t* mutex;
    const wchar_t* notice;
    const wchar_t* windowClass;
    const wchar_t* legacyClass;
    const wchar_t* title;
    const wchar_t* message;
};
inline constexpr Identity Panel {
    L"Local\\PicoStreamingEnhance.Panel", L"Local\\PicoStreamingEnhance.PanelNotice",
    L"PicoStreamingEnhanceWnd", L"PicoStreamingSetWnd",
    L"PicoStreamingEnhance · 串流设置",
    L"设置面板已在运行，不能同时打开多个设置面板。\n请使用已打开的窗口。"
};
inline constexpr Identity Setup {
    L"Local\\PicoStreamingEnhance.Setup", L"Local\\PicoStreamingEnhance.SetupNotice",
    L"PicoStreamingEnhanceInstallerWnd", L"PicoStreamingSetInstallerWnd",
    L"PicoStreamingEnhance · 安装程序",
    L"安装程序已在运行，不能同时打开多个安装程序。\n请在已打开的窗口中完成操作。"
};

inline HWND ExistingWindow(const Identity& app) {
    HWND hwnd=FindWindowW(app.windowClass,nullptr);
    return hwnd ? hwnd : FindWindowW(app.legacyClass,nullptr);
}

inline void Notify(const Identity& app) {
    // 连续双击时只显示一份提示。先恢复最小化的窗口，不在其他进程的 UI 线程上同步等待。
    HANDLE notice=CreateMutexW(nullptr,FALSE,app.notice);
    const DWORD state=GetLastError();
    if(notice && state==ERROR_ALREADY_EXISTS) { CloseHandle(notice); return; }
    if(HWND hwnd=ExistingWindow(app)) {
        if(IsIconic(hwnd)) ShowWindowAsync(hwnd,SW_RESTORE);
        SetForegroundWindow(GetLastActivePopup(hwnd));
    }
    MessageBoxW(nullptr,app.message,app.title,MB_OK|MB_ICONINFORMATION|MB_SETFOREGROUND);
    if(notice) CloseHandle(notice);
}

// 普通启动器不持有主互斥量，避免将随后启动的管理员进程误当作重复实例。
inline bool AlreadyRunning(const Identity& app) {
    HANDLE found=OpenMutexW(SYNCHRONIZE,FALSE,app.mutex);
    if(found) { CloseHandle(found); return true; }
    return ExistingWindow(app)!=nullptr;
}

class Guard {
    HANDLE handle=nullptr;
public:
    Guard()=default;
    Guard(const Guard&)=delete;
    Guard& operator=(const Guard&)=delete;
    ~Guard() { if(handle) CloseHandle(handle); }

    bool Start(const Identity& app) {
        HANDLE gate=CreateMutexW(nullptr,FALSE,app.mutex);
        DWORD error=GetLastError();
        if(!gate && error!=ERROR_ACCESS_DENIED) {
            MessageBoxW(nullptr,L"无法检查运行状态，请稍后重试。",app.title,MB_OK|MB_ICONERROR);
            return false;
        }
        if(!gate || error==ERROR_ALREADY_EXISTS || FindWindowW(app.legacyClass,nullptr)) {
            // 不在提示框等待期间持有主锁，否则原进程退出后会阻止正常重开。
            if(gate) CloseHandle(gate);
            Notify(app);
            return false;
        }
        handle=gate;
        return true;
    }
};
}
