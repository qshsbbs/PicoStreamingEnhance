#pragma once
#include "../service_builds.h"
#include <intrin.h>

namespace HalfRate {
struct Profile {
    DWORD rva;                 // 对齐后的原子写入地址
    int prefix, offset, width, length;
    BYTE context[22];
};
inline constexpr Profile legacy{0xc13f0,3,0,8,18,
    {0x49,0x8b,0xce,0xe8,0x0b,0xff,0xf9,0xff,0x88,0x45,0xaf,0x48,0x8b,0xbe,0x38,0x02,0x00,0x00}};
inline constexpr Profile current{0xd5cf0,0,7,16,22,
    {0xcb,0xff,0x50,0x08,0x49,0x8b,0xce,0xe8,0xf4,0x30,0xf9,0xff,0x88,0x45,0xaf,0x48,0x8b,0xbe,0x58,0x02,0x00,0x00}};

inline const Profile* ForBuild(const PackageFiles::Build* build) {
    if(!build) return nullptr;
    if(!wcscmp(build->version,L"2.2.4.4")) return &legacy;
    if(!wcscmp(build->version,L"2.4.2.0")) return &current;
    return nullptr;
}

inline const wchar_t* Apply(BYTE* site,const Profile& profile) {
    if(reinterpret_cast<UINT_PTR>(site)%profile.width ||
       memcmp(site-profile.prefix,profile.context,profile.length))
        return L"instruction context differs";
    // 2.4.2.0 的调用横跨两个 8 字节区间。一次比较并交换，避免线程看到部分更新。
    if(profile.width==16 && !IsProcessorFeaturePresent(PF_COMPARE_EXCHANGE128))
        return L"atomic 16-byte exchange unavailable";
    alignas(16) LONG64 expected[2]{}, desired[2]{};
    memcpy(expected,profile.context+profile.prefix,profile.width);
    memcpy(desired,expected,sizeof(expected));
    constexpr BYTE returnFalse[]={0x31,0xc0,0x90,0x90,0x90};
    memcpy(reinterpret_cast<BYTE*>(desired)+profile.offset,returnFalse,sizeof(returnFalse));
    DWORD protection=0, previous=0;
    if(!VirtualProtect(site,profile.width,PAGE_EXECUTE_READWRITE,&protection))
        return L"could not write driver notification";
    auto dest=reinterpret_cast<volatile LONG64*>(site);
    bool changed=profile.width==16
        ? _InterlockedCompareExchange128(dest,desired[1],desired[0],expected)!=0
        : InterlockedCompareExchange64(dest,desired[0],expected[0])==expected[0];
    BOOL restored=VirtualProtect(site,profile.width,protection,&previous);
    BOOL flushed=FlushInstructionCache(GetCurrentProcess(),site,profile.width);
    if(!restored || !flushed) return L"page protection or cache refresh failed";
    return changed ? nullptr : L"instruction bytes changed before install";
}
}
