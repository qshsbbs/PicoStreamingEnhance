#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <string>
#include <vector>
#include <algorithm>
#pragma comment(lib, "crypt32.lib")

namespace PackageFiles {
// 串流服务与原始 DLL 必须属于同一构建。安装包不携带 PICO 的 DLL。
struct Build {
    const wchar_t* version;
    const char* serverHash;
    const char* originalHash;
};
inline constexpr Build Builds[]={
    {L"2.2.4.4","0C7DD721D4BB2EB70062E9EA0FCE3BF5B564534ABA90DC545D8A601063A374D9",
                "904630F1ABDD94AD4116B910FB9395A1051E49797F8637988DC6A8EC91417155"},
    {L"2.4.2.0","DEB18C0D88EBF5CF7163F9370438D69762AC307269E613CF11457345751261E2",
                "06018C2EC4B992CFA5D43233249268F38B760609B26D678779CC5DAFE9C8F31A"}
};
inline bool Digest(const wchar_t* path, char (&text)[65], bool* proxy=nullptr) {
    if(proxy) *proxy=false;
    if(GetFileAttributesW(path)&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) return false;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    if(file==INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool valid=GetFileSizeEx(file,&size) && size.QuadPart>0 && size.QuadPart<32*1024*1024;
    std::vector<BYTE> bytes(valid ? DWORD(size.QuadPart) : 0);
    DWORD read=0;
    valid=valid && ReadFile(file,bytes.data(),DWORD(bytes.size()),&read,nullptr) && read==bytes.size();
    CloseHandle(file);
    if(!valid) return false;
    BYTE hash[32];
    DWORD count=sizeof(hash);
    if(!CryptHashCertificate2(L"SHA256",0,nullptr,bytes.data(),read,hash,&count) || count!=32) return false;
    for(unsigned i=0;i<count;++i) sprintf_s(text+2*i,3,"%02X",unsigned(hash[i]));
    if(proxy) {
        // 标记只鉴别代理类型，安装或恢复还必须核对同版本的原件备份。
        constexpr char marker[]="ps_common_orig.";
        *proxy=std::search(bytes.begin(),bytes.end(),marker,marker+sizeof(marker)-1)!=bytes.end();
    }
    return true;
}
inline bool Inspect(const wchar_t* path, const char* digest, bool* proxy=nullptr) {
    char text[65]{};
    return Digest(path,text,proxy) && !strcmp(text,digest);
}

inline const Build* FindServer(const wchar_t* path) {
    char text[65]{};
    if(!Digest(path,text)) return nullptr;
    for(const auto& build:Builds) if(!strcmp(text,build.serverHash)) return &build;
    return nullptr;
}
}
