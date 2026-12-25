// ============================================================================
//  PicoStreamingEnhance 设置面板 —— WebView2 宿主
//  UI 由 web/index.html（HTML/CSS/JS）渲染，
//  本程序负责：窗口、WebView2 初始化、ini 读写、服务重启、守卫状态推送。
//  需要管理员权限（写 C:\Program Files\Streaming Service\pico_bitrate.ini）
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <wrl.h>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <tlhelp32.h>
#include <wincrypt.h>
#include "../ui_window.h"
#include "../single_instance.h"
#include "../service_paths.h"
#include "../diagnostics.h"
#include "adaptive_asw.h"
#include "sdk/WebView2.h"
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "dwmapi.lib")

using namespace Microsoft::WRL;

static const wchar_t* INI_PATH = StreamingPaths::Config();
static const wchar_t* STATUS_PATH = StreamingPaths::Status();
static const wchar_t* SVC_NAME    = L"ps_service";

static ComPtr<ICoreWebView2Controller> g_ctrl;
static ComPtr<ICoreWebView2>           g_webview;
static HWND        g_hwnd = NULL;
static wchar_t     g_userData[MAX_PATH] = {0};
static std::wstring g_html;

// ---------------------------------------------------------------------------
// 字符串工具
// ---------------------------------------------------------------------------
static std::string W2U(const wchar_t* w) {
    if (!w) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, NULL, NULL);
    return s;
}

// 极简 JSON 取值（消息格式固定，够用）
static std::string JStr(const std::string& j, const char* key) {
    std::string pat = std::string("\"") + key + "\":";
    size_t p = j.find(pat);
    if (p == std::string::npos) return "";
    p += pat.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t')) p++;
    if (p < j.size() && j[p] == '"') {
        size_t e = j.find('"', p + 1);
        if (e == std::string::npos) return "";
        return j.substr(p + 1, e - p - 1);
    }
    size_t e = p;
    while (e < j.size() && j[e] != ',' && j[e] != '}') e++;
    return j.substr(p, e - p);
}
static int JInt(const std::string& j, const char* key) { return atoi(JStr(j, key).c_str()); }

// ---------------------------------------------------------------------------
// ini 读写
// ---------------------------------------------------------------------------
static int ReadIniInt(const wchar_t* sec, const wchar_t* key, int def) {
    return (int)GetPrivateProfileIntW(sec, key, def, INI_PATH);
}
static bool WriteIniInt(const wchar_t* sec, const wchar_t* key, int val) {
    wchar_t buf[32];
    _snwprintf_s(buf, _countof(buf), _TRUNCATE, L"%d", val);
    if (WritePrivateProfileStringW(sec, key, buf, INI_PATH)) return true;
    pse::Log(L"panel", L"ini.write failed section=%s key=%s error=%lu",sec,key,GetLastError());
    return false;
}
static void ReadIniStr(const wchar_t* sec, const wchar_t* key, const wchar_t* def,
                       wchar_t* out, int cap) {
    GetPrivateProfileStringW(sec, key, def, out, cap, INI_PATH);
}
static bool WriteIniStr(const wchar_t* sec, const wchar_t* key, const wchar_t* val) {
    if (WritePrivateProfileStringW(sec, key, val, INI_PATH)) return true;
    pse::Log(L"panel", L"ini.write failed section=%s key=%s error=%lu",sec,key,GetLastError());
    return false;
}

// ---------------------------------------------------------------------------
// 进程工具
// ---------------------------------------------------------------------------
static bool EnableDebugPrivilege() {
    HANDLE tok = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
        return false;
    TOKEN_PRIVILEGES tp = {0};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    bool ok = false;
    if (LookupPrivilegeValueW(NULL, SE_DEBUG_NAME, &tp.Privileges[0].Luid))
        ok = AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), NULL, NULL) != FALSE;
    CloseHandle(tok);
    return ok;
}
static int CountPsServer() {
    const auto server=StreamingPaths::ServerPath();
    int n = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile,L"ps_server.exe")) continue;
            HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pe.th32ProcessID);
            if(p) {
                if(StreamingPaths::MatchesServer(p,server)) ++n;
                CloseHandle(p);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return n;
}
static int KillPsServer() {
    const auto server=StreamingPaths::ServerPath();
    int killed = 0;
    EnableDebugPrivilege();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"ps_server.exe")) continue;
            HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
            if (!p) { EnableDebugPrivilege(); p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID); }
            if (p) { if (StreamingPaths::MatchesServer(p,server) && TerminateProcess(p, 0)) { WaitForSingleObject(p, 3000); killed++; } CloseHandle(p); }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return killed;
}

