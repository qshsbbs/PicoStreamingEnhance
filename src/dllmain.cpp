// ============================================================================
//  PICO Connect 串流修复代理 DLL  (ps_common.dll proxy)
// ----------------------------------------------------------------------------
//  一个代理 DLL，两项独立功能，互不干扰：
//
//  【A】码率解锁（沿用 PicoBitrateUnlock v1.0.0）
//       ps_server.exe 通过 ps_common.dll 的 VideoCodecConfig 访问器读写码率，
//       本 DLL 保留旧版 483 项并扩展至 602 项，处理 4 个码率和 3 个帧率
//       访问器，按 codec 类型 + 同目录 pico_bitrate.ini 覆写 bitrate_kbps。
//
//  【B】麦克风延迟守卫（新增）
//       在 ps_server 进程内常驻一个 WASAPI 静默消费者，持续读走
//       PicoStreamingMicrophone 的数据，避免切世界时积压固化成 ~1s 延迟。
//       详见 mic_guard.h / mic_guard.cpp 顶部注释。
//
//  已验证的对象布局 (VideoCodecConfig)：
//        offset 0x00 : codec_type    (int32,  kH264=1 / kH265=2 / kAV1=3)
//        offsets 0x08, 0x0C : width, height (int32)
//        offset 0x10 : bitrate_kbps  (int32, encoder multiplies by 1024 for bps)
//
//  被拦截导出（见 ps_common.def）：
//        ?GetBitrate_@VideoCodecConfig@ps_common@@QEBAHXZ    -> Hook_GetBitrate
//        ?bitrate_kbps@VideoCodecConfig@ps_common@@QEBAHXZ   -> Hook_BitrateKbpsConst
//        ?bitrate_kbps@VideoCodecConfig@ps_common@@QEAAAEAHXZ -> Hook_BitrateKbpsMutable
//        ?SetBitrate_@VideoCodecConfig@ps_common@@QEAXH@Z... -> Hook_SetBitrate
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cwchar>
#include <cstdio>
#include <cstdarg>
#include <wincrypt.h>
#include <cstring>
#pragma comment(lib, "crypt32.lib")

#include "common.h"
#include "half_rate.h"
#include "encode2160.h"
#include "stream_trace.h"
#include "mic_guard.h"

#ifndef _countof
#define _countof(a) (sizeof(a) / sizeof((a)[0]))
#endif

// ---- verified field offsets -------------------------------------------------
#define OFF_CODEC_TYPE  0x00
#define OFF_WIDTH       0x08
#define OFF_HEIGHT      0x0C
#define OFF_BITRATE     0x10
#define OFF_FPS         0x14

// ---- codec enum (verified) --------------------------------------------------
enum { CODEC_H264 = 1, CODEC_H265 = 2, CODEC_AV1 = 3 };

// ---- config -----------------------------------------------------------------
struct Config {
    // [Bitrate]
    int EnableOverride;
    int H264_Mbps;
    int H265_Mbps;
    int AV1_Mbps;
    int MaxCap_Mbps;
    int LogLevel;
    // [Fps]
    int FpsUnlock;      // 1=解除插帧 45 帧限制
    int FpsTarget;      // 解除限制后的目标帧率（默认 90）
    // [MicGuard]
    MicGuardConfig Guard;
};

static SRWLOCK  g_cfgLock  = SRWLOCK_INIT;
static SRWLOCK  g_logLock  = SRWLOCK_INIT;
static SRWLOCK  g_iniLock  = SRWLOCK_INIT;
static Config   g_cfg      = {0, 0, 0, 0, 0, 0, 0, 0, {0}};
static volatile LONG g_ready = 0;

static wchar_t g_iniPath[MAX_PATH] = {0};
static wchar_t g_logPath[MAX_PATH] = {0};
static wchar_t g_moduleDir[MAX_PATH] = {0};
static FILETIME g_lastMtime = {0, 0};
static ULONGLONG g_lastMtimeCheck = 0;

// per-codec dedup for logging overrides (avoid log spam)
static volatile LONG g_lastOut[4] = {-1, -1, -1, -1};

// ----------------------------------------------------------------------------
// direct field access (offsets verified against original DLL disassembly)
// ----------------------------------------------------------------------------
static inline int  ReadCodec(void* self)   { return *(int*)((char*)self + OFF_CODEC_TYPE); }
static inline int  ReadBitrate(void* self) { return *(int*)((char*)self + OFF_BITRATE); }
static inline void WriteBitrate(void* self, int v) { *(int*)((char*)self + OFF_BITRATE) = v; }

