#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <string>
#include <vector>
#include <algorithm>
#pragma comment(lib, "crypt32.lib")

namespace PackageFiles {
// 只接受经过验证的 2.2.4.4 原件。安装包不携带 PICO 的 DLL。
inline bool Inspect(const wchar_t* path, const char* digest, bool* proxy=nullptr) {
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    if(file==INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool valid=GetFileSizeEx(file,&size) && size.QuadPart>0 && size.QuadPart<32*1024*1024;
    std::vector<BYTE> bytes(valid ? DWORD(size.QuadPart) : 0);
    DWORD read=0;
    valid=valid && ReadFile(file,bytes.data(),DWORD(bytes.size()),&read,nullptr) && read==bytes.size();
    CloseHandle(file);
    if(!valid) return false;
    if(proxy) {
        // 允许已安装并且有可信备份的旧版代理升级。标记只用于鉴别文件类型。
        constexpr char marker[]="ps_common_orig.";
        *proxy=std::search(bytes.begin(),bytes.end(),marker,marker+sizeof(marker)-1)!=bytes.end();
    }
    BYTE hash[32];
    DWORD count=sizeof(hash);
    if(!CryptHashCertificate2(L"SHA256",0,nullptr,bytes.data(),read,hash,&count) || count!=32) return false;
    char text[65]{};
    for(unsigned i=0;i<count;++i) sprintf_s(text+2*i,3,"%02X",unsigned(hash[i]));
    return !strcmp(text,digest);
}

constexpr char OriginalHash[]="904630F1ABDD94AD4116B910FB9395A1051E49797F8637988DC6A8EC91417155";
constexpr char ServerHash[]="0C7DD721D4BB2EB70062E9EA0FCE3BF5B564534ABA90DC545D8A601063A374D9";
inline bool Original(const wchar_t* file) { return Inspect(file,OriginalHash); }

inline bool CanInstall(const wchar_t* target,const wchar_t* backup) {
    bool proxy=false;
    bool original=Inspect(target,OriginalHash,&proxy);
    if(GetFileAttributesW(backup)==INVALID_FILE_ATTRIBUTES)
        return original && GetLastError()==ERROR_FILE_NOT_FOUND;
    return (original || proxy) && Original(backup);
}

inline bool Backup(const wchar_t* target,const wchar_t* backup) {
    if(!CanInstall(target,backup)) return false;
    if(Original(backup)) return true;
    return CopyFileW(target,backup,TRUE) && Original(backup);
}

// 在目标所在卷上先完成写入，再替换。锁定、短写、磁盘空间不足都不能截断原有文件。
struct Temporary {
    wchar_t name[MAX_PATH]{};
    explicit Temporary(const wchar_t* target) {
        std::wstring dir(target);
        auto pos=dir.find_last_of(L"\\/");
        if(pos==std::wstring::npos || !GetTempFileNameW(dir.substr(0,pos).c_str(),L"pss",0,name))
            name[0]=0;
    }
    ~Temporary() { if(*name) DeleteFileW(name); }
    bool Commit(const wchar_t* target, bool replace=true) {
        const DWORD flags=MOVEFILE_WRITE_THROUGH|(replace ? MOVEFILE_REPLACE_EXISTING : 0);
        for(int i=0;i<24;++i) {
            if(MoveFileExW(name,target,flags)) { name[0]=0; return true; }
            DWORD error=GetLastError();
            if(error!=ERROR_SHARING_VIOLATION && error!=ERROR_ACCESS_DENIED) break;
            Sleep(200);
        }
        return false;
    }
};

inline bool Restore(const wchar_t* backup,const wchar_t* target) {
    if(!Original(backup)) return false;
    if(Original(target)) return true;
    Temporary temp(target);
    return *temp.name && CopyFileW(backup,temp.name,FALSE) && Original(temp.name) && temp.Commit(target);
}
inline bool WriteResource(int id,const wchar_t* target,bool replace=true) {
    HRSRC res=FindResourceW(nullptr,MAKEINTRESOURCEW(id),RT_RCDATA);
    if(!res) return false;
    auto data=LockResource(LoadResource(nullptr,res));
    DWORD size=SizeofResource(nullptr,res);
    if(!data || !size) return false;
    Temporary temp(target);
    if(!*temp.name) return false;
    HANDLE f=CreateFileW(temp.name,GENERIC_WRITE,0,nullptr,TRUNCATE_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE) return false;
    DWORD written=0;
    bool complete=WriteFile(f,data,size,&written,nullptr) && written==size && FlushFileBuffers(f);
    CloseHandle(f);
    return complete && temp.Commit(target,replace);
}
inline bool EnsureConfig(int id,const wchar_t* file) {
    DWORD attrs=GetFileAttributesW(file);
    if(attrs!=INVALID_FILE_ATTRIBUTES) return !(attrs&FILE_ATTRIBUTE_DIRECTORY);
    return GetLastError()==ERROR_FILE_NOT_FOUND && WriteResource(id,file,false);
}
}
