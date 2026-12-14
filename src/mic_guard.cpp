// ============================================================================
//  mic_guard.cpp —— 常驻静默消费者（麦克风延迟守卫）
// ----------------------------------------------------------------------------
//  实现要点：
//   1. 共享模式（AUDCLNT_SHAREMODE_SHARED）打开 PicoStreamingMicrophone，
//      与 VRChat / 「侦听此设备」互不干扰（可多客户端并存，已实测）。
//   2. 优先事件回调（EVENTCALLBACK），失败则退化为定时轮询。
//   3. 每次唤醒把 GetNextPacketSize 报告的包「全部」读走并丢弃
//      （ReleaseBuffer(frames) 表示已消费）。这一步就是把积压抽干。
//   4. 设备掉线 / 流失效（AUDCLNT_E_DEVICE_INVALIDATED）自动重建，
//      头显没开机时每 3 秒重试一次，不刷日志。
//   5. 统计「单次排空突发」——若一次读走 >50ms 音频，说明上游刚停顿过，
//      守卫刚好把这段本会固化成延迟的积压吃掉了。这是最直观的效果证据。
//
//  注意：本线程只做“读+丢”，不碰任何 PICO 内部结构，不修改任何代码，
//        因此与 PICO 版本无关，升级 PICO 互联也不会失效。
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>          // 必须早于 mmdeviceapi.h，让 CLSID/PKEY 实体化
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cwchar>
#include <cwctype>
#include <cstdio>
#ifndef _countof
#define _countof(a) (sizeof(a) / sizeof((a)[0]))
#endif

#include "common.h"
#include "stream_trace.h"
#include "mic_guard.h"

// 一次排空超过这个时长（ms）就认为“上游刚停顿过”，记为一次突发
static const unsigned kBurstMsThreshold = 50;
// 突发日志的最小间隔，避免刷屏
static const DWORD kLogThrottleMs = 3000;

// ---------------------------------------------------------------------------
// 全局状态
// ---------------------------------------------------------------------------
static SRWLOCK      g_cfgLock = SRWLOCK_INIT;
static MicGuardConfig g_cfg = { 1, 4, 60, 5, 0, 1, L"PicoStreamingMicrophone", L"" };

static wchar_t      g_dir[MAX_PATH] = {0};
static HANDLE       g_thread = NULL;
static volatile LONG g_started = 0;

struct Stream {
    IMMDevice*          dev;
    IAudioClient*       ac;
    IAudioCaptureClient* cc;
    WAVEFORMATEX*       wf;
    HANDLE              evt;
    bool                eventMode;
    UINT32              rate;        // 采样率
    UINT32              channels;
    wchar_t             name[256];
    wchar_t             id[256];
};

static void StreamReset(Stream* s) {
    ZeroMemory(s, sizeof(*s));
}

static void StreamClose(Stream* s) {
    if (s->ac)  s->ac->Stop();
    if (s->cc)  { s->cc->Release();  s->cc = NULL; }
    if (s->ac)  { s->ac->Release();  s->ac = NULL; }
    if (s->dev) { s->dev->Release(); s->dev = NULL; }
    if (s->evt) { CloseHandle(s->evt); s->evt = NULL; }
    s->eventMode = false;
}

static void SnapshotConfig(MicGuardConfig* out) {
    AcquireSRWLockShared(&g_cfgLock);
    *out = g_cfg;
    ReleaseSRWLockShared(&g_cfgLock);
}

void MicGuard_SetConfig(const MicGuardConfig& c) {
    AcquireSRWLockExclusive(&g_cfgLock);
    g_cfg = c;
    ReleaseSRWLockExclusive(&g_cfgLock);
}

// ---------------------------------------------------------------------------
// 设备匹配
// ---------------------------------------------------------------------------
static void GetFriendlyName(IMMDevice* d, wchar_t* out, int cap) {
    out[0] = 0;
    IPropertyStore* ps = NULL;
    if (FAILED(d->OpenPropertyStore(STGM_READ, &ps)) || !ps) return;
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
        wcsncpy_s(out, cap, v.pwszVal, _TRUNCATE);
    PropVariantClear(&v);
    ps->Release();
}

