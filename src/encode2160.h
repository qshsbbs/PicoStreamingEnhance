#pragma once
#include "../service_builds.h"
#include <intrin.h>
#include <cmath>

namespace Encode2160 {
// 仅适配 2.4.2.0。视频源和协商描述分别调用同一组尺寸函数。
// 先安装对齐规则，最后启用有效区转换，避免半更新时产生 2176。
inline BYTE* image=nullptr;
inline const int* threshold=nullptr;
inline int Effective(int source,int split) {
    if(source==3480) return 2160;
    return source<split ? source*2/3 : source*11/20;
}
inline int Aligned(int pixels,int unit,UINT_PTR caller) {
    if(pixels==2160 && unit==64 &&
       (caller==0x102d78 || caller==0x102db3 || caller==0x104801 || caller==0x10482f))
        return 2160;
    return int(ceilf(float(pixels)/float(unit))*float(unit));
}
__declspec(noinline) inline int SourceSize(int n) {
    return Effective(n,*threshold);
}
__declspec(noinline) inline int OutputSize(int n,int unit) {
    return Aligned(n,unit,UINT_PTR(_ReturnAddress())-UINT_PTR(image));
}
inline bool Install(BYTE* module,const PackageFiles::Build* build) {
    if(!module || build!=&PackageFiles::Builds[1] || !IsProcessorFeaturePresent(PF_COMPARE_EXCHANGE128)) return false;
    constexpr BYTE original[2][16]={
        {0x48,0x83,0xec,0x38,0x0f,0x29,0x74,0x24,0x20,0x66,0x0f,0x6e,0xf2,0x66,0x0f,0x6e},
        {0x3b,0x0d,0x02,0x36,0x41,0,0x7d,0x11,0x03,0xc9,0xb8,0x56,0x55,0x55,0x55,0xf7}};
    BYTE* const sites[]={module+0x170dd0,module+0x170e10};
    const UINT_PTR sizes[]={UINT_PTR(OutputSize),UINT_PTR(SourceSize)};
    if(memcmp(sites[0],original[0],16)||memcmp(sites[1],original[1],16)) return false;
    image=module;
    threshold=reinterpret_cast<const int*>(module+0x584418);
    DWORD old=0,ignored=0;
    if(!VirtualProtect(sites[0],80,PAGE_EXECUTE_READWRITE,&old)) return false;
    alignas(16) LONG64 expected[2][2]{},updated[2][2]{};
    int count=0;
    for(int i=0;i<2;i++){
        memcpy(expected[i],original[i],16);
        // x64 函数入口，保留调用方参数和返回地址。两处都在同一个代码页。
        BYTE entry[16]={0xff,0x25,0,0,0,0};
        memcpy(entry+6,&sizes[i],8);
        memcpy(updated[i],entry,16);
        if(!_InterlockedCompareExchange128(reinterpret_cast<volatile LONG64*>(sites[i]),
                updated[i][1],updated[i][0],expected[i])) break;
        ++count;
    }
    if(count==1) _InterlockedCompareExchange128(reinterpret_cast<volatile LONG64*>(sites[0]),
            expected[0][1],expected[0][0],updated[0]);
    BOOL restored=VirtualProtect(sites[0],80,old,&ignored);
    BOOL flushed=FlushInstructionCache(GetCurrentProcess(),sites[0],80);
    return count==2 && restored && flushed;
}
}
