// ============================================================================
//  PICO 串流修复 安装程序 (PicoStreamingEnhance-3.02-Setup.exe)
//  - 自动检测 PICO 后端路径
//  - 自定义安装路径
//  - 可选桌面快捷方式
//  - 可选调试日志，安装与运行共用一个桌面文件
//  - 一键安装 / 卸载
//  需要管理员权限（部署 DLL 到 Program Files + 停/启服务）
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <cwchar>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include "../ui_theme.h"
#include "../single_instance.h"
#include "../service_paths.h"
#include "../diagnostics.h"
#include "package_files.h"
#include <shlwapi.h>
#include <windowsx.h>
#pragma comment(lib, "shlwapi.lib")

// ---- 资源 ID ----
#define IDR_PROXY   101   // 代理 ps_common.dll
#define IDR_CONFIG  103   // 调节器 PicoStreamingEnhance.exe
#define IDR_INI     104   // 默认 pico_bitrate.ini

// ---- 控件 ID ----
#define IDC_PICO_PATH     201
#define IDC_BROWSE_PICO   202
#define IDC_INSTALL_PATH  203
#define IDC_BROWSE_INST   204
#define IDC_DESKTOP       205
#define IDC_INSTALL       206
#define IDC_UNINSTALL     207
#define IDC_STATUS        208
#define IDC_CLOSE         209
#define IDC_MINIMIZE      210
#define IDC_MAXIMIZE      211
#define IDC_DEBUG_LOG     212

static HWND g_hPicoPath, g_hInstallPath, g_hDesktop, g_hDebug, g_hStatus;
static Theme g_theme;
static HWND progressBar;
static bool busy;
struct Operation {
    HWND owner;
    wchar_t pico[MAX_PATH], directory[MAX_PATH], executable[MAX_PATH];
    bool uninstall, desktop, debug, registrationWarning;
};
static Operation operation;
static constexpr UINT OperationFinished = WM_APP + 1;

static const wchar_t* SVC_NAME = L"ps_service";

// ---- 状态栏 ----
// 安装器进程内可预览日志开关。持久设置只随安装或卸载一起提交。
static bool installedDebug, traceEnabled, logWarning;
static void SelectTrace(bool enabled) {
    traceEnabled = enabled;
    logWarning = false;
    pse::Force(enabled);
}

template<typename... Args> static void Trace(const wchar_t* format, Args... args) {
    if (traceEnabled && !pse::Log(L"Setup", format, args...)) logWarning = true;
}

static void SetStatus(const wchar_t* msg) {
    // 此处只接收向导内置提示，不传入用户选择的路径或系统错误全文。
    Trace(L"status=%s", msg);
    SetWindowTextW(g_hStatus, msg);
}

static bool SaveDebug(bool enabled) {
    if (installedDebug == enabled) return true;
    const bool ok = pse::SetEnabled(enabled);
    Trace(L"SetEnabled enabled=%d ok=%d", int(enabled), int(ok));
    if (ok) installedDebug = enabled;
    return ok;
}

static void Step(int number, const wchar_t* label) {
    wchar_t line[256];
    int total = operation.uninstall ? 5 : 7;
    swprintf_s(line, L"%d / %d   %s", number, total, label);
    SetStatus(line);
    SendMessageW(progressBar, PBM_SETPOS, (number - 1) * 100 / total, 0);
}
// ---- 检测 PICO 后端路径 ----
static void DetectPicoPath(wchar_t* out, int cap) {
    wcsncpy_s(out,cap,StreamingPaths::Directory().c_str(),_TRUNCATE);
}

// 安装目标应与已注册的服务一致，避免出现面板和串流组件写入不同目录。
static bool CheckPaths(const wchar_t* path,const wchar_t* panelDir) {
    wchar_t full[MAX_PATH]{},dest[MAX_PATH]{};
    DWORD n=GetFullPathNameW(path,MAX_PATH,full,nullptr);
    DWORD m=GetFullPathNameW(panelDir,MAX_PATH,dest,nullptr);
    if(!n || !m || !*panelDir || n>=MAX_PATH-32 || m>=MAX_PATH-32 ||
       wcslen(path)>=MAX_PATH-32 || wcslen(panelDir)>=MAX_PATH-32 ||
       PathIsRelativeW(panelDir) || PathIsUNCW(panelDir) || PathIsRelativeW(path) || PathIsUNCW(path)) {
        SetStatus(L"请使用有效的本地绝对路径，并检查路径长度。");
        return false;
    }
    PathRemoveBackslashW(full);
    if(_wcsicmp(full,StreamingPaths::Directory().c_str())) {
        SetStatus(L"所选目录与已注册的 PICO 串流服务不一致。");
        return false;
    }
    return true;
}

// ---- 服务控制 ----
static BOOL IsProcessRunning(const wchar_t* name) {
    const auto server=StreamingPaths::ServerPath();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return FALSE;
    PROCESSENTRY32W pe = {0};
    pe.dwSize = sizeof(pe);
    BOOL found = FALSE;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, name)) continue;
            HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pe.th32ProcessID);
            if(p) {
                found=StreamingPaths::MatchesServer(p,server);
                CloseHandle(p);
                if(found) break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

// 强制终止指定进程（清理残留的孤儿进程，释放 DLL 文件锁）
static void KillProcess(const wchar_t* name) {
    const auto server=StreamingPaths::ServerPath();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe = {0};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, name) == 0) {
                HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                if (p) {
                    if(StreamingPaths::MatchesServer(p,server)) TerminateProcess(p, 0);
                    CloseHandle(p);
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

static BOOL StopService() {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm) return FALSE;
    SC_HANDLE svc = OpenServiceW(scm, SVC_NAME, SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!svc) { CloseServiceHandle(scm); return FALSE; }
    SERVICE_STATUS st = {};
    ControlService(svc, SERVICE_CONTROL_STOP, &st);
    // 轮询等待服务真正停止（最多 15 秒）
    for (int i = 0; i < 30; i++) {
        if (!QueryServiceStatus(svc, &st)) break;
        if (st.dwCurrentState == SERVICE_STOPPED) break;
        Sleep(500);
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (st.dwCurrentState != SERVICE_STOPPED) return FALSE;
    // 等待 ps_server 进程退出（最多 5 秒）
    for (int i = 0; i < 10; i++) {
        if (!IsProcessRunning(L"ps_server.exe")) break;
        Sleep(500);
    }
    // 若仍有残留（孤儿进程），强制终止
    if (IsProcessRunning(L"ps_server.exe")) {
        Trace(L"StopService: server still running after wait, requesting termination");
        KillProcess(L"ps_server.exe");
        Sleep(1500);
    }
    return TRUE;
}

static BOOL StartService() {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm) return FALSE;
    SC_HANDLE svc = OpenServiceW(scm, SVC_NAME, SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) { CloseServiceHandle(scm); return FALSE; }
    BOOL running = StartServiceW(svc, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
    SERVICE_STATUS status = {};
    for (int attempt = 0; running && attempt < 60; ++attempt) {
        if (!QueryServiceStatus(svc, &status) || status.dwCurrentState != SERVICE_START_PENDING) break;
        Sleep(200);
    }
    running = running && status.dwCurrentState == SERVICE_RUNNING;
    Trace(L"StartService state=%lu exit=%lu running=%d", status.dwCurrentState, status.dwWin32ExitCode, int(running));
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return running;
}

// ---- 桌面快捷方式 ----
static void CreateDesktopShortcut(const wchar_t* targetExe, const wchar_t* workDir) {
    CoInitialize(NULL);
    IShellLinkW* psl = NULL;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                   IID_IShellLinkW, (void**)&psl))) {
        psl->SetPath(targetExe);
        psl->SetWorkingDirectory(workDir);
        psl->SetDescription(L"PicoStreamingEnhance");

        IPersistFile* ppf = NULL;
        if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, (void**)&ppf))) {
            wchar_t desktop[MAX_PATH];
            HRESULT hr=SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desktop);
            if (hr==S_OK) {
                wchar_t lnk[MAX_PATH];
                _snwprintf_s(lnk, _countof(lnk), _TRUNCATE, L"%s\\PicoStreamingEnhance.lnk", desktop);
                hr=ppf->Save(lnk, TRUE);
            }
            Trace(L"shortcut save hr=0x%08lX", static_cast<unsigned long>(hr));
            ppf->Release();
        }
        psl->Release();
    }
    CoUninitialize();
}