// 大小写不敏感的子串匹配
static bool ContainsNoCase(const wchar_t* hay, const wchar_t* needle) {
    if (!needle || !needle[0]) return false;
    size_t nh = wcslen(hay), nn = wcslen(needle);
    if (nn > nh) return false;
    for (size_t i = 0; i + nn <= nh; i++) {
        size_t j = 0;
        while (j < nn && towlower(hay[i + j]) == towlower(needle[j])) j++;
        if (j == nn) return true;
    }
    return false;
}

// 找到目标采集设备；返回 S_OK 时 *out 已 AddRef
static HRESULT FindCaptureDevice(const MicGuardConfig& c, IMMDevice** out,
                                 wchar_t* nameOut, int nameCap,
                                 wchar_t* idOut, int idCap) {
    *out = NULL;
    *nameOut = 0;
    *idOut = 0;
    if (idOut && idCap) idOut[0] = 0;

    IMMDeviceEnumerator* en = NULL;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
                                 __uuidof(IMMDeviceEnumerator), (void**)&en);
    if (FAILED(hr)) return hr;

    // 1) 配置了精确 ID 就先用 ID
    if (c.DeviceId[0]) {
        IMMDevice* d = NULL;
        if (SUCCEEDED(en->GetDevice(c.DeviceId, &d)) && d) {
            GetFriendlyName(d, nameOut, nameCap);
            wcsncpy_s(idOut, idCap, c.DeviceId, _TRUNCATE);
            *out = d;
            en->Release();
            return S_OK;
        }
    }

    // 2) 按友好名匹配（只用 ACTIVE，避免匹配到已拔出的残留端点）
    IMMDeviceCollection* col = NULL;
    hr = en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col);
    if (FAILED(hr)) { en->Release(); return hr; }

    UINT n = 0;
    col->GetCount(&n);
    for (UINT i = 0; i < n; i++) {
        IMMDevice* d = NULL;
        if (FAILED(col->Item(i, &d)) || !d) continue;
        wchar_t nm[256];
        GetFriendlyName(d, nm, _countof(nm));
        if (ContainsNoCase(nm, c.DeviceMatch)) {
            wcsncpy_s(nameOut, nameCap, nm, _TRUNCATE);
            LPWSTR id = NULL;
            if (SUCCEEDED(d->GetId(&id)) && id) {
                wcsncpy_s(idOut, idCap, id, _TRUNCATE);
                CoTaskMemFree(id);
            }
            *out = d;
            break;
        }
        d->Release();
    }
    col->Release();
    en->Release();
    return *out ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

// ---------------------------------------------------------------------------
// 打开流
// ---------------------------------------------------------------------------
static HRESULT OpenStream(Stream* s, const MicGuardConfig& c, int* outStage) {
    StreamReset(s);
    *outStage = 1;

    HRESULT hr = FindCaptureDevice(c, &s->dev, s->name, _countof(s->name),
                                   s->id, _countof(s->id));
    if (FAILED(hr)) return hr;

    *outStage = 2;
    hr = s->dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&s->ac);
    if (FAILED(hr)) { StreamClose(s); return hr; }

    *outStage = 3;
    hr = s->ac->GetMixFormat(&s->wf);
    if (FAILED(hr)) { StreamClose(s); return hr; }
    s->rate     = s->wf->nSamplesPerSec;
    s->channels = s->wf->nChannels;

    // 事件回调优先（最省 CPU，延迟最低）；失败退化为轮询
    *outStage = 4;
    s->evt = CreateEventW(NULL, FALSE, FALSE, NULL);
    hr = s->ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                           2000000 /*200ms 提示值*/, 0, s->wf, NULL);
    if (SUCCEEDED(hr) && s->evt && SUCCEEDED(s->ac->SetEventHandle(s->evt))) {
        s->eventMode = true;
    } else {
        if (s->evt) { CloseHandle(s->evt); s->evt = NULL; }
        hr = s->ac->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 2000000, 0, s->wf, NULL);
        s->eventMode = false;
    }
    if (FAILED(hr)) { StreamClose(s); return hr; }

    *outStage = 5;
    hr = s->ac->GetService(__uuidof(IAudioCaptureClient), (void**)&s->cc);
    if (FAILED(hr)) { StreamClose(s); return hr; }

    *outStage = 6;
    hr = s->ac->Start();
    if (FAILED(hr)) { StreamClose(s); return hr; }

    *outStage = 0;
    return S_OK;
}