// ---------------------------------------------------------------------------
// 守卫状态
// ---------------------------------------------------------------------------
struct GuardStatus {
    bool ok;
    wchar_t state[32], err[32], device[256];
    unsigned long long audio_ms, uptime_s;
    unsigned bursts, max_burst_ms, opens;
};
static void CopyVal(wchar_t* dst, int cap, const wchar_t* p, const wchar_t* end) {
    int n = 0;
    while (p < end && *p && *p != L'\r' && *p != L'\n' && n < cap - 1) dst[n++] = *p++;
    dst[n] = 0;
}
static bool ReadGuardStatus(GuardStatus* gs) {
    ZeroMemory(gs, sizeof(*gs));
    HANDLE f = CreateFileW(STATUS_PATH, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    wchar_t buf[4096] = {0};
    DWORD rd = 0;
    ReadFile(f, buf, (DWORD)(sizeof(buf) - sizeof(wchar_t)), &rd, NULL);
    CloseHandle(f);
    const wchar_t* p = buf;
    if (*p == 0xFEFF) p++;
    while (*p) {
        const wchar_t* eol = p;
        while (*eol && *eol != L'\r' && *eol != L'\n') eol++;
        const wchar_t* eq = p;
        while (eq < eol && *eq != L'=') eq++;
        if (eq < eol) {
            const wchar_t* v = eq + 1;
            if (!wcsncmp(p, L"state=", 6))        CopyVal(gs->state, 32, v, eol);
            else if (!wcsncmp(p, L"err=", 4))     CopyVal(gs->err, 32, v, eol);
            else if (!wcsncmp(p, L"device=", 7))  CopyVal(gs->device, 256, v, eol);
            else if (!wcsncmp(p, L"audio_ms=", 9))   gs->audio_ms = _wtoi64(v);
            else if (!wcsncmp(p, L"uptime_s=", 9))   gs->uptime_s = _wtoi64(v);
            else if (!wcsncmp(p, L"bursts=", 7))     gs->bursts = (unsigned)_wtoi(v);
            else if (!wcsncmp(p, L"max_burst_ms=", 13)) gs->max_burst_ms = (unsigned)_wtoi(v);
            else if (!wcsncmp(p, L"opens=", 6))      gs->opens = (unsigned)_wtoi(v);
        }
        p = eol;
        while (*p == L'\r' || *p == L'\n') p++;
    }
    gs->ok = true;
    return true;
}

// ---------------------------------------------------------------------------
// 与 JS 通信
// ---------------------------------------------------------------------------
static void PostJson(const std::string& json) {
    if (!g_webview) return;
    int n = MultiByteToWideChar(CP_UTF8, 0, json.c_str(), -1, NULL, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, json.c_str(), -1, &w[0], n);
    HRESULT hr=g_webview->PostWebMessageAsJson(w.c_str());
    if (FAILED(hr)) pse::Log(L"panel",L"webview.post failed hr=0x%08lX",hr);
}
static void Toast(const char* msg) {
    // 这里只记录程序内置反馈，不记录 WebView 消息、设备名或配置原文。
    wchar_t label[256]{};
    if (pse::Enabled() && MultiByteToWideChar(CP_UTF8,0,msg,-1,label,_countof(label)))
        pse::Log(L"panel",L"feedback=%s",label);
    PostJson(std::string("{\"type\":\"toast\",\"msg\":\"") + msg + "\"}");
}

static void PushAswConfig(){
    auto s=LoadAsw(); char msg[160];
    sprintf_s(msg,"{\"type\":\"aswConfig\",\"enabled\":%d,\"unlock\":%d,\"enter\":%d,\"exit\":%d,\"hold\":%d}",s.enabled,DriverUnlockEnabled(),s.enterFps,s.exitFps,s.holdSeconds);
    PostJson(msg);
}
static void ChangeAsw(const std::string& msg){
    auto saved=LoadAsw();
    AswSettings s={JInt(msg,"enabled")==1,JInt(msg,"enter"),JInt(msg,"exit"),JInt(msg,"hold")};
    pse::Log(L"panel",L"asw.request enabled=%d enter=%d exit=%d hold_s=%d",s.enabled,s.enterFps,s.exitFps,s.holdSeconds);
    if(s.enabled && !DriverUnlockEnabled()){Toast("请先开启 45 帧解锁");PushAswConfig();return;}
    if(!s.enabled && !ValidAsw(s)){s=saved;s.enabled=false;}
    if(!ValidAsw(s)){Toast("请检查阈值：进入值应小于或等于退出值，稳定时间为 1–60 秒");PushAswConfig();return;}
    wchar_t section[160];
    int end=swprintf_s(section,L"Enabled=%d%cEnterFPS=%d%cExitFPS=%d%cHoldSeconds=%d%cRulesVersion=2%c",s.enabled,0,s.enterFps,0,s.exitFps,0,s.holdSeconds,0,0);
    if(end<0 || !WritePrivateProfileSectionW(L"AdaptiveASW",section,INI_PATH)){

        Toast("无法保存自动插帧设置，请检查安装路径及写入权限");PushAswConfig();return;
    }
    pse::Log(L"panel",L"asw.saved enabled=%d enter=%d exit=%d hold_s=%d",s.enabled,s.enterFps,s.exitFps,s.holdSeconds);
    if(!RegisterAdaptiveAsw(DriverUnlockEnabled())) Toast("设置已保存。SteamVR 自动启动注册失败，请启动 SteamVR 后重新开关此功能");
    PushAswConfig();
}
static void ChangeDriverUnlock(bool enabled) {
    pse::Log(L"panel",L"driverUnlock.request enabled=%d",enabled);
    if(!enabled && !WritePrivateProfileStringW(L"AdaptiveASW",L"Enabled",L"0",INI_PATH)) {
        Toast("无法关闭自适应插帧");PushAswConfig();return;
    }
    if(!WritePrivateProfileStringW(L"Fps",L"ExperimentalDriverUnlock",enabled?L"1":L"0",INI_PATH)) {
        Toast("无法保存帧率解锁配置");PushAswConfig();return;
    }
    if(RegisterAdaptiveAsw(enabled)) Toast("设置已保存。首次切换请应用并重启串流服务");
    else Toast("启动注册失败，启动 SteamVR 后重新开关帧率解锁");
    PushAswConfig();
}
static void EnableNativeMode() {
    pse::Log(L"panel",L"native.request");
    if(!WritePrivateProfileStringW(L"AdaptiveASW",L"Enabled",L"0",INI_PATH)) {
        Toast("无法关闭自动切换，请检查配置写入权限");return;
    }
    RegisterAdaptiveAsw(DriverUnlockEnabled());
    PushAswConfig();

    wchar_t self[32768];
    DWORD length=GetModuleFileNameW(NULL,self,_countof(self));
    bool off=false;
    if(length && length<_countof(self)) {
        std::wstring args=L"\""+std::wstring(self)+L"\" --native-asw";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        if(CreateProcessW(self,args.data(),NULL,NULL,FALSE,CREATE_NO_WINDOW,NULL,NULL,&startup,&process)){
            DWORD result=1;
            if(WaitForSingleObject(process.hProcess,12000)==WAIT_OBJECT_0)
                GetExitCodeProcess(process.hProcess,&result);
            off=result==0;
            CloseHandle(process.hThread);CloseHandle(process.hProcess);
        }
    }
    pse::Log(L"panel",L"native.done asw_off_confirmed=%d",off);
    Toast(off?"原生模式：PICO 插帧已关闭":"自动切换已停止。请恢复 PICO 互联窗口，再试一次");
}
// 手动标记只读磁盘上的有效设置，不保存面板中的草稿，也不刷新输入框。
static void LogSnapshot() {
    auto s=LoadAsw();
    pse::Log(L"panel",L"config ini_present=%d h264=%d h265=%d av1=%d cap=%d encode2160=%d mic=%d threshold_ms=%d unlock=%d adaptive=%d enter=%d exit=%d hold_s=%d",
        GetFileAttributesW(INI_PATH)!=INVALID_FILE_ATTRIBUTES,
        ReadIniInt(L"Bitrate",L"H264_Mbps",0),ReadIniInt(L"Bitrate",L"H265_Mbps",250),
        ReadIniInt(L"Bitrate",L"AV1_Mbps",250),ReadIniInt(L"Bitrate",L"MaxCap_Mbps",500),
        ReadIniInt(L"Bitrate",L"Encode2160",0)==1,
        ReadIniInt(L"MicGuard",L"Enable",1),ReadIniInt(L"MicGuard",L"FlushThresholdMs",0),
        DriverUnlockEnabled(),s.enabled,s.enterFps,s.exitFps,s.holdSeconds);
}
static void PushConfig() {
    int h264 = ReadIniInt(L"Bitrate", L"H264_Mbps", 0);
    int h265 = ReadIniInt(L"Bitrate", L"H265_Mbps", 250);
    int av1  = ReadIniInt(L"Bitrate", L"AV1_Mbps", 250);
    int cap  = ReadIniInt(L"Bitrate", L"MaxCap_Mbps", 500);
    int encode2160 = ReadIniInt(L"Bitrate", L"Encode2160", 0) == 1;
    int mic  = ReadIniInt(L"MicGuard", L"Enable", 1);
    int threshold = ReadIniInt(L"MicGuard", L"FlushThresholdMs", 0);
    PushAswConfig();
    wchar_t dev[128] = {0};
    ReadIniStr(L"MicGuard", L"DeviceMatch", L"PicoStreamingMicrophone", dev, _countof(dev));
    char json[1024];
    sprintf_s(json, "{\"type\":\"config\",\"h264\":%d,\"h265\":%d,\"av1\":%d,\"cap\":%d,\"encode2160\":%d,\"threshold\":%d,\"mic\":%d,\"dev\":\"%s\"}",
              h264, h265, av1, cap, encode2160, threshold, mic, W2U(dev).c_str());
    PostJson(json);
}

static void PushStatus(bool force=false) {
    static int diagnostics=-1;
    int enabled=pse::Enabled();
    if ((force || diagnostics!=enabled) && g_webview) {
        diagnostics=enabled;
        PostJson(enabled ? "{\"type\":\"diagnostics\",\"enabled\":true}" :
                           "{\"type\":\"diagnostics\",\"enabled\":false}");
        if (enabled) { LogSnapshot(); force=true; }
    }
    PostJson(std::string("{\"type\":\"aswStatus\",\"text\":\"")+AdaptiveAswStatus()+"\"}");
    int procs = CountPsServer();
    int mic = ReadIniInt(L"MicGuard", L"Enable", 1);
    GuardStatus gs{};
    bool guard=procs==1 && mic && ReadGuardStatus(&gs);
    if (enabled) {
        // 周期状态只记变化或心跳，避免 1.5 秒刷新过快挤掉问题发生前的记录。
        static int lastProcs=-1,lastMic=-1,lastGuard=-1;
        static ULONGLONG lastTick=0;
        auto now=GetTickCount64();
        int state=!guard ? 0 : !wcscmp(gs.state,L"ok") ? 1 : !wcscmp(gs.state,L"no_device") ? 2 : 3;
        if (force || procs!=lastProcs || mic!=lastMic || state!=lastGuard || now-lastTick>=30000) {
            const wchar_t* states[]={L"unavailable",L"ok",L"no_device",L"error"};
            pse::Log(L"panel",L"status ps_server=%d mic=%d guard=%s uptime_s=%llu audio_ms=%llu bursts=%u max_ms=%u opens=%u",
                procs,mic,states[state],gs.uptime_s,gs.audio_ms,gs.bursts,gs.max_burst_ms,gs.opens);
            lastProcs=procs; lastMic=mic; lastGuard=state; lastTick=now;
        }
    }
    char json[2048];
    sprintf_s(json, "{\"type\":\"service\",\"count\":%d}", procs);
    PostJson(json);
    if (procs > 1) {
        sprintf_s(json,
            "{\"type\":\"status\",\"state\":\"warn\",\"text\":\"检测到 %d 个 ps_server 同时运行，会抢同一路虚拟麦克风导致无声。请点「应用并重启服务」清理。\"}",
            procs);
        PostJson(json);
        return;
    }
    if (!mic) {
        PostJson("{\"type\":\"status\",\"state\":\"off\",\"text\":\"守卫已关闭。打开开关并保存后生效。\"}");
        return;
    }
    if (!procs) {
        PostJson("{\"type\":\"status\",\"state\":\"none\",\"text\":\"等待串流服务启动\"}");
        return;
    }
    if (!guard) {
        PostJson("{\"type\":\"status\",\"state\":\"none\",\"text\":\"守卫尚未运行，请确认已安装新版 ps_common.dll 并重启服务\"}");
        return;
    }
    if (!wcscmp(gs.state, L"ok")) {
        unsigned long long sec = gs.audio_ms / 1000ULL;
        sprintf_s(json,
            "{\"type\":\"status\",\"state\":\"ok\",\"text\":\"运行 %llu 分 %llu 秒 · 已处理 %llu 秒音频\\n已清理 %u 次积压，最长 %u ms\"}",
            gs.uptime_s / 60, gs.uptime_s % 60, sec, gs.bursts, gs.max_burst_ms);
    } else if (!wcscmp(gs.state, L"no_device")) {
        PostJson("{\"type\":\"status\",\"state\":\"no_device\",\"text\":\"等待设备 —— 头显未连接或 PICO 互联未启动，设备出现后会自动接管\"}");
    } else {
        sprintf_s(json, "{\"type\":\"status\",\"state\":\"warn\",\"text\":\"守卫异常（%s），可尝试重启服务\"}", W2U(gs.err).c_str());
    }
    PostJson(json);
}

// ---------------------------------------------------------------------------
// 保存 / 重启服务
// ---------------------------------------------------------------------------
static bool SaveFromMsg(const std::string& s, bool restart) {
    int h264 = JInt(s, "h264"), h265 = JInt(s, "h265"), av1 = JInt(s, "av1"), cap = JInt(s, "cap");
    int mic  = JInt(s, "mic");
    bool was2160 = ReadIniInt(L"Bitrate",L"Encode2160",0)==1;
    int encode2160 = JInt(s, "encode2160") == 1;
    pse::Log(L"panel",L"save.request restart=%d h264=%d h265=%d av1=%d cap=%d encode2160=%d mic=%d threshold_ms=%d",
        restart,h264,h265,av1,cap,encode2160,mic,JInt(s,"threshold"));
    std::string dev = JStr(s, "dev");
    if (dev.empty()) dev = "PicoStreamingMicrophone";
    if (h264 < 0 || h265 < 0 || av1 < 0 || cap < 0) { Toast("码率不能为负数"); return false; }
    if (cap > 0 && (h264 > cap || h265 > cap || av1 > cap)) { Toast("单个编码器码率不能超过总上限"); return false; }

    bool saved=WriteIniInt(L"Bitrate", L"EnableOverride", 1);
    saved &= WriteIniInt(L"Bitrate", L"H264_Mbps", h264);
    saved &= WriteIniInt(L"Bitrate", L"H265_Mbps", h265);
    saved &= WriteIniInt(L"Bitrate", L"AV1_Mbps", av1);
    saved &= WriteIniInt(L"Bitrate", L"MaxCap_Mbps", cap);
    saved &= WriteIniInt(L"Bitrate", L"Encode2160", encode2160);
    saved &= WriteIniInt(L"Bitrate", L"LogLevel", 1);
    saved &= WriteIniInt(L"MicGuard", L"Enable", mic);
    int threshold = JInt(s, "threshold");
    if (threshold < 0) threshold = 0;
    if (threshold > 1000) threshold = 1000;
    saved &= WriteIniInt(L"MicGuard", L"FlushThresholdMs", threshold);
    saved &= WriteIniInt(L"Fps", L"EnableUnlock", 0);
    int n = MultiByteToWideChar(CP_UTF8, 0, dev.c_str(), -1, NULL, 0);
    std::wstring wdev(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, dev.c_str(), -1, &wdev[0], n);
    saved &= WriteIniStr(L"MicGuard", L"DeviceMatch", wdev.c_str());
    if (!saved) { Toast("部分配置未写入，请检查安装路径和写入权限后重新保存"); return false; }
    pse::Log(L"panel", L"save.done");

    if (!restart) { Toast(was2160!=bool(encode2160) ? "编码分辨率已保存，请点应用并重启服务" : av1 > 400 ? "已保存（AV1 超过 400，可能卡顿）" : "已保存（重新串流后生效）"); PushStatus(); return true; }

    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm) { Toast("无法打开服务管理器（需管理员权限）"); return false; }
    SC_HANDLE svc = OpenServiceW(scm, SVC_NAME, SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) { Toast("未找到 ps_service"); CloseServiceHandle(scm); return false; }
    SERVICE_STATUS st;
    BOOL stopped=ControlService(svc, SERVICE_CONTROL_STOP, &st);
    pse::Log(L"panel",L"service.stop requested=%d error=%lu",stopped,stopped?0UL:GetLastError());
    for (int i = 0; i < 30; i++) {
        if (!QueryServiceStatus(svc, &st)) break;
        if (st.dwCurrentState == SERVICE_STOPPED) break;
        Sleep(500);
    }
    int killed=KillPsServer();
    pse::Log(L"panel",L"service.cleanup terminated=%d",killed);
    Sleep(300);
    BOOL started=StartServiceW(svc, 0, NULL);
    pse::Log(L"panel",L"service.start requested=%d error=%lu",started,started?0UL:GetLastError());
    for (int i = 0; i < 24; i++) { Sleep(500); if (CountPsServer() > 0) break; }
    Sleep(1200);
    int now = CountPsServer();
    pse::Log(L"panel",L"service.restart ps_server=%d",now);
    if (now == 1) Toast("已重启服务，配置生效");
    else if (now == 0) Toast("服务已启动，但未见 ps_server");
    else Toast("仍有多个 ps_server，请再试一次");
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    PushStatus();
    return true;
}