static void RemoveDesktopShortcut() {
    wchar_t desktop[MAX_PATH];
    if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desktop)!=S_OK) {
        Trace(L"shortcut: desktop unavailable");
        return;
    }
    wchar_t lnk[MAX_PATH];
    _snwprintf_s(lnk, _countof(lnk), _TRUNCATE, L"%s\\PicoStreamingEnhance.lnk", desktop);
    Trace(L"shortcut remove error=%lu", DeleteFileW(lnk) ? ERROR_SUCCESS : GetLastError());
}

// ---- 读输入框 ----
static void GetEditText(HWND h, wchar_t* out, int cap) {
    GetWindowTextW(h, out, cap);
}

// ---- 安装 ----
static bool IsThisInstallersConfig(const wchar_t* path) {
    HMODULE module=GetModuleHandleW(NULL);
    HRSRC resource=FindResourceW(module,MAKEINTRESOURCEW(IDR_CONFIG),RT_RCDATA);
    if(!resource) return false;
    auto bytes=static_cast<const BYTE*>(LockResource(LoadResource(module,resource)));
    DWORD size=SizeofResource(module,resource);
    if(!bytes || !size) return false;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
    if(file==INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER actual{};
    bool matches=GetFileSizeEx(file,&actual) && actual.QuadPart==size;
    BYTE buffer[16384];
    for(DWORD offset=0;matches && offset<size;) {
        DWORD left=size-offset,requested=left<sizeof(buffer)?left:sizeof(buffer),read=0;
        matches=ReadFile(file,buffer,requested,&read,NULL) && read==requested && !memcmp(bytes+offset,buffer,read);
        offset+=read;
    }
    CloseHandle(file);
    return matches;
}
static bool UpdateAdaptiveRegistration(const wchar_t* path, bool install) {
    if(!IsThisInstallersConfig(path)) return false;
    wchar_t command[2*MAX_PATH];
    swprintf_s(command,L"\"%s\" %s",path,install?L"--register-adaptive-asw":L"--unregister-adaptive-asw");
    STARTUPINFOW startup={sizeof(startup)};
    PROCESS_INFORMATION process{};
    if(CreateProcessW(path,command,NULL,NULL,FALSE,CREATE_NO_WINDOW,NULL,NULL,&startup,&process)) {
        DWORD code=1;
        bool ok=WaitForSingleObject(process.hProcess,6500)==WAIT_OBJECT_0 &&
                GetExitCodeProcess(process.hProcess,&code) && code==0;
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return ok;
    }
    return false;
}
static void ShowInstallComplete(HWND owner, const wchar_t* path, const wchar_t* directory);
static bool DoInstall() {
    auto picoPath = operation.pico;
    auto installPath = operation.directory;
    bool desktop = operation.desktop;
    Step(1, L"检查路径：正在定位串流服务。");    // 校验 PICO 后端路径
    wchar_t probe[MAX_PATH];
    _snwprintf_s(probe, _countof(probe), _TRUNCATE, L"%s\\ps_server.exe", picoPath);
    if (GetFileAttributesW(probe) == INVALID_FILE_ATTRIBUTES) {
        SetStatus(L"未找到 ps_server.exe，请检查串流服务目录。");
        return false;
    }

    if(!CheckPaths(picoPath,installPath)) return false;
    wchar_t origDll[MAX_PATH], proxyDll[MAX_PATH], iniPath[MAX_PATH];
    swprintf_s(origDll,L"%s\\ps_common_orig.dll",picoPath);
    swprintf_s(proxyDll,L"%s\\ps_common.dll",picoPath);
    swprintf_s(iniPath,L"%s\\pico_bitrate.ini",picoPath);
    const auto* build=PackageFiles::FindServer(probe);
    if(!build) {
        SetStatus(L"暂不支持此 ps_server.exe 构建，未修改任何串流组件。");
        return false;
    }
    Trace(L"install server=%s",build->version);
    if(!PackageFiles::CanInstall(proxyDll,origDll,*build)) {
        SetStatus(L"串流组件版本不匹配或备份校验失败，未修改文件。");
        return false;
    }
    if (!PathIsDirectoryW(installPath) && !CreateDirectoryW(installPath,nullptr)) {
        SetStatus(L"无法创建设置面板目录，请检查路径。");
        return false;
    }

    // 1. 停服务
    Step(2, L"正在停止串流服务，等待文件解锁…");
    if (!StopService()) { SetStatus(L"无法停止串流服务，请检查服务状态和管理员权限。"); return false; }

    Step(3, L"备份原始组件，给回程留张票。");
    if (PackageFiles::FindServer(probe)!=build || !PackageFiles::Backup(proxyDll,origDll,*build)) {
        StartService();
        SetStatus(L"无法校验本机原件，已取消安装。");
        return false;
    }
    Step(4, L"保留已有设置，准备串流组件…");
    if (!PackageFiles::EnsureConfig(IDR_INI,iniPath)) {
        StartService();
        SetStatus(L"无法写入默认配置，请检查目录权限。");
        return false;
    }
    Step(5, L"写入设置面板…");
    // 5. 安装调节器
    wchar_t cfgExe[MAX_PATH];
    _snwprintf_s(cfgExe, _countof(cfgExe), _TRUNCATE, L"%s\\PicoStreamingEnhance.exe", installPath);
    HANDLE helperStop=OpenEventW(EVENT_MODIFY_STATE,FALSE,L"Local\\PicoStreamingSet.AdaptiveASW.Stop");
    if(helperStop){SetEvent(helperStop);CloseHandle(helperStop);}
    if (!PackageFiles::WriteResource(IDR_CONFIG, cfgExe)) {
        StartService();
        SetStatus(L"错误：无法写入设置面板，请检查安装路径后重试。");
        return false;
    }

    // 在新组件加载之前保存开关。替换失败时先还原旧开关，再启动原服务。
    const bool previousDebug = installedDebug;
    if (!SaveDebug(operation.debug)) {
        StartService();
        SetStatus(L"调试开关保存失败，未替换串流组件。请检查安装权限。");
        return false;
    }
    Trace(L"WriteResource proxy begin");
    if (PackageFiles::FindServer(probe)!=build || !PackageFiles::Original(origDll,*build) ||
        !PackageFiles::CanInstall(proxyDll,origDll,*build) || !PackageFiles::WriteResource(IDR_PROXY, proxyDll)) {
        const bool reverted = SaveDebug(previousDebug);
        StartService();
        SetStatus(reverted ? L"无法更新串流组件，原文件已保留。请关闭占用程序后重试。" :
                  L"组件更新失败，调试开关未能还原。请检查安装权限并重试。");
        return false;
    }
    // 6. 桌面快捷方式
    Step(6, desktop ? L"创建桌面快捷方式…" : L"按你的选择跳过桌面快捷方式。");
    if (desktop) CreateDesktopShortcut(cfgExe, installPath);
    operation.registrationWarning=!UpdateAdaptiveRegistration(cfgExe,true);
    Trace(L"adaptive register ok=%d", int(!operation.registrationWarning));

    Step(7, L"正在启动服务，等它报到…");
    if (!StartService()) {
        const bool reverted = SaveDebug(previousDebug);
        bool recovered=PackageFiles::FindServer(probe)==build &&
                       PackageFiles::Restore(origDll,proxyDll,*build) && StartService();
        Trace(L"rollback debug=%d service=%d", int(reverted), int(recovered));
        SetStatus(!reverted ? L"启动失败，调试开关未能还原。请检查安装权限并重试。" :
                  recovered ? L"启动失败，已恢复原版串流服务。请检查版本。" :
                  L"服务未能启动，请检查服务和本机原始备份。");
        return false;
    }
    wcscpy_s(operation.executable, cfgExe);
    return true;
}

static bool DoUninstall() {
    auto picoPath = operation.pico;
    auto installPath = operation.directory;
    wchar_t server[MAX_PATH];
    swprintf_s(server, L"%s\\ps_server.exe", picoPath);
    if (GetFileAttributesW(server) == INVALID_FILE_ATTRIBUTES) {
        SetStatus(L"找不到 ps_server.exe，请检查 PICO 后端路径。"); return false;
    }
    if(!CheckPaths(picoPath,installPath)) return false;
    wchar_t origDll[MAX_PATH], proxyDll[MAX_PATH];
    swprintf_s(origDll,L"%s\\ps_common_orig.dll",picoPath);
    swprintf_s(proxyDll,L"%s\\ps_common.dll",picoPath);
    const auto* build=PackageFiles::FindServer(server);
    if(!build || !PackageFiles::CanRestore(origDll,proxyDll,*build)) {
        SetStatus(L"缺少匹配的原始备份或当前版本不同，请先修复 PICO 互联。");
        return false;
    }
    Trace(L"uninstall server=%s",build->version);
    Step(1, L"停止串流服务，等待文件释放…");
    if (!StopService()) { SetStatus(L"无法停止串流服务，请检查服务状态和管理员权限。"); return false; }
    Step(2, L"恢复本机原始组件…");
    if (PackageFiles::FindServer(server)!=build || !PackageFiles::Restore(origDll,proxyDll,*build)) {
        StartService();
        SetStatus(L"恢复失败，原始备份已保留。请关闭占用程序再试。");
        return false;
    }

    // 删除调节器
    wchar_t cfgExe[MAX_PATH];
    _snwprintf_s(cfgExe, _countof(cfgExe), _TRUNCATE, L"%s\\PicoStreamingEnhance.exe", installPath);
    Step(3, L"移除设置面板…");
    operation.registrationWarning=!UpdateAdaptiveRegistration(cfgExe,false);
    Trace(L"adaptive unregister ok=%d", int(!operation.registrationWarning));
    bool removed=false;
    for(int attempt=0;attempt<20 && !removed;++attempt) {
        removed=DeleteFileW(cfgExe) || GetLastError()==ERROR_FILE_NOT_FOUND || GetLastError()==ERROR_PATH_NOT_FOUND;
        if(!removed) Sleep(150);
    }
    if(!removed) { StartService(); SetStatus(L"无法移除设置面板，请关闭面板后重试。"); return false; }

    // 删除快捷方式
    Step(4, L"清理桌面快捷方式…");
    RemoveDesktopShortcut();

    Step(5, L"重新启动串流服务…");
    const bool cleared = SaveDebug(false);
    if (!StartService()) { SetStatus(L"原始组件已恢复，但服务未能启动。请检查 Windows 服务。"); return false; }
    if (!cleared) { SetStatus(L"已恢复原始组件，但调试开关未清除。请检查权限并重试。"); return false; }
    return true;
}

static DWORD WINAPI RunOperation(void*) {
    Trace(L"operation begin uninstall=%d shortcut=%d debug=%d", int(operation.uninstall),
          int(operation.desktop), int(operation.debug));
    bool success = operation.uninstall ? DoUninstall() : DoInstall();
    Trace(L"operation end ok=%d", int(success));
    PostMessageW(operation.owner, OperationFinished, success, 0);
    return 0;
}

static void SetBusy(HWND hwnd, bool value) {
    busy = value;
    for (int id : {IDC_INSTALL, IDC_UNINSTALL, IDC_BROWSE_PICO, IDC_BROWSE_INST,
                   IDC_INSTALL_PATH, IDC_PICO_PATH, IDC_DESKTOP, IDC_DEBUG_LOG, IDC_CLOSE}) {
        EnableWindow(GetDlgItem(hwnd, id), !value);
    }
}

static void BeginOperation(HWND hwnd, bool uninstall) {
    if (busy) return;
    if(SingleInstance::AlreadyRunning(SingleInstance::Panel)) {
        SetStatus(L"请先关闭设置面板，再安装或卸载。");
        return;
    }
    operation = {};
    operation.owner = hwnd;
    operation.uninstall = uninstall;
    operation.desktop = SendMessageW(g_hDesktop, BM_GETCHECK, 0, 0) == BST_CHECKED;
    operation.debug = SendMessageW(g_hDebug, BM_GETCHECK, 0, 0) == BST_CHECKED;
    GetEditText(g_hPicoPath, operation.pico, MAX_PATH);
    GetEditText(g_hInstallPath, operation.directory, MAX_PATH);
    SetBusy(hwnd, true);
    SendMessageW(progressBar, PBM_SETPOS, 0, 0);
    ShowWindow(progressBar, SW_SHOW);
    HANDLE worker = CreateThread(NULL, 0, RunOperation, NULL, 0, NULL);
    if (worker) CloseHandle(worker);
    else {
        SetBusy(hwnd, false);
        ShowWindow(progressBar, SW_HIDE);
        SetStatus(L"无法启动后台任务，请重试。");
    }
}
// ---- 浏览目录 ----
static void BrowseDir(HWND hwnd, HWND edit) {
    BROWSEINFOW bi = {0};
    bi.hwndOwner = hwnd;
    bi.lpszTitle = L"选择目录";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path[MAX_PATH];
        SHGetPathFromIDListW(pidl, path);
        SetWindowTextW(edit, path);
        Trace(L"browse target=%s", edit == g_hPicoPath ? L"service" : L"panel");
        CoTaskMemFree(pidl);
    }
}

