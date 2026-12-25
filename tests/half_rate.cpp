#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cassert>
#include "../src/half_rate.h"
#include "../service_paths.h"

static void CheckIsolated(const HalfRate::Profile& profile, const BYTE* context) {
    auto page=static_cast<BYTE*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    assert(page);
    auto site=page+32;
    auto start=site-profile.prefix;
    memcpy(start,context,profile.length);
    BYTE expected[64]{};
    memcpy(expected,page,sizeof(expected));
    for(int i=0;i<profile.length;i++) {
        start[i]^=1;
        assert(HalfRate::Apply(site,profile));
        start[i]^=1;
        assert(!memcmp(expected,page,sizeof(expected)));
    }
    assert(HalfRate::Apply(site+1,profile));
    assert(!memcmp(expected,page,sizeof(expected)));
    DWORD old;
    assert(VirtualProtect(page,4096,PAGE_EXECUTE_READ,&old));
    assert(!HalfRate::Apply(site,profile));
    const BYTE diff[]={0x31,0xc0,0x90,0x90,0x90};
    memcpy(expected+32+profile.offset,diff,sizeof(diff));
    assert(!memcmp(expected,page,sizeof(expected)));
    assert(HalfRate::Apply(site,profile));
    MEMORY_BASIC_INFORMATION info{};
    assert(VirtualQuery(site,&info,sizeof(info)) && info.Protect==PAGE_EXECUTE_READ);
    assert(VirtualFree(page,0,MEM_RELEASE));
}
int main() {
    assert(!HalfRate::ForBuild(nullptr));
    for(auto& build:PackageFiles::Builds) {
        auto profile=HalfRate::ForBuild(&build);
        assert(profile);
        CheckIsolated(*profile,profile->context);
        printf("PASS %ls isolated notification, context rejection, protection and adjacent bytes\n",build.version);
    }
    auto path=StreamingPaths::Directory()+L"\\ps_server.exe";
    auto build=PackageFiles::FindServer(path.c_str());
    if(!build) { puts("SKIP no supported local server"); return 0; }
    auto profile=HalfRate::ForBuild(build);
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    assert(file!=INVALID_HANDLE_VALUE);
    HANDLE image=CreateFileMappingW(file,nullptr,PAGE_READONLY|SEC_IMAGE_NO_EXECUTE,0,0,nullptr);
    assert(image);
    auto base=static_cast<const BYTE*>(MapViewOfFile(image,FILE_MAP_READ,0,0,0));
    assert(base);
    CheckIsolated(*profile,base+profile->rva-profile->prefix);
    UnmapViewOfFile(base);
    CloseHandle(image);
    CloseHandle(file);
    printf("PASS %ls installed image (read-only) on isolated copy\n",build->version);
}