// ---------------------------------------------------------------------------
// WebView2 回调
// ---------------------------------------------------------------------------
static void PushWindowState() {
    PostJson(IsZoomed(g_hwnd) ? "{\"type\":\"window\",\"maximized\":true}" :
                                "{\"type\":\"window\",\"maximized\":false}");
}

class MsgHandler : public ICoreWebView2WebMessageReceivedEventHandler {
    ULONG ref_ = 1;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override { *ppv = this; AddRef(); return S_OK; }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&ref_); }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        LPWSTR raw = nullptr;
        if (FAILED(args->get_WebMessageAsJson(&raw)) || !raw) return S_OK;
        std::string s = W2U(raw);
        CoTaskMemFree(raw);
        std::string cmd = JStr(s, "cmd");
        if (cmd == "ready") {
            pse::Log(L"panel",L"webview.ready");
            PushConfig(); PushStatus(true); PushWindowState();
        }
        else if (cmd=="markIssue" || cmd=="showLog") {
            if (!pse::Enabled()) Toast("请先在安装器中勾选安装调试版本");
            else if (cmd=="markIssue") {
                if (pse::Log(L"panel",L"=== USER_MARK 标记问题时刻 ===")) {
                    PushStatus(true);
                    Toast("已标记问题时刻，并记录当前配置和运行状态");
                } else Toast("无法写入桌面日志，请检查文件占用或写入权限");
            } else {
                switch(pse::ShowLog()) {
                    case pse::LogView::Ok: break;
                    case pse::LogView::Disabled: Toast("请在安装器中启用调试版本"); break;
                    case pse::LogView::Desktop: Toast("无法读取当前登录用户的桌面，请检查资源管理器是否运行"); break;
                    case pse::LogView::Missing: Toast("创建桌面日志失败，请检查桌面写入权限"); break;
                    case pse::LogView::ReadOnly: Toast("已定位文件，但无法写入。请检查文件占用或同名文件"); break;
                    case pse::LogView::Access: Toast("无法访问日志，请检查桌面的同名文件、文件夹或链接"); break;
                    case pse::LogView::Explorer: Toast("资源管理器未能打开，请在桌面查看 PicoStreamingEnhance.log"); break;
                }
            }
            PostJson("{\"type\":\"operationFinished\"}");
        }
        else if (cmd == "adaptiveAsw" || cmd == "driverUnlock" || cmd == "nativeAsw" || cmd == "save" || cmd == "restart") {
            ULONGLONG begin=GetTickCount64();
            if (cmd == "adaptiveAsw") ChangeAsw(s);
            else if(cmd == "driverUnlock") ChangeDriverUnlock(JInt(s,"enabled")==1);
            else if(cmd == "nativeAsw") EnableNativeMode();
            else SaveFromMsg(s, cmd == "restart");
            pse::Log(L"panel",L"operation.finished elapsed_ms=%llu",GetTickCount64()-begin);
            PostJson("{\"type\":\"operationFinished\"}");
        }
        else if (cmd == "drag") {
            ReleaseCapture();
            SendMessageW(g_hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }
        else if (cmd == "resize") {
            std::string edge = JStr(s, "edge");
            int ht = HTLEFT;
            if      (edge == "right")       ht = HTRIGHT;
            else if (edge == "top")         ht = HTTOP;
            else if (edge == "bottom")      ht = HTBOTTOM;
            else if (edge == "topleft")     ht = HTTOPLEFT;
            else if (edge == "topright")    ht = HTTOPRIGHT;
            else if (edge == "bottomleft")  ht = HTBOTTOMLEFT;
            else if (edge == "bottomright") ht = HTBOTTOMRIGHT;
            ReleaseCapture();
            SendMessageW(g_hwnd, WM_NCLBUTTONDOWN, ht, 0);
        }
        else if (cmd == "minimize") { pse::Log(L"panel",L"window.minimize"); ShowWindow(g_hwnd, SW_MINIMIZE); }
        else if (cmd == "maximize") { pse::Log(L"panel",L"window.maximize new=%d",!IsZoomed(g_hwnd)); ShowWindow(g_hwnd, IsZoomed(g_hwnd) ? SW_RESTORE : SW_MAXIMIZE); }
        else if (cmd == "close") DestroyWindow(g_hwnd);
        return S_OK;
    }
};