static constexpr int BadgeId = 701;
static constexpr UINT_PTR BadgeTimer = 702;
static ULONGLONG badgeStart;
static float badgeProgress = 1.f;

static void DrawBadge(const DRAWITEMSTRUCT& item) {
    using namespace Gdiplus;
    Graphics g(item.hDC);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.Clear(Ink(kBg));
    g.ScaleTransform(item.rcItem.right/48.f,item.rcItem.bottom/48.f);
    GraphicsPath plate;
    plate.AddArc(0, 0, 32, 32, 180, 90);
    plate.AddArc(16, 0, 32, 32, 270, 90);
    plate.AddArc(16, 16, 32, 32, 0, 90);
    plate.AddArc(0, 16, 32, 32, 90, 90);
    plate.CloseFigure();
    SolidBrush green(Ink(kGreen));
    g.FillPath(&green, &plate);
    g.TranslateTransform(9.f, 8.f);
    g.ScaleTransform(1.25f, 1.25f);
    GraphicsPath visor;
    visor.AddArc(2, 6, 4, 4, 180, 90);
    visor.AddArc(18, 6, 4, 4, 270, 90);
    visor.AddArc(18, 14, 4, 4, 0, 90);
    visor.AddLine(15, 18, 13, 20);
    visor.AddLine(11, 20, 9, 18);
    visor.AddArc(2, 14, 4, 4, 90, 90);
    visor.CloseFigure();
    visor.Flatten();
    Pen stroke(Color::White, 1.8f);
    stroke.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    stroke.SetLineJoin(LineJoinRound);
    // 先画出轮廓，再显示镜片，与面板的入场动画一致。
    GraphicsPathIterator iter(&visor);
    PointF points[128];
    BYTE types[128];
    int count = iter.Enumerate(points, types, 128);
    float segments = badgeProgress * count;
    for (int k = 0; k < count && k < segments; ++k) {
        PointF a = points[k], b = points[(k + 1) % count];
        float t = segments - k;
        if (t > 1.f) t = 1.f;
        g.DrawLine(&stroke, a, PointF(a.X + (b.X-a.X)*t, a.Y + (b.Y-a.Y)*t));
    }
    g.DrawArc(&stroke, 6.9f, 10.4f, 3.2f, 3.2f, -90.f, 360.f * badgeProgress);
    g.DrawArc(&stroke, 13.9f, 10.4f, 3.2f, 3.2f, -90.f, 360.f * badgeProgress);
}

