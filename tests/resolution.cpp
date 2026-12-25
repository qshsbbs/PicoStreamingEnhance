#include "../src/encode2160.h"
#include "../service_paths.h"
#include <cassert>
#include <cstdio>
int main(){
 using namespace Encode2160;
 assert(Effective(3480,3000)==2160 && Effective(3120,3000)==1716 && Effective(2400,3000)==1600);
 for(auto site:{0x102d78,0x102db3,0x104801,0x10482f}){
    assert(Aligned(2160,64,site)==2160);
    assert(Aligned(1914,64,site)==1920);
    assert(Aligned(1716,64,site)==1728);
 }
 assert(Aligned(2160,64,0)==2176);
 assert(!Install(nullptr,&PackageFiles::Builds[0]));
 auto path=StreamingPaths::Directory()+L"\\ps_server.exe";
 auto build=PackageFiles::FindServer(path.c_str());
 if(build!=&PackageFiles::Builds[1]){puts("SKIP 10.6.7 image");return 0;}
 auto mod=LoadLibraryExW(path.c_str(),nullptr,DONT_RESOLVE_DLL_REFERENCES);
 assert(mod);
 auto p=reinterpret_cast<BYTE*>(mod);
 auto source=reinterpret_cast<int(*)(int)>(p+0x170e10);
 auto alignSize=reinterpret_cast<int(*)(int,int)>(p+0x170dd0);
 int baseline[4097];
 for(int i=0;i<=4096;i++) baseline[i]=source(i);
 assert(baseline[3480]==1914 && !Install(p,&PackageFiles::Builds[0]));
 assert(Install(p,build) && !Install(p,build));
 for(int i=0;i<=4096;i++) assert(source(i)==(i==3480?2160:baseline[i]));
 assert(alignSize(2160,64)==2176 && alignSize(1914,64)==1920);
 FreeLibrary(mod);
 puts("PASS isolated service 0..4096, four VR alignments, desktop, wrong build and duplicate rejection");
}
