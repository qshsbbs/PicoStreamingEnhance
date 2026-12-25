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
static fs::path LocalOriginal(const fs::path& service,const PackageFiles::Build& build) {
    auto backup=service/L"ps_common_orig.dll";
    for(auto path : {service/L"ps_common.dll",backup,fs::path(PackageFiles::Archive(backup.c_str(),build))})
        if(PackageFiles::Original(path.c_str(),build)) return path;
    return {};
}
static void CheckMigration(const fs::path& dir,const fs::path& current,const PackageFiles::Build& build,
                           const fs::path& prior,const PackageFiles::Build& previous) {
    auto target=dir/L"ps_common.dll", backup=dir/L"ps_common_orig.dll";
    auto archive=dir/(std::wstring(L"ps_common_orig.")+previous.version+L".dll");
    fs::copy_file(current,target);
    fs::copy_file(prior,backup);
    // 官方更新已覆盖代理时，即使旧备份还在，卸载也不能把旧版 DLL 写回去。
    assert(PackageFiles::Restore(backup.c_str(),target.c_str(),build));
    assert(PackageFiles::Original(target.c_str(),build));
    assert(!PackageFiles::CanInstall(target.c_str(),backup.c_str(),previous));
    assert(!PackageFiles::Restore(backup.c_str(),target.c_str(),previous));
    {std::ofstream invalid(archive); invalid<<"keep";}
    assert(!PackageFiles::Backup(target.c_str(),backup.c_str(),build));
    assert(fs::file_size(archive)==4 && PackageFiles::Original(backup.c_str(),previous));
    fs::remove(archive);
    assert(PackageFiles::WriteResource(101,target.c_str()));
    assert(!PackageFiles::Backup(target.c_str(),backup.c_str(),build));
    assert(!PackageFiles::Restore(backup.c_str(),target.c_str(),build));
    assert(fs::file_size(target)==fs::file_size(L"build\\ps_common.dll"));
    assert(!fs::exists(archive));
    fs::copy_file(current,target,fs::copy_options::overwrite_existing);
    for(int i=0;i<2;++i) {
        if(i) fs::copy_file(prior,backup,fs::copy_options::overwrite_existing);
        assert(PackageFiles::Backup(target.c_str(),backup.c_str(),build));
        assert(PackageFiles::Original(archive.c_str(),previous));
        assert(PackageFiles::Original(backup.c_str(),build));
        assert(PackageFiles::WriteResource(101,target.c_str()));
        assert(PackageFiles::Restore(backup.c_str(),target.c_str(),build));
        assert(PackageFiles::Original(target.c_str(),build));
    }
    fs::remove(archive);
    fs::remove(backup);
    fs::remove(target);
    printf("PASS migration %ls -> %ls, archive conflict, stale proxy rejection, rollback\n",previous.version,build.version);
}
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
    wchar_t self[MAX_PATH]{};
    assert(GetModuleFileNameW(nullptr,self,MAX_PATH)>0);
    assert(StreamingPaths::MatchesServer(GetCurrentProcess(),self));
    assert(!StreamingPaths::MatchesServer(GetCurrentProcess(),StreamingPaths::ServerPath()));
    assert(!StreamingPaths::MatchesServer(nullptr,self));
    puts("PASS process image path match, mismatch and unavailable handle");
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
    const auto* build=PackageFiles::FindServer((service/L"ps_server.exe").c_str());
    if(!build) {
        puts("SKIP local backup test: no supported PICO installation");
        return 0;
    }
    const auto original=LocalOriginal(service,*build);
    assert(!original.empty());
    assert(!PackageFiles::FindServer(original.c_str()));
    auto dir=fs::absolute(L"build")/(L"test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    assert(fs::create_directory(dir));
    auto target=dir/L"ps_common.dll", backup=dir/L"ps_common_orig.dll", cfg=dir/L"pico_bitrate.ini";
    fs::copy_file(original,target);
    assert(PackageFiles::Restore(backup.c_str(),target.c_str(),*build));
    assert(!fs::exists(backup));
    assert(PackageFiles::Backup(target.c_str(),backup.c_str(),*build));
    assert(PackageFiles::Original(backup.c_str(),*build));
    assert(PackageFiles::WriteResource(101,target.c_str()));
    assert(PackageFiles::Backup(target.c_str(),backup.c_str(),*build));
    assert(PackageFiles::Original(backup.c_str(),*build));
    assert(!PackageFiles::CanInstall(target.c_str(),(dir/L"missing.dll").c_str(),*build));
    assert(!PackageFiles::Restore((dir/L"missing.dll").c_str(),target.c_str(),*build));
    assert(PackageFiles::EnsureConfig(104,cfg.c_str()));
    assert(fs::file_size(cfg)==fs::file_size(L"pico_bitrate.ini"));
    assert(GetPrivateProfileIntW(L"Bitrate",L"Encode2160",-1,cfg.c_str())==0);
    {std::ofstream custom(cfg); custom<<"[Bitrate]\nAV1_Mbps=237\nEncode2160=1\n[MicGuard]\nDeviceMatch=TestMic\n";}
    assert(PackageFiles::EnsureConfig(104,cfg.c_str()));
    assert(GetPrivateProfileIntW(L"Bitrate",L"AV1_Mbps",0,cfg.c_str())==237);
    assert(GetPrivateProfileIntW(L"Bitrate",L"Encode2160",-1,cfg.c_str())==1);
    puts("PASS Encode2160 default off and upgrade preserves on");
    assert(!PackageFiles::CanInstall(target.c_str(),cfg.c_str(),*build));
    assert(!PackageFiles::Restore(cfg.c_str(),target.c_str(),*build));
    assert(!PackageFiles::CanInstall(cfg.c_str(),backup.c_str(),*build));
    assert(!PackageFiles::Restore(backup.c_str(),cfg.c_str(),*build));
    assert(!PackageFiles::WriteResource(999,target.c_str()));
    assert(fs::file_size(target)==fs::file_size(L"build\\ps_common.dll"));
    assert(PackageFiles::Restore(backup.c_str(),target.c_str(),*build));
    assert(PackageFiles::Original(target.c_str(),*build));
    assert(PackageFiles::Original(backup.c_str(),*build));
    fs::remove(cfg);
    fs::remove(target);
    fs::remove(backup);
    for(const auto& other:PackageFiles::Builds) {
        if(&other==build) continue;
        const auto prior=LocalOriginal(service,other);
        if(prior.empty()) {
            printf("SKIP migration: no local %ls original\n",other.version);
            continue;
        }
        CheckMigration(dir,original,*build,prior,other);
        CheckMigration(dir,prior,other,original,*build);
    }
    assert(fs::remove(dir));
    puts("PASS isolated backup, upgrade, config preservation, corrupt/missing backup rejection, restore");
}