// ----------------------------------------------------------------------------
// logging (size-limited, thread-safe, no handle leak)
// ----------------------------------------------------------------------------
void LogLine(const wchar_t* msg) {
    // 仅复制不含设备名、设备标识、用户路径的事件种类。
    if (!wcsncmp(msg,L"half-rate ",10) || !wcsncmp(msg,L"PCVR override",13) ||
        !wcsncmp(msg,L"fps unlock",10) || !wcsncmp(msg,L"PICO bitrate",12) ||
        (!wcsncmp(msg,L"[guard] ",8) && !wcsstr(msg,L"device_id=") && !wcsstr(msg,L"stream open #")))
        streamtrace::Push(msg);
    AcquireSRWLockExclusive(&g_logLock);
    HANDLE f = CreateFileW(g_logPath, FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz; sz.QuadPart = 0;
        GetFileSizeEx(f, &sz);
        if (sz.QuadPart > 1024 * 1024) {          // rotate: truncate when > 1 MB
            CloseHandle(f);
            f = CreateFileW(g_logPath, GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        }
    }
    if (f != INVALID_HANDLE_VALUE) {
        SYSTEMTIME st; GetLocalTime(&st);
        wchar_t line[2048];
        int n = _snwprintf_s(line, _countof(line), _TRUNCATE,
                             L"[%04u-%02u-%02u %02u:%02u:%02u] %s\r\n",
                             st.wYear, st.wMonth, st.wDay,
                             st.wHour, st.wMinute, st.wSecond, msg);
        if (n < 0) n = (int)_countof(line) - 1;
        DWORD written = 0;
        WriteFile(f, line, (DWORD)n * sizeof(wchar_t), &written, NULL);
        CloseHandle(f);
    }
    ReleaseSRWLockExclusive(&g_logLock);
}

void LogFmt(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n > 0) LogLine(buf);
}

// ----------------------------------------------------------------------------
// config load / hot-reload
// ----------------------------------------------------------------------------
static void LoadConfig() {
    Config c;
    ZeroMemory(&c, sizeof(c));

    // ---- [Bitrate] ----
    c.EnableOverride = (int)GetPrivateProfileIntW(L"Bitrate", L"EnableOverride", 1, g_iniPath);
    c.H264_Mbps      = (int)GetPrivateProfileIntW(L"Bitrate", L"H264_Mbps", 0, g_iniPath);
    c.H265_Mbps      = (int)GetPrivateProfileIntW(L"Bitrate", L"H265_Mbps", 250, g_iniPath);
    c.AV1_Mbps       = (int)GetPrivateProfileIntW(L"Bitrate", L"AV1_Mbps", 250, g_iniPath);
    c.MaxCap_Mbps    = (int)GetPrivateProfileIntW(L"Bitrate", L"MaxCap_Mbps", 500, g_iniPath);
    c.LogLevel       = (int)GetPrivateProfileIntW(L"Bitrate", L"LogLevel", 1, g_iniPath);

    // ---- [Fps] ----
    c.FpsUnlock      = (int)GetPrivateProfileIntW(L"Fps", L"EnableUnlock", 0, g_iniPath);
    c.FpsTarget      = (int)GetPrivateProfileIntW(L"Fps", L"TargetFps", 90, g_iniPath);
    if (c.FpsTarget < 60)  c.FpsTarget = 60;
    if (c.FpsTarget > 120) c.FpsTarget = 120;

    // ---- [MicGuard] ----
    MicGuardConfig& g = c.Guard;
    g.Enable           = (int)GetPrivateProfileIntW(L"MicGuard", L"Enable", 1, g_iniPath);
    g.IdleSleepMs      = (int)GetPrivateProfileIntW(L"MicGuard", L"IdleSleepMs", 4, g_iniPath);
    g.StatsIntervalSec = (int)GetPrivateProfileIntW(L"MicGuard", L"StatsIntervalSec", 60, g_iniPath);
    g.SelfHealSec      = (int)GetPrivateProfileIntW(L"MicGuard", L"SelfHealSec", 5, g_iniPath);
    g.FlushThresholdMs = (int)GetPrivateProfileIntW(L"MicGuard", L"FlushThresholdMs", 0, g_iniPath);
    g.LogLevel         = (int)GetPrivateProfileIntW(L"MicGuard", L"LogLevel", c.LogLevel, g_iniPath);
    if (g.IdleSleepMs < 1)      g.IdleSleepMs = 1;
    if (g.IdleSleepMs > 100)    g.IdleSleepMs = 100;
    if (g.StatsIntervalSec < 5) g.StatsIntervalSec = 5;
    if (g.SelfHealSec < 2)      g.SelfHealSec = 2;
    if (g.FlushThresholdMs < 0)    g.FlushThresholdMs = 0;
    if (g.FlushThresholdMs > 1000) g.FlushThresholdMs = 1000;

    GetPrivateProfileStringW(L"MicGuard", L"DeviceMatch", L"PicoStreamingMicrophone",
                             g.DeviceMatch, _countof(g.DeviceMatch), g_iniPath);
    GetPrivateProfileStringW(L"MicGuard", L"DeviceId", L"",
                             g.DeviceId, _countof(g.DeviceId), g_iniPath);

    AcquireSRWLockExclusive(&g_cfgLock);
    g_cfg = c;
    ReleaseSRWLockExclusive(&g_cfgLock);

    streamtrace::Trace(L"LoadConfig override=%d H264=%d H265=%d AV1=%d cap=%d mic=%d unlock=%d fps=%d",
        c.EnableOverride,c.H264_Mbps,c.H265_Mbps,c.AV1_Mbps,c.MaxCap_Mbps,g.Enable,c.FpsUnlock,c.FpsTarget);
    MicGuard_SetConfig(g);   // 守卫线程下一轮自动采用新配置

    if (c.LogLevel >= 1) {
        LogFmt(L"config reloaded: EnableOverride=%d H264=%d H265=%d AV1=%d MaxCap=%d | Guard=%d(%s)",
               c.EnableOverride, c.H264_Mbps, c.H265_Mbps, c.AV1_Mbps, c.MaxCap_Mbps,
               g.Enable, g.DeviceMatch);
    }
}

