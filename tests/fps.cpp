#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <string>

namespace fs = std::filesystem;
using Read = int (*)(void*);
using Write = int* (*)(void*);

static int Child(const wchar_t* path, bool legacy) {
    // 仅在子进程内隔离诊断开关，测试不得写入用户桌面。
    HKEY view=nullptr;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Environment",0,KEY_READ,&view) ||
       RegOverridePredefKey(HKEY_LOCAL_MACHINE,view)) return 2;
    HMODULE dll=LoadLibraryW(path);
    if(!dll) return 3;
    auto write=reinterpret_cast<Write>(GetProcAddress(dll,"?fps@VideoCodecConfig@ps_common@@QEAAAEAHXZ"));
    auto read=reinterpret_cast<Read>(GetProcAddress(dll,"?fps@VideoCodecConfig@ps_common@@QEBAHXZ"));
    auto get=reinterpret_cast<Read>(GetProcAddress(dll,"?GetFps_@VideoCodecConfig@ps_common@@QEBAHXZ"));
    auto bitrate=reinterpret_cast<Read>(GetProcAddress(dll,"?GetBitrate_@VideoCodecConfig@ps_common@@QEBAHXZ"));
    if(!write || !read || !get || !bitrate) return 4;
    int fields[64]={2,0,2160,2160,10240,45};
    for(int n=0;n<300 && bitrate(fields)==10240;++n) Sleep(10);
    if(bitrate(fields)==10240 || get(fields)!=(legacy ? 90 : 45)) return 5;
    // 10.6.7 会通过引用写帧率，直接复制配置给编码器，中间不会再次调用访问器。
    for(int width : {1920,0,2160}) {
        fields[2]=width;
        fields[3]=width==1920 ? 1088 : width;
        for(int fps : {60,72,90,120,45,30}) {
            fields[5]=0;
            int* ref=write(fields);
            *ref=fps;
            int copy=fields[5];
            if(ref!=fields+5 || copy!=fps) {
                printf("FAIL width=%d requested=%d copied=%d alias=%d legacy=%d\n",width,fps,copy,ref==fields+5,legacy);
                return 6;
            }
            int target=(legacy && width==2160 && fps==45) ? 90 : fps;
            if(read(fields)!=target || get(fields)!=target) return 7;
            fields[5]=80;
            if(*write(fields)!=80) return 8;
        }
    }
    printf("PASS immediate FPS copy, desktop, uninitialized size, PCVR, address reuse, legacy=%d\n",legacy);
    return 0;
}

int wmain(int argc,wchar_t** argv) {
    if(argc==3) return Child(argv[1],*argv[2]==L'1');
    auto dir=fs::absolute(L"build")/(L"fps-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    if(!fs::create_directory(dir)) return 9;
    auto dll=dir/L"ps_common.dll";
    fs::copy_file(L"build\\ps_common.dll",dll);
    int status=0;
    for(int mode : {0,1}) {
        std::ofstream ini(dir/L"pico_bitrate.ini");
        ini<<"[Bitrate]\nEnableOverride=1\nH265_Mbps=300\nLogLevel=0\n[MicGuard]\nEnable=0\n[Fps]\nEnableUnlock="<<mode<<"\nTargetFps=90\nExperimentalDriverUnlock=0\n";
        ini.close();
        if(!ini) return 10;
        std::wstring cmd=L"\""+std::wstring(argv[0])+L"\" \""+dll.wstring()+L"\" "+std::to_wstring(mode);
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if(!CreateProcessW(argv[0],cmd.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&pi)) return 11;
        CloseHandle(pi.hThread);
        if(WaitForSingleObject(pi.hProcess,10000)!=WAIT_OBJECT_0) {
            TerminateProcess(pi.hProcess,12);
            WaitForSingleObject(pi.hProcess,3000);
            status=12;
        }
        DWORD code=0;
        if(!GetExitCodeProcess(pi.hProcess,&code) || code) status=code ? int(code) : 13;
        CloseHandle(pi.hProcess);
    }
    fs::remove_all(dir);
    return status;
}