static IStream* bannerStream;
static Gdiplus::Image* banner;
static void LoadBanner() {
    HRSRC art = FindResourceW(nullptr,MAKEINTRESOURCEW(201),RT_RCDATA);
    if (!art) return;
    auto data = static_cast<BYTE*>(LockResource(LoadResource(nullptr,art)));
    if (data) bannerStream = SHCreateMemStream(data,SizeofResource(nullptr,art));
    if (bannerStream) banner = Gdiplus::Image::FromStream(bannerStream);
}

// 仅在 DPI 或布局档位变化时更新字体。所有矩形均按当前显示器的逻辑尺寸换算。
struct Layout {
    RECT hero,paths,features,fields[2],debugHint;
    int header, pad, labelHeight, sectionTop, titleHeight;
    bool wide, condensed;
};
static Layout layout;
static int Px(int dip) { return g_theme.Scale(dip); }
static RECT Box(int x,int y,int w,int h) { return {x,y,x+w,y+h}; }

static void Place(HWND child, RECT r) {
    SetWindowPos(child,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
}
static void MakeButton(HWND hwnd, int id, const wchar_t* text) {
    CreateWindowW(L"BUTTON",text,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
        0,0,0,0,hwnd,(HMENU)(INT_PTR)id,nullptr,nullptr);
}

static void CreateControls(HWND hwnd) {
    CreateWindowW(L"STATIC",nullptr,WS_CHILD|WS_VISIBLE|SS_OWNERDRAW,
        0,0,0,0,hwnd,(HMENU)(INT_PTR)BadgeId,nullptr,nullptr);
    BOOL animated = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animated,0);
    if (animated && SetTimer(hwnd,BadgeTimer,16,nullptr)) {
        badgeStart = GetTickCount64();
        badgeProgress = 0.f;
    }
    auto edit = [hwnd](int id) {
        HWND child = CreateWindowW(L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,
            0,0,0,0,hwnd,(HMENU)(INT_PTR)id,nullptr,nullptr);
        SendMessageW(child,EM_SETLIMITTEXT,MAX_PATH-1,0);
        return child;
    };
    g_hPicoPath = edit(IDC_PICO_PATH);
    MakeButton(hwnd,IDC_BROWSE_PICO,L"浏览");
    g_hInstallPath = edit(IDC_INSTALL_PATH);
    MakeButton(hwnd,IDC_BROWSE_INST,L"浏览");
    g_hDesktop = CreateWindowW(L"BUTTON",L"创建桌面快捷方式",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_AUTOCHECKBOX,
        0,0,0,0,hwnd,(HMENU)IDC_DESKTOP,nullptr,nullptr);
    SendMessageW(g_hDesktop,BM_SETCHECK,BST_CHECKED,0);
    g_hDebug = CreateWindowW(L"BUTTON",L"安装调试版本",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_AUTOCHECKBOX,
        0,0,0,0,hwnd,(HMENU)IDC_DEBUG_LOG,nullptr,nullptr);
    SendMessageW(g_hDebug,BM_SETCHECK,installedDebug ? BST_CHECKED : BST_UNCHECKED,0);
    HWND hint = CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
        CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,hwnd,nullptr,nullptr,nullptr);
    if (hint) {
        TOOLINFOW ti{sizeof(ti)};
        ti.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
        ti.hwnd=hwnd;
        ti.uId=reinterpret_cast<UINT_PTR>(g_hDebug);
        static wchar_t help[] = L"勾选后，安装器开始记录操作。安装成功后继续记录运行状态、执行步骤和时间戳。\r\n"
                               L"桌面 PicoStreamingEnhance.log 最多 512 KiB，写满后清理最早记录。不会自动上传。";
        ti.lpszText=help;
        SendMessageW(hint,TTM_SETMAXTIPWIDTH,0,UiWindow::Pixels(340,GetDpiForWindow(hwnd)));
        SendMessageW(hint,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&ti));
    }
    MakeButton(hwnd,IDC_UNINSTALL,L"卸载");
    MakeButton(hwnd,IDC_INSTALL,L"安装");
    MakeButton(hwnd,IDC_MINIMIZE,L"最小化");
    MakeButton(hwnd,IDC_MAXIMIZE,L"最大化");
    MakeButton(hwnd,IDC_CLOSE,L"关闭");
    g_hStatus = CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE|SS_LEFT|SS_NOPREFIX,
        0,0,0,0,hwnd,(HMENU)IDC_STATUS,nullptr,nullptr);
    progressBar = CreateWindowExW(0,PROGRESS_CLASSW,nullptr,WS_CHILD|PBS_SMOOTH,
        0,0,0,0,hwnd,nullptr,nullptr,nullptr);
    SendMessageW(progressBar,PBM_SETBARCOLOR,0,kGreen);
    SendMessageW(progressBar,PBM_SETBKCOLOR,0,RGB(215,228,218));
}