static bool IniChanged() {
    ULONGLONG now = GetTickCount64();
    if (now - g_lastMtimeCheck < 500) return false;   // throttle to 2 Hz
    g_lastMtimeCheck = now;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(g_iniPath, GetFileExInfoStandard, &fa)) return false;
    if (fa.ftLastWriteTime.dwLowDateTime  != g_lastMtime.dwLowDateTime ||
        fa.ftLastWriteTime.dwHighDateTime != g_lastMtime.dwHighDateTime) {
        g_lastMtime = fa.ftLastWriteTime;
        return true;
    }
    return false;
}

// 多线程安全的“按需重载”
static void MaybeReload() {
    AcquireSRWLockExclusive(&g_iniLock);
    if (IniChanged()) LoadConfig();
    ReleaseSRWLockExclusive(&g_iniLock);
}

// 供守卫线程调用：让 [MicGuard] 的改动也能热生效（码率访问器不一定会被触发）
void ConfigTick() {
    MaybeReload();
}

// ----------------------------------------------------------------------------
// core override logic
// ----------------------------------------------------------------------------
static long long PerEyeEncoderTarget(int mbps) {
    // Convert the two-eye decimal ceiling to the encoder's units, then reserve
    // the observed 20% peak allowance in each eye's MFT configuration.
    long long maxPerEye = mbps * 1000000LL / (2 * 1024);
    return maxPerEye * 100 / 120;
}

static int ApplyOverride(void* self, int codec, int orig) {
    // Supported PCVR modes use square per-eye surfaces. Desktop preview uses
    // the same codec accessors with its own non-square surface and bitrate.
    const char* fields = static_cast<const char*>(self);
    int width = *reinterpret_cast<const int*>(fields + OFF_WIDTH);
    int height = *reinterpret_cast<const int*>(fields + OFF_HEIGHT);
    if (width <= 0 || width != height) return orig;
    streamtrace::Observe(codec,width,height,orig);

    Config c;
    AcquireSRWLockShared(&g_cfgLock);
    c = g_cfg;
    ReleaseSRWLockShared(&g_cfgLock);

    if (!c.EnableOverride) return orig;

    long long out = orig;
    int target_mbps = 0;
    if      (codec == CODEC_H264) target_mbps = c.H264_Mbps;
    else if (codec == CODEC_H265) target_mbps = c.H265_Mbps;
    else if (codec == CODEC_AV1)  target_mbps = c.AV1_Mbps;

    if (target_mbps > 0) out = PerEyeEncoderTarget(target_mbps);
    if (c.MaxCap_Mbps > 0) {
        auto cap = PerEyeEncoderTarget(c.MaxCap_Mbps);
        if (out > cap) out = cap;
    }
    if (out > 0x7FFFFFFFLL) out = 0x7FFFFFFFLL;
    if (out < 0) out = 0;
    return (int)out;
}