// ---------------------------------------------------------------------------
// 读空缓冲区（数据直接丢弃 = 抽干）
// ---------------------------------------------------------------------------
static HRESULT DrainAll(Stream* s, unsigned long long* framesOut, unsigned* pktsOut) {
    *framesOut = 0;
    *pktsOut = 0;
    for (;;) {
        UINT32 avail = 0;
        HRESULT hr = s->cc->GetNextPacketSize(&avail);
        if (FAILED(hr)) return hr;
        if (avail == 0) return S_OK;

        BYTE*  data = NULL;
        UINT32 frames = 0;
        DWORD  flags = 0;
        UINT64 pos = 0, qpc = 0;
        hr = s->cc->GetBuffer(&data, &frames, &flags, &pos, &qpc);
        if (hr == AUDCLNT_S_BUFFER_EMPTY) return S_OK;
        if (FAILED(hr)) return hr;

        s->cc->ReleaseBuffer(frames);
        *framesOut += frames;
        (*pktsOut)++;
    }
}

// ---------------------------------------------------------------------------
// 只读走一个包（用于「未达抽干阈值」时保持驱动活跃，避免缓冲溢满）
// ---------------------------------------------------------------------------
static HRESULT DrainOnce(Stream* s, unsigned long long* framesOut, unsigned* pktsOut) {
    *framesOut = 0;
    *pktsOut = 0;
    UINT32 avail = 0;
    HRESULT hr = s->cc->GetNextPacketSize(&avail);
    if (FAILED(hr)) return hr;
    if (avail == 0) return S_OK;

    BYTE*  data = NULL;
    UINT32 frames = 0;
    DWORD  flags = 0;
    UINT64 pos = 0, qpc = 0;
    hr = s->cc->GetBuffer(&data, &frames, &flags, &pos, &qpc);
    if (hr == AUDCLNT_S_BUFFER_EMPTY) return S_OK;
    if (FAILED(hr)) return hr;

    s->cc->ReleaseBuffer(frames);
    *framesOut = frames;
    *pktsOut = 1;
    return S_OK;
}