static void LoadHtml() {
    HRSRC h = FindResourceW(NULL, MAKEINTRESOURCEW(200), MAKEINTRESOURCEW(10));
    if (!h) { pse::Log(L"panel",L"html.resource missing"); g_html = L"<h1 style='font-family:sans-serif'>HTML resource missing</h1>"; return; }
    DWORD sz = SizeofResource(NULL, h);
    const char* p = (const char*)LockResource(LoadResource(NULL, h));
    int n = MultiByteToWideChar(CP_UTF8, 0, p, sz, NULL, 0);
    g_html.assign(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, p, sz, &g_html[0], n);

    // NavigateToString 没有本地文件基址，直接嵌入与安装器共用的横幅。
    const std::wstring source = L"../../stream-horizon.png";
    const size_t offset = g_html.find(source);
    HRSRC art = FindResourceW(NULL, MAKEINTRESOURCEW(201), RT_RCDATA);
    if (offset == std::wstring::npos || !art) return;
    auto bytes = static_cast<const BYTE*>(LockResource(LoadResource(NULL, art)));
    const DWORD length = SizeofResource(NULL, art);
    const DWORD format = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    DWORD size = 0;
    if (bytes && CryptBinaryToStringW(bytes, length, format, nullptr, &size)) {
        std::wstring encoded(size, L'\0');
        if (CryptBinaryToStringW(bytes, length, format, encoded.data(), &size)) {
            encoded.resize(wcslen(encoded.c_str()));
            g_html.replace(offset, source.size(), L"data:image/png;base64," + encoded);
        }
    }
}