static void MaybeLogOverride(int codec, int orig, int out) {
    if (out == orig) return;
    int idx = (codec >= 1 && codec <= 3) ? codec : 0;
    if (InterlockedExchange(&g_lastOut[idx], out) == out) return;
    LogFmt(L"PCVR override codec=%d: encoder target total=%lld bps (per-eye=%lld bps)",
           codec, 2LL * 1024 * out, 1024LL * out);
}

// ----------------------------------------------------------------------------
// intercepted accessors (exported under mangled names via ps_common.def)
// ----------------------------------------------------------------------------
extern "C" int Hook_GetBitrate(void* self) {
    int codec = ReadCodec(self);
    int orig  = ReadBitrate(self);
    if (!g_ready) return orig;
    MaybeReload();
    int out = ApplyOverride(self, codec, orig);
    MaybeLogOverride(codec, orig, out);
    return out;
}

extern "C" int Hook_BitrateKbpsConst(void* self) {
    int codec = ReadCodec(self);
    int orig  = ReadBitrate(self);
    if (!g_ready) return orig;
    MaybeReload();
    int out = ApplyOverride(self, codec, orig);
    MaybeLogOverride(codec, orig, out);
    return out;
}

extern "C" void Hook_SetBitrate(void* self, int value) {
    int codec = ReadCodec(self);
    if (!g_ready) { WriteBitrate(self, value); return; }
    MaybeReload();
    int out = ApplyOverride(self, codec, value);
    MaybeLogOverride(codec, value, out);
    WriteBitrate(self, out);
}

// 可变引用访问器：返回 int&（字段指针）。调用者可能通过它读写字段。
// 在返回指针前，把字段覆写为目标码率，确保「直接读字段」的路径（如
// SetEncoderParam 的 bps 日志、编码器参数结构）也拿到 override 值。
extern "C" int* Hook_BitrateKbpsMutable(void* self) {
    int codec = ReadCodec(self);
    int orig  = ReadBitrate(self);
    if (g_ready) {
        MaybeReload();
        int out = ApplyOverride(self, codec, orig);
        if (out != orig) {
            WriteBitrate(self, out);
            MaybeLogOverride(codec, orig, out);
        }
    }
    return (int*)((char*)self + OFF_BITRATE);
}

// ----------------------------------------------------------------------------
// 旧版 EnableUnlock 只对已识别的 PCVR 画面翻译 45 FPS，桌面和初始化阶段原样传递。
// 面板的 ExperimentalDriverUnlock 由驱动通知单独处理，不改变编码器帧率。
static int ApplyFpsOverride(void* self,int orig) {
    if (orig!=45) return orig;
    const auto* fields=static_cast<const char*>(self);
    const int width=*reinterpret_cast<const int*>(fields+OFF_WIDTH);
    if(width<=0 || width!=*reinterpret_cast<const int*>(fields+OFF_HEIGHT)) return orig;
    AcquireSRWLockShared(&g_cfgLock);
    const int out=g_cfg.FpsUnlock ? g_cfg.FpsTarget : orig;
    ReleaseSRWLockShared(&g_cfgLock);
    return out;
}

static void LogFpsOnce(int eff) {
    static volatile LONG g_last = -1;
    if (InterlockedExchange(&g_last, eff) != eff) {
        LogFmt(L"fps unlock active: fps field forced to %d", eff);
    }
}

extern "C" int Hook_GetFps(void* self) {
    int orig = *(int*)((char*)self + OFF_FPS);
    if (!g_ready) return orig;
    MaybeReload();
    int out = ApplyFpsOverride(self,orig);
    if (out != orig) LogFpsOnce(out);
    return out;
}

extern "C" int Hook_FpsConst(void* self) {
    int orig = *(int*)((char*)self + OFF_FPS);
    if (!g_ready) return orig;
    MaybeReload();
    int out = ApplyFpsOverride(self,orig);
    if (out != orig) LogFpsOnce(out);
    return out;
}