// ---------------------------------------------------------------------------
// 状态文件（给 GUI 读，避免 GUI 去解析日志）
// ---------------------------------------------------------------------------
static void WriteStatus(const wchar_t* state, HRESULT err, unsigned long long audioMs,
                        unsigned bursts, unsigned maxBurstMs, unsigned opens,
                        const wchar_t* devName, const wchar_t* devId, DWORD uptimeSec) {
    if (!g_dir[0]) return;

    wchar_t buf[1024];
    int n = _snwprintf_s(buf, _countof(buf), _TRUNCATE,
        L"state=%s\r\n"
        L"err=0x%08X\r\n"
        L"device=%s\r\n"
        L"device_id=%s\r\n"
        L"audio_ms=%llu\r\n"
        L"bursts=%u\r\n"
        L"max_burst_ms=%u\r\n"
        L"opens=%u\r\n"
        L"uptime_s=%lu\r\n",
        state, (unsigned)err,
        devName ? devName : L"", devId ? devId : L"",
        audioMs, bursts, maxBurstMs, opens, uptimeSec);
    if (n <= 0) return;

    wchar_t path[MAX_PATH], tmp[MAX_PATH];
    _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\pico_micguard_status.txt", g_dir);
    _snwprintf_s(tmp,  MAX_PATH, _TRUNCATE, L"%s\\pico_micguard_status.tmp", g_dir);

    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;

    // UTF-16LE + BOM，GUI 直接按 wchar_t 读
    const wchar_t bom = 0xFEFF;
    DWORD written = 0;
    WriteFile(f, &bom, sizeof(bom), &written, NULL);
    WriteFile(f, buf, (DWORD)(n * sizeof(wchar_t)), &written, NULL);
    // 留一行“更新时刻”，方便 GUI 判断是否新鲜
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t ts[128];
    int m = _snwprintf_s(ts, _countof(ts), _TRUNCATE, L"updated=%04u-%02u-%02u %02u:%02u:%02u\r\n",
                         st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    if (m > 0) WriteFile(f, ts, (DWORD)(m * sizeof(wchar_t)), &written, NULL);
    CloseHandle(f);

    MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
}

// ---------------------------------------------------------------------------
// 线程主体
// ---------------------------------------------------------------------------
static void GuardLoopBody() {
    // 新线程必须自己初始化 COM（MTA 与音频引擎配合最好）
    HRESULT comHr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

    Stream s;
    StreamReset(&s);

    unsigned long long audioMs = 0;
    unsigned bursts = 0, maxBurstMs = 0, opens = 0;
    DWORD startTick = GetTickCount();
    DWORD lastStatus = startTick;      // 统计日志
    DWORD lastStatusWrite = startTick;  // 状态文件
    DWORD lastBurstLog = 0;
    DWORD lastNoDataTick = startTick;
    DWORD errCount = 0;
    HRESULT lastErr = S_OK;
    bool enabledPrev = false;

    LogFmt(L"[guard] thread up (com=0x%08X), waiting for device", (unsigned)comHr);

    for (;;) {
        ConfigTick();              // ini 改动热生效（[MicGuard] 段）
        MicGuardConfig c;
        SnapshotConfig(&c);

        // 线程退出条件：进程结束由系统回收，这里只需处理“被禁用”
        if (!c.Enable) {
            if (s.ac) {
                StreamClose(&s);
                LogLine(L"[guard] disabled by config, stream closed");
            }
            enabledPrev = false;
            Sleep(1000);
            continue;
        }

        if (!enabledPrev) {
            enabledPrev = true;
            LogLine(L"[guard] enabled, opening capture stream");
        }

        // ---- 打开流 ----
        if (!s.ac) {
            int stage = 0;
            HRESULT hr = OpenStream(&s, c, &stage);
            if (FAILED(hr)) {
                lastErr = hr;
                if (errCount++ % 10 == 0) {   // 头显没开机时不刷日志
                    LogFmt(L"[guard] open failed at stage %d, hr=0x%08X (retry in 3s)",
                           stage, (unsigned)hr);
                }
                WriteStatus(L"no_device", hr, audioMs, bursts, maxBurstMs, opens,
                            L"", L"", (GetTickCount() - startTick) / 1000);
                Sleep(3000);
                continue;
            }
            errCount = 0;
            opens++;
            streamtrace::Trace(L"MicGuard OpenStream ok count=%u rate=%u channels=%u event=%d",opens,s.rate,s.channels,s.eventMode);
            lastNoDataTick = GetTickCount();
            LogFmt(L"[guard] stream open #%u: \"%s\" %uHz %uch (%s)",
                   opens, s.name, s.rate, s.channels,
                   s.eventMode ? L"event" : L"polling");
            if (c.LogLevel >= 2) LogFmt(L"[guard] device_id=%s", s.id);
            // 立刻落一次状态文件，避免 GUI 在首个统计周期内显示“尚未运行”
            WriteStatus(L"ok", S_OK, audioMs, bursts, maxBurstMs, opens,
                        s.name, s.id, (GetTickCount() - startTick) / 1000);
        }

        // ---- 等数据 ----
        if (s.eventMode && s.evt) WaitForSingleObject(s.evt, (DWORD)c.IdleSleepMs + 16);
        else Sleep((DWORD)c.IdleSleepMs);

        // ---- 读数据 ----
        unsigned long long frames = 0;
        unsigned pkts = 0;
        HRESULT hr;
        // 抽干阈值：积压 >= FlushThresholdMs 时一次性抽干；未达阈值只读一个包保持驱动活跃。
        // FlushThresholdMs = 0 表示每轮都抽干（最激进）。
        if (c.FlushThresholdMs > 0 && s.rate > 0) {
            UINT32 avail = 0;
            if (FAILED(s.cc->GetNextPacketSize(&avail))) avail = 0;
            unsigned backlogMs = (unsigned)((unsigned long long)avail * 1000 / s.rate);
            hr = (backlogMs >= (unsigned)c.FlushThresholdMs)
                 ? DrainAll(&s, &frames, &pkts)
                 : DrainOnce(&s, &frames, &pkts);
        } else {
            hr = DrainAll(&s, &frames, &pkts);
        }

        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
            LogFmt(L"[guard] stream invalidated (hr=0x%08X), reopening", (unsigned)hr);
            StreamClose(&s);
            Sleep(300);
            continue;
        }
        if (FAILED(hr)) {
            if (errCount++ % 20 == 0)
                LogFmt(L"[guard] drain error hr=0x%08X, reopening", (unsigned)hr);
            lastErr = hr;
            StreamClose(&s);
            Sleep(500);
            continue;
        }

        if (frames) {
            lastNoDataTick = GetTickCount();
            audioMs += frames * 1000ULL / s.rate;

            // 单次排空量 = 上游停顿的时长；这正是“本会固化成延迟”的部分
            unsigned burstMs = (unsigned)(frames * 1000ULL / s.rate);
            if (burstMs >= kBurstMsThreshold) {
                bursts++;
                if (burstMs > maxBurstMs) maxBurstMs = burstMs;
                DWORD now = GetTickCount();
                if (now - lastBurstLog > kLogThrottleMs) {
                    lastBurstLog = now;
                    LogFmt(L"[guard] absorbed %u ms backlog in one drain (packets=%u, total bursts=%u)",
                           burstMs, pkts, bursts);
                    WriteStatus(L"ok", S_OK, audioMs, bursts, maxBurstMs, opens,
                                s.name, s.id, (GetTickCount() - startTick) / 1000);
                }
            }
        } else if (GetTickCount() - lastNoDataTick > (DWORD)c.SelfHealSec * 1000) {
            // 长时间没有数据：可能是端点被重建而没报错，主动自检
            DWORD st = 0;
            if (s.dev && SUCCEEDED(s.dev->GetState(&st)) && st != DEVICE_STATE_ACTIVE) {
                LogFmt(L"[guard] device state=%lu (not active), reopening", st);
                StreamClose(&s);
                Sleep(300);
                continue;
            }
            lastNoDataTick = GetTickCount();
        }

        // ---- 周期性统计 ----
        DWORD now = GetTickCount();
        // 状态文件每 5 秒刷一次（GUI 靠它显示实时进度，写盘开销可忽略）
        if (now - lastStatusWrite >= 5000) {
            lastStatusWrite = now;
            WriteStatus(L"ok", lastErr, audioMs, bursts, maxBurstMs, opens,
                        s.name, s.id, (now - startTick) / 1000);
        }
        // 日志统计按配置间隔，避免刷屏
        if (now - lastStatus >= (DWORD)c.StatsIntervalSec * 1000) {
            lastStatus = now;
            if (c.LogLevel >= 1) {
                LogFmt(L"[guard] stats: audio=%.1fs bursts=%u maxBurst=%ums opens=%u",
                       audioMs / 1000.0, bursts, maxBurstMs, opens);
            }
        }
    }

    // 不会走到这里（死循环），保留清理让编译器满意
    StreamClose(&s);
    CoUninitialize();
}

