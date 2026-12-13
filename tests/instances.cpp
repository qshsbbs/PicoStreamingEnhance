#include "../single_instance.h"
#include <cstdio>
#include <cwchar>

using namespace SingleInstance;

// 使用独立测试名，不干扰实际安装或正在使用的面板。
static constexpr Identity testPanel {
    L"Local\\PicoStreamingEnhance.Test.Panel", L"Local\\PicoStreamingEnhance.Test.PanelNotice",
    L"PSETestPanel", L"PSETestPanelOld", Panel.title, Panel.message
};
static constexpr Identity testSetup {
    L"Local\\PicoStreamingEnhance.Test.Setup", L"Local\\PicoStreamingEnhance.Test.SetupNotice",
    L"PSETestSetup", L"PSETestSetupOld", Setup.title, Setup.message
};

struct Child {
    PROCESS_INFORMATION process{};
    ~Child() {
        if (!process.hProcess) return;
        if (WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT)
            TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    bool Launch(const Identity& app) {
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        wchar_t exe[32768]{};
        if (!GetModuleFileNameW(nullptr, exe, _countof(exe))) return false;
        wchar_t args[48]{};
        wcscpy_s(args, &app == &testPanel ? L"check panel" : L"check setup");
        return CreateProcessW(exe, args, nullptr, nullptr, FALSE, 0,
                              nullptr, nullptr, &startup, &process) != FALSE;
    }
    bool ExitedNormally() {
        DWORD code = 1;
        return WaitForSingleObject(process.hProcess, 5000) == WAIT_OBJECT_0 &&
               GetExitCodeProcess(process.hProcess, &code) && code == 0;
    }
};

static bool MessageMatches(HWND dialog, const wchar_t* expected) {
    HWND child = nullptr;
    while ((child = FindWindowExW(dialog, child, L"Static", nullptr)) != nullptr) {
        // 跨进程读取标准控件文字，限制窗口响应等待时间。
        wchar_t text[256]{};
        DWORD_PTR result = 0;
        if (!SendMessageTimeoutW(child, WM_GETTEXT, _countof(text), (LPARAM)text,
                                 SMTO_ABORTIFHUNG, 500, &result)) continue;
        if (wcscmp(text, expected) == 0) return true;
    }
    return false;
}

static bool CheckDuplicates(const Identity& app) {
    Child second, third;
    if (!second.Launch(app)) return false;
    // 只操作由本次测试启动的子进程窗口，并核对提示的完整正文。
    HWND dialog = nullptr;
    for (int i = 0; i < 250 && !dialog; ++i) {
        HWND hwnd = nullptr;
        while ((hwnd = FindWindowExW(nullptr, hwnd, L"#32770", app.title)) != nullptr) {
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == second.process.dwProcessId &&
                IsWindowVisible(hwnd) && MessageMatches(hwnd, app.message)) {
                dialog = hwnd;
                break;
            }
        }
        if (!dialog) Sleep(20);
    }
    if (!dialog) { puts("FAIL missing or unexpected message"); return false; }
    if (!third.Launch(app) || !third.ExitedNormally()) {
        puts("FAIL repeated prompt or launch error");
        return false;
    }
    HWND ok = FindWindowExW(dialog, nullptr, L"Button", nullptr);
    if (!ok || !PostMessageW(ok, BM_CLICK, 0, 0)) { puts("FAIL OK button"); return false; }
    if (!second.ExitedNormally()) { puts("FAIL duplicate process did not exit normally"); return false; }
    return AlreadyRunning(app);
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2) {
        Guard instance;
        return instance.Start(wcscmp(argv[1], L"panel") == 0 ? testPanel : testSetup) ? 1 : 0;
    }
    {
        Guard panel, setup;
        if (AlreadyRunning(testPanel) || AlreadyRunning(testSetup)) return 2;
        if (!panel.Start(testPanel) || !setup.Start(testSetup)) return 3;
        if (!CheckDuplicates(testPanel)) return 4;
        puts("PASS panel duplicate message and rapid relaunch");
        if (!CheckDuplicates(testSetup)) return 5;
        puts("PASS installer duplicate message and rapid relaunch");
    }
    Guard panel, setup;
    if (AlreadyRunning(testPanel) || AlreadyRunning(testSetup)) return 6;
    if (!panel.Start(testPanel) || !setup.Start(testSetup)) return 7;
    puts("PASS independent locks, exit and reopen");
    return 0;
}