static void Arrange(HWND hwnd) {
    RECT client{};
    GetClientRect(hwnd,&client);
    const UINT dpi = GetDpiForWindow(hwnd);
    const int w = client.right, h = client.bottom;
    if (!g_hStatus || w < UiWindow::Pixels(320,dpi) || h < UiWindow::Pixels(300,dpi)) return;
    auto& l = layout;
    l.wide = w >= UiWindow::Pixels(748,dpi);
    l.condensed = h < UiWindow::Pixels(465,dpi);
    const bool compactMode = !l.wide || l.condensed || w < UiWindow::Pixels(856,dpi);
    // 大屏采用分档缩放，避免拖动每一个像素都重建字体。
    const int zoomSteps = std::clamp((std::min)(w/UiWindow::Pixels(300,dpi),h/UiWindow::Pixels(186,dpi)),4,8);
    if (g_theme.Resize(MulDiv(dpi,zoomSteps,4),compactMode)) {
        for (HWND child=GetWindow(hwnd,GW_CHILD); child; child=GetWindow(child,GW_HWNDNEXT))
            SendMessageW(child,WM_SETFONT,(WPARAM)(child==g_hStatus ? g_theme.note : g_theme.font),FALSE);
    }

    const int inset = (std::max)(Px(compactMode ? 14 : 24), (w-Px(1260))/2);
    const int gap = Px(compactMode ? 10 : 16), width = w-2*inset;
    const int header = l.header = Px(l.condensed ? 46 : compactMode ? 56 : 64);
    const int pad = l.pad = Px(compactMode ? 14 : 20);
    const int logo = Px(compactMode ? 30 : 36);
    Place(GetDlgItem(hwnd,BadgeId),Box(Px(compactMode ? 14 : 24),(header-logo)/2,logo,logo));
    for (int i=0; i<3; ++i) {
        const int ids[] = {IDC_CLOSE,IDC_MAXIMIZE,IDC_MINIMIZE};
        Place(GetDlgItem(hwnd,ids[i]), Box(w-Px(18+32+i*35),(header-Px(30))/2,Px(32),Px(30)));
    }
    const int heroHeight = l.condensed ? Px(44) : std::clamp(h/6,Px(76),Px(132));
    const int footer = Px(l.condensed ? 62 : compactMode ? 70 : 78);
    const int height = (std::min)(h-header-heroHeight-gap-footer,Px(420));
    const int bannerTop = header + (h-header-heroHeight-gap-footer-height)/2;
    const int top = bannerTop+heroHeight+gap;
    const int leftWidth = l.wide ? (width-gap)*58/100 : width;
    l.hero = Box(inset,bannerTop,width,heroHeight);
    l.paths = Box(inset,top,leftWidth,height);
    l.features = Box(inset+leftWidth+gap,top,width-leftWidth-gap,height);

    const int fieldH = Px(l.condensed ? 32 : compactMode ? 35 : 38);
    const int labelH = l.labelHeight = Px(compactMode ? 21 : 24);
    const int headH = l.titleHeight = Px(compactMode ? 25 : 30);
    const int checkH = Px(23);
    const int extra = (std::max)(0,height-headH-2*(labelH+fieldH)-checkH);
    const int space = (std::min)(extra/5,Px(34));
    l.sectionTop = top+(extra-3*space)/2;
    const int browse = Px(compactMode ? 62 : 72), editHeight = Px(compactMode ? 20 : 22);
    int y = l.sectionTop+headH+space;
    for (int i=0; i<2; ++i) {
        const int right = l.paths.right-pad;
        l.fields[i] = Box(inset+pad,y+labelH,leftWidth-2*pad-browse-Px(8),fieldH);
        RECT r = l.fields[i];
        Place(i ? g_hInstallPath : g_hPicoPath,Box(r.left+Px(10),r.top+(fieldH-editHeight)/2,
              r.right-r.left-Px(20),editHeight));
        Place(GetDlgItem(hwnd,i ? IDC_BROWSE_INST : IDC_BROWSE_PICO),Box(right-browse,r.top,browse,fieldH));
        y += fieldH+labelH+space;
    }
    const int debugX = inset+pad+Px(154), hintX = debugX+Px(118);
    Place(g_hDesktop,Box(inset+pad,y,Px(150),checkH));
    Place(g_hDebug,Box(debugX,y,Px(116),checkH));
    l.debugHint = Box(hintX,y,l.paths.right-pad-hintX,checkH);

    const int bw = Px(compactMode ? 78 : 112), bh = Px(compactMode ? 36 : 42);
    const int footerBottom = top+height+footer;
    const int by = footerBottom-(footer+bh)/2;
    const int installX = w-inset-bw, uninstallX = installX-Px(10)-bw;
    Place(GetDlgItem(hwnd,IDC_INSTALL), Box(installX,by,bw,bh));
    Place(GetDlgItem(hwnd,IDC_UNINSTALL), Box(uninstallX,by,bw,bh));
    const int statusWidth = uninstallX-inset-Px(14);
    const int statusH = Px(compactMode ? 35 : 40);
    Place(g_hStatus,Box(inset,footerBottom-(footer+statusH)/2,statusWidth,statusH));
    Place(progressBar,Box(inset,footerBottom-(footer-statusH)/2,statusWidth,Px(6)));
    InvalidateRect(hwnd,nullptr,FALSE);
}

static void FeatureIcon(Gdiplus::Graphics& g, int i, RECT r) {
    using namespace Gdiplus;
    const COLORREF fills[] = {RGB(227,241,233),RGB(231,239,249),RGB(250,239,219)};
    const COLORREF strokes[] = {kGreen,RGB(56,101,149),RGB(149,97,29)};
    Surface(g,r,Px(10),fills[i]);
    GraphicsState saved = g.Save();
    float scale = (r.right-r.left)/38.f;
    g.TranslateTransform(r.left+scale*7,r.top+scale*7);
    g.ScaleTransform(scale,scale);
    Pen p(Ink(strokes[i]),1.9f);
    p.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    p.SetLineJoin(LineJoinRound);
    if (i==0) {
        Point points[] = {{3,18},{9,11},{13,15},{21,5},{15,5}};
        g.DrawLines(&p,points,5);
        g.DrawLine(&p,21,5,21,11);
    } else if (i==1) {
        for (int j=0;j<4;++j) {
            g.DrawLine(&p,3,8,3,4);
            g.DrawLine(&p,3,4,7,4);
            g.TranslateTransform(24.f,0.f);
            g.RotateTransform(90.f);
        }
        Point points[] = {{7,13},{9,13},{11,8},{14,16},{16,12},{17,12}};
        g.DrawLines(&p,points,6);
    } else {
        g.DrawArc(&p,9,3,6,6,180,180);
        g.DrawArc(&p,9,9,6,6,0,180);
        g.DrawLine(&p,9,6,9,12);
        g.DrawLine(&p,15,6,15,12);
        g.DrawArc(&p,5,4,14,14,0,180);
        g.DrawLine(&p,12,18,12,21);
        g.DrawLine(&p,9,21,15,21);
    }
    g.Restore(saved);
}