static HRESULT OnControllerCreated(HRESULT hr, ICoreWebView2Controller* ctrl) {
    pse::Log(L"panel",L"webview.controller hr=0x%08lX present=%d",hr,ctrl!=nullptr);
    if (FAILED(hr) || !ctrl) return hr;
    g_ctrl = ctrl;
    g_ctrl->get_CoreWebView2(&g_webview);
    if (!g_webview) return E_FAIL;

    RECT rc; GetClientRect(g_hwnd, &rc);
    g_ctrl->put_Bounds(rc);

    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(g_webview->get_Settings(&settings)) && settings) {
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
    }
    ComPtr<ICoreWebView2Controller2> c2;
    if (SUCCEEDED(g_ctrl.As(&c2)) && c2) {
        COREWEBVIEW2_COLOR bg = { 255, 245, 246, 241 };
        c2->put_DefaultBackgroundColor(bg);
    }

    EventRegistrationToken tok;
    g_webview->add_WebMessageReceived(new MsgHandler(), &tok);

    LoadHtml();
    HRESULT result=g_webview->NavigateToString(g_html.c_str());
    if (FAILED(result)) pse::Log(L"panel",L"webview.navigate failed hr=0x%08lX",result);
    return S_OK;
}

static HRESULT OnEnvCreated(HRESULT hr, ICoreWebView2Environment* env) {
    pse::Log(L"panel",L"webview.environment hr=0x%08lX present=%d",hr,env!=nullptr);
    if (FAILED(hr) || !env) {
        MessageBoxW(g_hwnd, L"WebView2 初始化失败。\n请确认已安装 Microsoft Edge WebView2 Runtime。",
                    L"PicoStreamingEnhance", MB_ICONERROR);
        return hr;
    }
    env->CreateCoreWebView2Controller(g_hwnd,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [](HRESULT hr2, ICoreWebView2Controller* c) -> HRESULT {
                return OnControllerCreated(hr2, c);
            }).Get());
    return S_OK;
}

