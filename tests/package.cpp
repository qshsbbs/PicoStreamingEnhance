#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <vector>
#include <cassert>
#include <filesystem>
#include <fstream>
#include "../setup/package_files.h"
#include "../service_paths.h"
namespace fs = std::filesystem;
static void Check(HMODULE mod,int id,const wchar_t* file) {
    auto res=FindResourceW(mod,MAKEINTRESOURCEW(id),RT_RCDATA);
    assert(res);
    auto data=LockResource(LoadResource(mod,res));
    auto size=SizeofResource(mod,res);
    assert(data&&size);
    FILE* f=nullptr;
    assert(!_wfopen_s(&f,file,L"rb"));
    std::vector<BYTE> bytes(size);
    assert(fread(bytes.data(),1,size,f)==size);
    assert(fgetc(f)==EOF);
    fclose(f);
    assert(memcmp(data,bytes.data(),size)==0);
    printf("PASS RCDATA %d, %lu bytes -> %ls\n",id,size,file);
}
int wmain(int argc,wchar_t** argv){
    assert(argc==3);
    auto setup=LoadLibraryExW(argv[1],nullptr,LOAD_LIBRARY_AS_DATAFILE|LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    auto panel=LoadLibraryExW(argv[2],nullptr,LOAD_LIBRARY_AS_DATAFILE|LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    assert(panel&&setup);
    Check(setup,101,L"build\\ps_common.dll");
    assert(!FindResourceW(setup,MAKEINTRESOURCEW(102),RT_RCDATA));
    Check(setup,103,L"config\\build\\PicoStreamingEnhance.exe");
    Check(setup,104,L"pico_bitrate.ini");
    Check(setup,201,L"stream-horizon.png");
    Check(panel,200,L"config\\web\\index.html");
    Check(panel,201,L"stream-horizon.png");
    assert(FindResourceW(setup,MAKEINTRESOURCEW(700),RT_DIALOG));
    for(auto binary : {panel,setup}){
        Check(binary,202,L"LICENSE");
        Check(binary,203,L"config\\sdk\\LICENSE-OpenVR.txt");
        Check(binary,204,L"config\\sdk\\WebView2.LICENSE.txt");
        Check(binary,205,L"config\\sdk\\WebView2.NOTICE.txt");
    }
    FreeLibrary(panel);
    FreeLibrary(setup);

    // 下列测试只读已安装的原件，所有写入均在本次新建的测试目录中。
    const fs::path service=StreamingPaths::Directory();
    auto original=service/L"ps_common_orig.dll";
    if(!PackageFiles::Original(original.c_str())) original=service/L"ps_common.dll";
    if(!PackageFiles::Original(original.c_str())) {
        puts("SKIP local backup test: no supported PICO installation");
        return 0;
    }
    assert(PackageFiles::Inspect((service/L"ps_server.exe").c_str(),PackageFiles::ServerHash));
    auto dir=fs::absolute(L"build")/(L"test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    assert(fs::create_directory(dir));
    auto target=dir/L"ps_common.dll", backup=dir/L"ps_common_orig.dll", cfg=dir/L"pico_bitrate.ini";
    fs::copy_file(original,target);
    assert(PackageFiles::Backup(target.c_str(),backup.c_str()));
    assert(PackageFiles::Original(backup.c_str()));
    assert(PackageFiles::WriteResource(101,target.c_str()));
    assert(PackageFiles::Backup(target.c_str(),backup.c_str()));
    assert(PackageFiles::Original(backup.c_str()));
    assert(!PackageFiles::CanInstall(target.c_str(),(dir/L"missing.dll").c_str()));
    assert(PackageFiles::EnsureConfig(104,cfg.c_str()));
    assert(fs::file_size(cfg)==fs::file_size(L"pico_bitrate.ini"));
    {std::ofstream custom(cfg); custom<<"[Bitrate]\nAV1_Mbps=237\n[MicGuard]\nDeviceMatch=TestMic\n";}
    assert(PackageFiles::EnsureConfig(104,cfg.c_str()));
    assert(GetPrivateProfileIntW(L"Bitrate",L"AV1_Mbps",0,cfg.c_str())==237);
    assert(!PackageFiles::CanInstall(target.c_str(),cfg.c_str()));
    assert(!PackageFiles::Restore(cfg.c_str(),target.c_str()));
    assert(!PackageFiles::WriteResource(999,target.c_str()));
    assert(fs::file_size(target)==fs::file_size(L"build\\ps_common.dll"));
    assert(PackageFiles::Restore(backup.c_str(),target.c_str()));
    assert(PackageFiles::Original(target.c_str()));
    assert(PackageFiles::Original(backup.c_str()));
    fs::remove(cfg);
    fs::remove(target);
    fs::remove(backup);
    assert(fs::remove(dir));
    puts("PASS isolated backup, upgrade, config preservation, corrupt/missing backup rejection, restore");
}