static void PaintInstaller(HWND hwnd, HDC dc, RECT client) {
    using namespace Gdiplus;
    const auto& l = layout;
    if (!g_theme.dpi) return;
    const int pad = l.pad;
    const bool compact = g_theme.compact;
    const int left = l.paths.left+pad;
    const int right = l.features.left+pad;
    const int iconSize = Px(compact ? 30 : 36);
    const int rowTop = l.sectionTop+l.titleHeight;
    const int rowH = (l.paths.bottom-(l.sectionTop-l.paths.top)-rowTop)/3;
    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.Clear(Ink(kBg));
        if (!IsZoomed(hwnd)) Surface(g,client,Px(18),kBg,RGB(199,209,200));
        GraphicsPath rounded;
        RoundPath(rounded,l.hero,Px(compact ? 12 : 16));
        SolidBrush forest(Ink(RGB(16,75,64)));
        g.FillPath(&forest,&rounded);
        if (banner && banner->GetWidth() && banner->GetHeight()) {
            auto saved = g.Save();
            g.SetClip(&rounded);
            const int height = l.hero.bottom-l.hero.top;
            const int width = MulDiv(height,banner->GetWidth(),banner->GetHeight());
            const int x = (std::max)(int(l.hero.left)+(l.wide ? Px(375) : Px(220)),int(l.hero.right)-width);
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.DrawImage(banner,x,int(l.hero.top),width,height);
            g.Restore(saved);
        }
        Surface(g,l.paths,Px(16),kWhite,kBorder);
        for (int i=0;i<2;i++) {
            bool focus = GetFocus()==(i ? g_hInstallPath : g_hPicoPath);
            Surface(g,l.fields[i],Px(9),kField,focus ? kGreen : RGB(213,223,215));
        }
        if (l.wide) {
            Surface(g,l.features,Px(16),kWhite,kBorder);
            for(int i=0;i<3;++i)
                FeatureIcon(g,i,Box(right,rowTop+i*rowH+(rowH-iconSize)/2,iconSize,iconSize));
        }
    }
    const int brandX = Px(compact ? 14 : 24)+iconSize+Px(10);
    SIZE brandSize{};
    auto old = SelectObject(dc,g_theme.brand);
    constexpr wchar_t brand[] = L"PicoStreamingEnhance 3.02";
    GetTextExtentPoint32W(dc,brand,_countof(brand)-1,&brandSize);
    SelectObject(dc,old);
    Caption(dc,brand,Box(brandX,0,(std::min)(int(brandSize.cx)+Px(4),int(client.right)-brandX-Px(124)),l.header),g_theme.brand,kText);
    if (l.debugHint.right>l.debugHint.left)
        Caption(dc,l.debugHint.right-l.debugHint.left>=Px(110) ? L"桌面日志 · 512 KiB" : L"桌面日志",
                l.debugHint,g_theme.note,kMuted);
    int divider = brandX+brandSize.cx+Px(13);
    if (divider+Px(90)<client.right-Px(126)) {
        RECT line = Box(divider,(l.header-Px(18))/2,1,Px(18));
        SetDCBrushColor(dc,RGB(202,212,202));
        FillRect(dc,&line,(HBRUSH)GetStockObject(DC_BRUSH));
        Caption(dc,L"安装向导",Box(divider+Px(13),0,Px(84),l.header),g_theme.font,kMuted);
    }
    const int bannerX = l.hero.left+Px(compact ? 16 : 25);
    const int center = (l.hero.top+l.hero.bottom)/2;
    const int heroWidth = l.hero.right-bannerX;
    Caption(dc,L"设置完成后，无需后台常驻",Box(bannerX,center-Px(l.condensed ? 16 : 29),heroWidth,Px(32)),
            g_theme.title,kWhite);
    if (!l.condensed)
        Caption(dc,l.wide ? L"保存后即可关闭面板。下次连接串流，已保存的设置会自动生效。" :
                           L"保存后关闭面板，重连自动生效。",
                Box(bannerX,center+Px(5),heroWidth,Px(22)),g_theme.note,RGB(213,235,225));

    Caption(dc,L"安装位置",Box(left,l.sectionTop,Px(220),l.titleHeight),g_theme.heading,kText);
    for(int i=0;i<2;++i)
        Caption(dc,i ? L"设置面板安装目录" : L"PICO 串流服务目录",Box(left,l.fields[i].top-l.labelHeight-Px(2),
                l.paths.right-left-pad,l.labelHeight),g_theme.font,kText);
    if (!l.wide) return;
    Caption(dc,L"安装后可以做什么",Box(right,l.sectionTop,l.features.right-right-pad,l.titleHeight),g_theme.heading,kText);
    const wchar_t* names[] = {L"串流码率",L"自适应插帧",L"麦克风延迟守卫"};
    const wchar_t* notes[] = {L"分别设置 H.264、H.265 和 AV1 码率",L"根据游戏帧率自动开关插帧",L"清理语音积压，减少切换世界后的延迟"};
    for(int i=0;i<3;++i) {
        const int x = right+iconSize+Px(12), w = l.features.right-x-pad;
        const int y = rowTop+i*rowH+rowH/2;
        Caption(dc,names[i],Box(x,y-Px(22),w,Px(22)),g_theme.font,kText);
        Caption(dc,notes[i],Box(x,y,w,Px(22)),g_theme.note,kMuted);
    }
}

static void DrawAction(const DRAWITEMSTRUCT& item, bool primary, bool completion=false) {
    using namespace Gdiplus;
    int id = item.CtlID;
    bool window = id==IDC_CLOSE || id==IDC_MINIMIZE || id==IDC_MAXIMIZE;
    bool browse = id==IDC_BROWSE_PICO || id==IDC_BROWSE_INST;
    bool down = item.itemState & ODS_SELECTED, disabled = item.itemState & ODS_DISABLED;
    bool focus = (item.itemState & (ODS_FOCUS|ODS_NOFOCUSRECT)) == ODS_FOCUS;
    RECT r = item.rcItem;
    {
        Graphics g(item.hDC);
        g.Clear(Ink(browse ? kWhite : kBg));
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        if (window) {
            if (down || focus) Surface(g,r,Px(8),id==IDC_CLOSE ? RGB(247,227,222) : RGB(223,233,223));
            Pen p(Ink(disabled ? RGB(170,185,176) : kMuted), (std::max)(1.f,Px(16)/12.f));
            int x=r.right/2, y=r.bottom/2, s=Px(5);
            if(id==IDC_CLOSE) {
                g.DrawLine(&p,x-s,y-s,x+s,y+s);
                g.DrawLine(&p,x+s,y-s,x-s,y+s);
            } else if(id==IDC_MINIMIZE) g.DrawLine(&p,x-s,y,x+s,y);
            else if(IsZoomed(GetParent(item.hwndItem))) {
                int offset = Px(3);
                g.DrawRectangle(&p,x-s+offset,y-s,2*s-offset,2*s-offset);
                SolidBrush cover(Ink(kBg));
                g.FillRectangle(&cover,x-s,y-s+offset,2*s-offset,2*s-offset);
                g.DrawRectangle(&p,x-s,y-s+offset,2*s-offset,2*s-offset);
            } else g.DrawRectangle(&p,x-s,y-s,2*s,2*s);
            return;
        }
        COLORREF fill = primary ? (down ? RGB(11,80,63) : kGreen) : (down ? RGB(218,233,219) : RGB(232,240,231));
        if (disabled) fill = primary ? RGB(116,155,141) : RGB(239,243,238);
        Surface(g,r,completion ? r.bottom/2 : Px(11),fill,focus ? RGB(48,143,111) :
                (primary ? fill : RGB(195,214,200)));
    }
    wchar_t name[64]{};
    GetWindowTextW(item.hwndItem,name,_countof(name));
    Caption(item.hDC,name,r,(HFONT)SendMessageW(item.hwndItem,WM_GETFONT,0,0),
        primary ? kWhite : disabled ? kMuted : RGB(33,91,74),DT_CENTER);
}