extern "C" int* Hook_FpsMutable(void* self) {
    // 10.6.7 通过 int& 写入后可立即复制整个配置。临时引用会让编码器拿到 0 FPS。
    auto* field=reinterpret_cast<int*>(static_cast<char*>(self)+OFF_FPS);
    if (!g_ready) return field;
    MaybeReload();
    int eff=ApplyFpsOverride(self,*field);
    if (eff!=*field) {
        *field=eff;
        LogFpsOnce(eff);
    }
    return field;
}

// ----------------------------------------------------------------------------
// init worker thread (deferred: never touch files/loader-lock in DllMain)
// ----------------------------------------------------------------------------
// 只调整发给驱动的半帧通知，保留 PICO 原生插帧设置。
static void ApplyDriverHalfRateExperiment(const wchar_t* host) {
    if(GetPrivateProfileIntW(L"Fps",L"ExperimentalDriverUnlock",0,g_iniPath)!=1) return;
    const auto* filename=wcsrchr(host,L'\\');
    if(!filename || _wcsicmp(filename+1,L"ps_server.exe")) return;
    const auto* build=PackageFiles::FindServer(host);
    const auto* profile=HalfRate::ForBuild(build);
    if(!profile) {
        LogFmt(L"half-rate experiment skipped: unsupported ps_server image");
        return;
    }
    BYTE* site=reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr))+profile->rva;
    const wchar_t* error=HalfRate::Apply(site,*profile);
    if(error) LogFmt(L"half-rate experiment failed (%s): %s",build->version,error);
    else LogFmt(L"half-rate experiment active: outgoing driver half-rate flag forced off (%s)",build->version);
}
static DWORD WINAPI InitThread(LPVOID) {
    // 记录宿主进程，升级 PICO 后排查用
    wchar_t host[MAX_PATH] = {0};
    GetModuleFileNameW(NULL, host, MAX_PATH);
    LogFmt(L"proxy loaded by host=%s", host);

    if(pse::Enabled()) {
        InterlockedExchange(&streamtrace::active,1);
        streamtrace::Push(L"InitThread start");
    }
    LoadConfig();
    if(GetPrivateProfileIntW(L"Bitrate",L"Encode2160",0,g_iniPath)==1) {
        bool ok=Encode2160::Install(reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr)),PackageFiles::FindServer(host));
        LogFmt(L"Encode2160 %s",ok ? L"ready: UHD+ source 3480, effective 2160, output 2160" : L"unavailable: check service build and image");
    }
    ApplyDriverHalfRateExperiment(host);
    InterlockedExchange(&g_ready, 1);

    Config c;
    AcquireSRWLockShared(&g_cfgLock); c = g_cfg; ReleaseSRWLockShared(&g_cfgLock);
    LogFmt(L"PICO bitrate hook active: H264=%d H265=%d AV1=%d MaxCap=%d Mbps (decimal Mbps ceiling with encoder headroom)",
           c.H264_Mbps, c.H265_Mbps, c.AV1_Mbps, c.MaxCap_Mbps);

    // 启动麦克风延迟守卫（内部自带线程与重试逻辑，立即返回）
    MicGuard_Init(g_moduleDir);
    streamtrace::Push(L"InitThread ready; MicGuard_Init returned");
    streamtrace::Run();
    return 0;
}

// ----------------------------------------------------------------------------
BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);

        wchar_t full[MAX_PATH];
        GetModuleFileNameW(h, full, MAX_PATH);
        wchar_t* slash = wcsrchr(full, L'\\');
        if (slash) *(slash + 1) = L'\0';
        else full[0] = L'\0';

        // g_moduleDir：不带结尾反斜杠，供守卫写状态文件
        wcsncpy_s(g_moduleDir, _countof(g_moduleDir), full, _TRUNCATE);
        size_t len = wcslen(g_moduleDir);
        if (len && g_moduleDir[len - 1] == L'\\') g_moduleDir[len - 1] = 0;

        _snwprintf_s(g_iniPath, MAX_PATH, _TRUNCATE, L"%spico_bitrate.ini", full);
        _snwprintf_s(g_logPath, MAX_PATH, _TRUNCATE, L"%spico_hook.log", full);

        HANDLE t = CreateThread(NULL, 0, InitThread, NULL, 0, NULL);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
