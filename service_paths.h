#pragma once
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <vector>

// 安装器、面板和 SteamVR 组件统一使用系统已注册的串流服务目录。
// 旧环境的查询权限不足时沿用默认目录，不依赖用户当前的工作目录。
namespace StreamingPaths {
inline std::wstring Directory() {
    std::wstring path;
    SC_HANDLE scm=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);
    if (scm) {
        SC_HANDLE svc=OpenServiceW(scm,L"ps_service",SERVICE_QUERY_CONFIG);
        if (svc) {
            DWORD needed=0;
            QueryServiceConfigW(svc,nullptr,0,&needed);
            if (needed && needed<=65536) {
                std::vector<BYTE> bytes(needed);
                auto cfg=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(bytes.data());
                if (QueryServiceConfigW(svc,cfg,needed,&needed) && cfg->lpBinaryPathName) {
                    int count=0;
                    LPWSTR* args=CommandLineToArgvW(cfg->lpBinaryPathName,&count);
                    if (args) {
                        wchar_t full[MAX_PATH]{};
                        DWORD n=count ? GetFullPathNameW(args[0],MAX_PATH,full,nullptr) : 0;
                        if (n && n<MAX_PATH) {
                            wchar_t* end=wcsrchr(full,L'\\');
                            if (end) {
                                *end=0;
                                std::wstring server=std::wstring(full)+L"\\ps_server.exe";
                                if (GetFileAttributesW(server.c_str())!=INVALID_FILE_ATTRIBUTES) path=full;
                            }
                        }
                        LocalFree(args);
                    }
                }
            }
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    if (!path.empty()) return path;
    for (auto base : {L"C:\\Program Files\\Streaming Service",L"C:\\Program Files (x86)\\Streaming Service"}) {
        if (GetFileAttributesW((std::wstring(base)+L"\\ps_server.exe").c_str())!=INVALID_FILE_ATTRIBUTES) return base;
    }
    return L"C:\\Program Files\\Streaming Service";
}
// 仅处理串流目录内的服务进程。同名程序或无法核对路径的进程一律跳过。
inline bool MatchesServer(HANDLE process,const std::wstring& expected) {
    wchar_t path[MAX_PATH]{};
    DWORD size=_countof(path);
    return QueryFullProcessImageNameW(process,0,path,&size) &&
           !_wcsicmp(path,expected.c_str());
}
inline std::wstring ServerPath() { return Directory()+L"\\ps_server.exe"; }
inline const wchar_t* Config() {
    static const auto file=Directory()+L"\\pico_bitrate.ini";
    return file.c_str();
}
inline const wchar_t* Status() {
    static const auto file=Directory()+L"\\pico_micguard_status.txt";
    return file.c_str();
}
}