// ---------------------------------------------------------------------------
// 窗口
// ---------------------------------------------------------------------------
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCCALCSIZE:
        // WS_THICKFRAME 的边框不可见（去掉灰色边框，只留 DWM 圆角 + HTML 圆角）
        if (wp) return 0;
        break;
    case WM_GETMINMAXINFO:
        UiWindow::SizeLimits(hwnd, *reinterpret_cast<MINMAXINFO*>(lp), 432, 398);
        return 0;
    case WM_DPICHANGED:
        UiWindow::OnDpiChanged(hwnd, *reinterpret_cast<RECT*>(lp));
        if (g_ctrl) g_ctrl->NotifyParentWindowPositionChanged();
        return 0;
    case WM_MOVE:
        if (g_ctrl) g_ctrl->NotifyParentWindowPositionChanged();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        {
            if (wp == SIZE_MINIMIZED) return 0;
            UiWindow::Shape(hwnd, LOWORD(lp), HIWORD(lp));
            if (g_ctrl) {
                RECT rc; GetClientRect(hwnd, &rc);
                g_ctrl->put_Bounds(rc);
                PushWindowState();
            }
        }
        return 0;
    case WM_TIMER:
        if (wp == 1) {
            // 保底：确保 WebView2 始终填满客户区（个别缩放场景 WM_SIZE 可能漏掉）
            if (g_ctrl) {
                RECT rc; GetClientRect(hwnd, &rc);
                g_ctrl->put_Bounds(rc);
            }
            PushStatus();
            return 0;
        }
        break;
    case WM_DESTROY:
        pse::Log(L"panel",L"window.destroy");
        KillTimer(hwnd, 1);
        if (g_ctrl) g_ctrl->Close();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR args, int) {
    // DPI aware（WebView2 需要）
    typedef HRESULT(WINAPI* PFN_SetCtx)(HANDLE);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        auto p = (PFN_SetCtx)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
        if (p) p((HANDLE)-4);
    }
    pse::Log(L"panel",L"process.start helper=%d",args && *args!=0);
    if (!wcscmp(args,L"--adaptive-asw")) return RunAdaptiveAsw();
    if (!wcscmp(args,L"--native-asw")) return TogglePicoAsw(true,true);
    constexpr wchar_t togglePrefix[]=L"--toggle-adaptive-asw";
    if(!wcsncmp(args,togglePrefix,_countof(togglePrefix)-1)) {
        if(!wcscmp(args,L"--toggle-adaptive-asw 0")) return TogglePicoAsw(false);
        if(!wcscmp(args,L"--toggle-adaptive-asw 1")) return TogglePicoAsw(true);
        return 1;
    }
    bool registerAsw=!wcscmp(args,L"--register-adaptive-asw");
    bool unregisterAsw=!wcscmp(args,L"--unregister-adaptive-asw");
    bool applyAsw=!wcscmp(args,L"--apply-adaptive-asw-registration");
    bool removeAsw=!wcscmp(args,L"--remove-adaptive-asw-registration");
    if(registerAsw || unregisterAsw || applyAsw || removeAsw) {
        HRESULT apartment=CoInitializeEx(NULL,COINIT_APARTMENTTHREADED);
        if(FAILED(apartment)) {pse::Log(L"asw",L"register.com failed hr=0x%08lX",apartment);return 1;}
        bool ok=applyAsw || removeAsw ? ApplyAdaptiveAswRegistration(applyAsw) :
                RegisterAdaptiveAsw(registerAsw && DriverUnlockEnabled());
        CoUninitialize();
        pse::Log(L"asw",L"register.helper apply=%d enable=%d ok=%d",applyAsw||removeAsw,applyAsw||registerAsw,ok);
        return ok ? 0 : 1;
    }
    HANDLE token=NULL;
    TOKEN_ELEVATION elevation{};
    DWORD read=0;
    if(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)) {
        GetTokenInformation(token,TokenElevation,&elevation,sizeof(elevation),&read);
        CloseHandle(token);
    }
    if(!elevation.TokenIsElevated) {
        if(SingleInstance::AlreadyRunning(SingleInstance::Panel)) {
            pse::Log(L"panel",L"instance.already_running");
            SingleInstance::Notify(SingleInstance::Panel);
            return 0;
        }
        wchar_t self[32768];
        GetModuleFileNameW(NULL,self,_countof(self));
        bool launched=(INT_PTR)ShellExecuteW(NULL,L"runas",self,NULL,NULL,SW_SHOWNORMAL)>32;
        pse::Log(L"panel",L"elevation launched=%d error=%lu",launched,launched?0UL:GetLastError());
        return launched ? 0 : 1;
    }
    SingleInstance::Guard panelInstance;
    if(!panelInstance.Start(SingleInstance::Panel)) {pse::Log(L"panel",L"instance.unavailable");return 0;}
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    {
        wchar_t* lad = nullptr;
        size_t sz = 0;
        _wdupenv_s(&lad, &sz, L"LOCALAPPDATA");
        if (lad) {
            _snwprintf_s(g_userData, _countof(g_userData), _TRUNCATE,
                         L"%s\\PicoStreamingEnhance\\WebView2", lad);
            free(lad);
        } else {
            wcscpy_s(g_userData, L"C:\\Windows\\Temp\\PicoStreamingEnhanceWebView2");
        }
    }

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = SingleInstance::Panel.windowClass;
    RegisterClassW(&wc);

    RECT work = UiWindow::LaunchArea();
    g_hwnd = CreateWindowExW(0, wc.lpszClassName,
        L"PICO 串流设置 · PicoStreamingEnhance 3.02",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX,
        work.left, work.top, 1, 1,
        NULL, NULL, hInst, NULL);
    if (!g_hwnd) {pse::Log(L"panel",L"window.create failed error=%lu",GetLastError());return 1;}

    UiWindow::Center(g_hwnd, work, 1140, 638);
    // 圆角由窗口裁切，避免系统再套一层边框。
    DWORD corner = 1;  // DWMWCP_DONOTROUND
    DwmSetWindowAttribute(g_hwnd, 33, &corner, sizeof(corner));

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    HRESULT webHr=CreateCoreWebView2EnvironmentWithOptions(NULL, g_userData, NULL,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
                return OnEnvCreated(hr, env);
            }).Get());

    if (FAILED(webHr)) OnEnvCreated(webHr,nullptr);
    if(DriverUnlockEnabled()) RegisterAdaptiveAsw(true);
    SetTimer(g_hwnd, 1, 1500, NULL);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    pse::Log(L"panel",L"process.exit code=%d",(int)msg.wParam);
    return (int)msg.wParam;
}