struct LaunchTarget {
    const wchar_t* path;
    const wchar_t* directory;
};

static Theme dialogTheme;
static void ArrangeCompletion(HWND dlg, bool uninstall, const RECT* suggested=nullptr) {
    RECT area{},owner{};
    GetWindowRect(GetParent(dlg),&owner);
    if (suggested) owner=*suggested;
    area=UiWindow::WorkArea(MonitorFromRect(&owner,MONITOR_DEFAULTTONEAREST));
    // 完成对话框按自己的屏幕缩放。主窗口最大化时放大的字体不能直接套进小弹窗。
    const UINT dpi = GetDpiForWindow(dlg);
    dialogTheme.Resize(dpi,false);
    for (int id : {702,703,IDYES,IDOK})
        SendDlgItemMessageW(dlg,id,WM_SETFONT,(WPARAM)(id==702 ? dialogTheme.title : dialogTheme.font),TRUE);
    auto size = [dpi](int dip){ return UiWindow::Pixels(dip,dpi); };
    const int width=(std::min)(size(438),int(area.right-area.left));
    const int height=(std::min)(size(186),int(area.bottom-area.top));
    int x=std::clamp((owner.left+owner.right-width)/2,area.left,area.right-width);
    int y=std::clamp((owner.top+owner.bottom-height)/2,area.top,area.bottom-height);
    SetWindowPos(dlg,nullptr,x,y,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
    UiWindow::Shape(dlg,width,height);
    const int end=width-size(24), textX=size(82);
    Place(GetDlgItem(dlg,BadgeId),Box(size(24),size(25),size(42),size(42)));
    Place(GetDlgItem(dlg,702),Box(textX,size(23),end-textX,size(32)));
    Place(GetDlgItem(dlg,703),Box(textX,size(60),end-textX,size(54)));
    Place(GetDlgItem(dlg,IDOK),Box(end-size(82),height-size(59),size(82),size(36)));
    Place(GetDlgItem(dlg,IDYES),Box(end-size(202),height-size(59),size(110),size(36)));
    ShowWindow(GetDlgItem(dlg,IDYES),uninstall ? SW_HIDE : SW_SHOW);
}

static INT_PTR CALLBACK CompletionProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_INITDIALOG: {
        SetWindowLongPtrW(dlg,DWLP_USER,lp);
        const bool uninstall = !((LaunchTarget*)lp)->path;
        SetWindowTextW(dlg,uninstall ? L"PicoStreamingEnhance 卸载完成" : L"PicoStreamingEnhance 安装完成");
        SetDlgItemTextW(dlg,702,uninstall ? L"卸载完成" : L"安装完成");
        SetDlgItemTextW(dlg,703,uninstall ? L"已恢复原始串流组件。下次进虚拟世界见！" :
            L"现在就可以调整串流设置。\r\n保存后即可关闭面板，无需后台常驻。");
        if (operation.registrationWarning)
            SetDlgItemTextW(dlg,703,uninstall ? L"已恢复原版。请在 SteamVR 中检查自动启动项。" :
                L"已安装。自动启动注册未确认，请在启动 SteamVR 后重新打开面板。");
        else if (traceEnabled)
            SetDlgItemTextW(dlg,703,uninstall ? L"已恢复原始串流组件。桌面日志已保留，可自行删除。" :
                L"桌面日志已开启，最多保留 512 KiB。\r\n保存后即可关闭面板，无需后台常驻。");
        if (logWarning)
            SetDlgItemTextW(dlg,703,operation.registrationWarning ?
                L"部分日志写入失败，请检查桌面权限。\r\n请同时检查 SteamVR 自动启动项。" :
                L"部分日志写入失败，请检查桌面写入权限和文件占用情况。");
        ArrangeCompletion(dlg,uninstall);
        SetFocus(GetDlgItem(dlg,uninstall ? IDOK : IDYES));
        return FALSE;
    }
    case WM_DPICHANGED:
        if (auto target = (LaunchTarget*)GetWindowLongPtrW(dlg,DWLP_USER))
            ArrangeCompletion(dlg,!target->path,reinterpret_cast<RECT*>(lp));
        return TRUE;
    case WM_CTLCOLORDLG:
        return (INT_PTR)g_theme.bgBrush;
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp,GetDlgCtrlID((HWND)lp)==702 ? kText : kMuted);
        SetBkColor((HDC)wp,kBg);
        return (INT_PTR)g_theme.bgBrush;
    case WM_DRAWITEM: {
        auto item = (DRAWITEMSTRUCT*)lp;
        if (item->CtlID==BadgeId) DrawBadge(*item);
        else DrawAction(*item,item->CtlID==IDYES || !((LaunchTarget*)GetWindowLongPtrW(dlg,DWLP_USER))->path,true);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDYES) {
            auto target = (LaunchTarget*)GetWindowLongPtrW(dlg, DWLP_USER);
            if (!target->path) return TRUE;
            STARTUPINFOW startup = { sizeof(startup) };
            PROCESS_INFORMATION process = {};
            if (!CreateProcessW(target->path, NULL, NULL, NULL, FALSE, 0, NULL,
                                target->directory, &startup, &process)) {
                Trace(L"panel launch failed error=%lu", GetLastError());
                SetDlgItemTextW(dlg, 703, L"无法打开设置面板。请检查安装文件后重试。");
                return TRUE;
            }
            Trace(L"panel launched pid=%lu", process.dwProcessId);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        } else if (LOWORD(wp) != IDOK && LOWORD(wp) != IDCANCEL) {
            return FALSE;
        }
        EndDialog(dlg, IDOK);
        return TRUE;
    case WM_CLOSE:
        EndDialog(dlg, IDOK);
        return TRUE;
    }
    return FALSE;
}