// 线程入口：用 SEH 兜底。守卫线程跑在 ps_server 里，
// 任何未捕获异常都会直接拖垮串流服务，所以宁可自己停下来也不能崩宿主。
static DWORD WINAPI GuardThread(LPVOID) {
    __try {
        GuardLoopBody();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LogFmt(L"[guard] SEH 0x%08X caught, guard thread stopped (host kept alive)",
               (unsigned)GetExceptionCode());
    }
    return 0;
}

void MicGuard_Init(const wchar_t* moduleDir) {
    if (moduleDir) {
        wcsncpy_s(g_dir, _countof(g_dir), moduleDir, _TRUNCATE);
        size_t n = wcslen(g_dir);
        if (n && g_dir[n - 1] == L'\\') g_dir[n - 1] = 0;   // 去掉结尾反斜杠
    }
    if (InterlockedCompareExchange(&g_started, 1, 0) != 0) return;

    g_thread = CreateThread(NULL, 0, GuardThread, NULL, 0, NULL);
    if (g_thread) {
        // 名字给调试器/Process Explorer 看；老系统没有该 API 也不影响功能
        typedef HRESULT (WINAPI *PFN_SetThreadDescription)(HANDLE, PCWSTR);
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        if (k32) {
            PFN_SetThreadDescription p = (PFN_SetThreadDescription)
                (void*)GetProcAddress(k32, "SetThreadDescription");
            if (p) p(g_thread, L"PicoMicGuard");
        }
        CloseHandle(g_thread);
        g_thread = NULL;
    }
}