static void ShowInstallComplete(HWND owner, const wchar_t* path, const wchar_t* directory) {
    LaunchTarget target = {path, directory};
    if (DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(700), owner,
                        CompletionProc, (LPARAM)&target) == IDOK) {
        DestroyWindow(owner);
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp) return 0;
        break;
    case WM_GETMINMAXINFO:
        UiWindow::SizeLimits(hwnd,*reinterpret_cast<MINMAXINFO*>(lp),460,370);
        return 0;
    case WM_NCHITTEST: {
        POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd,&p);
        RECT r;
        GetClientRect(hwnd,&r);
        if (!IsZoomed(hwnd)) {
            const int edge=Px(7);
            bool left=p.x<edge, right=p.x>=r.right-edge;
            if (p.y<edge) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (p.y>=r.bottom-edge) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            if (left || right) return left ? HTLEFT : HTRIGHT;
        }
        if (p.y<layout.header && p.x<r.right-Px(125)) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_CREATE: {
        installedDebug=pse::Enabled();
        SelectTrace(installedDebug);
        Trace(L"installer opened debug=%d",int(installedDebug));
        CreateControls(hwnd);
        wchar_t pico[MAX_PATH];
        DetectPicoPath(pico,MAX_PATH);
        SetWindowTextW(g_hPicoPath,pico);
        SetWindowTextW(g_hInstallPath,L"C:\\Program Files\\PicoStreamingEnhance");
        SetStatus(logWarning ? L"桌面日志写入失败，请检查权限和文件占用。" :
                  L"安装或卸载会重启串流服务，请先结束串流。");
        Arrange(hwnd);
        return 0;
    }
    case WM_TIMER:
        if (wp == BadgeTimer) {
            float t = (GetTickCount64() - badgeStart) / 900.f;
            if (t >= 1.f) { t = 1.f; KillTimer(hwnd, BadgeTimer); }
            badgeProgress = t * t * (3.f - 2.f * t);
            InvalidateRect(GetDlgItem(hwnd, BadgeId), NULL, FALSE);
        }
        return 0;
    case OperationFinished:
        if (wp) {
            SendMessageW(progressBar, PBM_SETPOS, 100, 0);
            SetStatus(operation.uninstall ? L"卸载完成。" : L"安装完成。");
            ShowInstallComplete(hwnd, operation.uninstall ? NULL : operation.executable, operation.directory);
        } else ShowWindow(progressBar, SW_HIDE);
        if (IsWindow(hwnd)) SetBusy(hwnd, false);
        return 0;
    case WM_CLOSE:
        if (!busy) DestroyWindow(hwnd);
        return 0;
    case WM_SIZE:
        if (wp!=SIZE_MINIMIZED) {
            UiWindow::Shape(hwnd,LOWORD(lp),HIWORD(lp));
            Arrange(hwnd);
            SetDlgItemTextW(hwnd,IDC_MAXIMIZE,IsZoomed(hwnd) ? L"还原" : L"最大化");
        }
        return 0;
    case WM_DPICHANGED:
        UiWindow::OnDpiChanged(hwnd,*reinterpret_cast<RECT*>(lp));
        Arrange(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PRINTCLIENT:
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC target = msg==WM_PAINT ? BeginPaint(hwnd,&ps) : (HDC)wp;
        RECT r;
        GetClientRect(hwnd,&r);
        HDC dc=CreateCompatibleDC(target);
        HBITMAP buffer=CreateCompatibleBitmap(target,r.right,r.bottom);
        if (dc && buffer) {
            auto old = SelectObject(dc,buffer);
            PaintInstaller(hwnd,dc,r);
            BitBlt(target,0,0,r.right,r.bottom,dc,0,0,SRCCOPY);
            SelectObject(dc,old);
        } else PaintInstaller(hwnd,target,r);
        if (buffer) DeleteObject(buffer);
        if (dc) DeleteDC(dc);
        if (msg==WM_PAINT) EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT: {
        HDC dc=(HDC)wp;
        HWND control=(HWND)lp;
        const bool edit=control==g_hPicoPath || control==g_hInstallPath;
        const bool white=control==g_hDesktop || control==g_hDebug;
        SetTextColor(dc,control==g_hStatus ? kMuted : kText);
        SetBkColor(dc,edit ? kField : white ? kWhite : kBg);
        return (LRESULT)(edit ? g_theme.editBrush : white ? GetStockObject(WHITE_BRUSH) : g_theme.bgBrush);
    }
    case WM_DRAWITEM: {
        auto& item=*reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (item.CtlID==BadgeId) DrawBadge(item);
        else DrawAction(item,item.CtlID==IDC_INSTALL);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wp)==IDC_MINIMIZE) { ShowWindow(hwnd,SW_MINIMIZE); return 0; }
        if (LOWORD(wp)==IDC_MAXIMIZE) { ShowWindow(hwnd,IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); return 0; }
        if (HIWORD(wp)==EN_SETFOCUS || HIWORD(wp)==EN_KILLFOCUS) {
            InvalidateRect(hwnd,&layout.fields[LOWORD(wp)==IDC_INSTALL_PATH],FALSE);
            return 0;
        }
        if (busy) return 0;
        switch (LOWORD(wp)) {
        case IDC_DEBUG_LOG:
            if (HIWORD(wp)==BN_CLICKED) {
                bool checked = SendMessageW(g_hDebug,BM_GETCHECK,0,0)==BST_CHECKED;
                if (!checked) Trace(L"installer logging disabled by user");
                SelectTrace(checked);
                if (checked) Trace(L"installer logging enabled by user");
                SetStatus(!checked ? L"安装后关闭调试日志，已有记录会保留。" :
                          logWarning ? L"桌面日志写入失败，请检查权限和文件占用。" :
                          L"桌面记录带时间的操作和运行状态，满 512 KiB 清理旧记录。");
            }
            return 0;
        case IDC_DESKTOP:
            Trace(L"shortcut selected=%d", int(SendMessageW(g_hDesktop,BM_GETCHECK,0,0)==BST_CHECKED));
            return 0;
        case IDC_BROWSE_PICO: BrowseDir(hwnd,g_hPicoPath); return 0;
        case IDC_BROWSE_INST: BrowseDir(hwnd,g_hInstallPath); return 0;
        case IDC_INSTALL: BeginOperation(hwnd,false); return 0;
        case IDC_UNINSTALL: BeginOperation(hwnd,true); return 0;
        case IDCANCEL:
        case IDC_CLOSE: DestroyWindow(hwnd); return 0;
        }
        return 0;
    case WM_DESTROY:
        Trace(L"installer closed");
        KillTimer(hwnd,BadgeTimer);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SingleInstance::Guard installerInstance;
    if(!installerInstance.Start(SingleInstance::Setup)) return 0;
    Gdiplus::GdiplusStartupInput graphicsInput;
    ULONG_PTR graphicsToken = 0;
    if (Gdiplus::GdiplusStartup(&graphicsToken,&graphicsInput,nullptr)!=Gdiplus::Ok) return 1;
    InitCommonControls();
    const HRESULT ole=OleInitialize(nullptr);
    LoadBanner();
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst,MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursor(nullptr,IDC_ARROW);
    wc.lpszClassName = SingleInstance::Setup.windowClass;
    RegisterClassW(&wc);
    RECT work=UiWindow::LaunchArea();
    HWND hwnd=CreateWindowExW(0,wc.lpszClassName,L"PicoStreamingEnhance 3.02 安装程序",
        WS_POPUP|WS_THICKFRAME|WS_MINIMIZEBOX|WS_MAXIMIZEBOX|WS_CLIPCHILDREN,
        work.left,work.top,1,1,nullptr,nullptr,hInst,nullptr);
    MSG msg{};
    if (hwnd) {
        UiWindow::Center(hwnd,work,916,530);
        DWORD corner=1;
        DwmSetWindowAttribute(hwnd,33,&corner,sizeof(corner));
        ShowWindow(hwnd,SW_SHOW);
        UpdateWindow(hwnd);
        while (GetMessageW(&msg,nullptr,0,0)>0) {
            if (IsDialogMessageW(hwnd,&msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    delete banner;
    if (bannerStream) bannerStream->Release();
    Gdiplus::GdiplusShutdown(graphicsToken);
    if (SUCCEEDED(ole)) OleUninitialize();
    return hwnd ? (int)msg.wParam : 1;
}
