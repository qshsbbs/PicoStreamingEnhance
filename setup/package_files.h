#pragma once
#include "../service_builds.h"

namespace PackageFiles {
inline bool Original(const wchar_t* file,const Build& build) { return Inspect(file,build.originalHash); }
inline const Build* FindOriginal(const wchar_t* file) {
    for(const auto& build:Builds) if(Original(file,build)) return &build;
    return nullptr;
}
inline bool Missing(const wchar_t* file) {
    return GetFileAttributesW(file)==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND;
}
inline std::wstring Archive(const wchar_t* backup,const Build& previous) {
    std::wstring path(backup);
    return path.substr(0,path.find_last_of(L"\\/")+1)+L"ps_common_orig."+previous.version+L".dll";
}

inline bool CanInstall(const wchar_t* target,const wchar_t* backup,const Build& build) {
    bool proxy=false;
    if(!Inspect(target,build.originalHash,&proxy)) return proxy && Original(backup,build);
    if(Missing(backup) || Original(backup,build)) return true;
    const Build* previous=FindOriginal(backup);
    if(!previous) return false;
    const auto archive=Archive(backup,*previous);
    return Missing(archive.c_str()) || Original(archive.c_str(),*previous);
}

inline bool CanRestore(const wchar_t* backup,const wchar_t* target,const Build& build) {
    bool proxy=false;
    // PICO 自行升级后可能已恢复原厂 DLL，此时卸载面板无需覆盖任何组件。
    return Inspect(target,build.originalHash,&proxy) || (proxy && Original(backup,build));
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

inline bool Backup(const wchar_t* target,const wchar_t* backup,const Build& build) {
    if(!CanInstall(target,backup,build)) return false;
    if(Original(backup,build)) return true;
    if(!Original(target,build)) return false;
    const Build* previous=FindOriginal(backup);
    if(previous) {
        // 先保存并复核旧版原件，再原子替换活动备份。已有同名归档只读复用。
        const auto archive=Archive(backup,*previous);
        if(Missing(archive.c_str())) {
            Temporary saved(archive.c_str());
            if(!*saved.name || !CopyFileW(backup,saved.name,FALSE) || !Original(saved.name,*previous) ||
               !saved.Commit(archive.c_str(),false)) return false;
        }
        if(!Original(archive.c_str(),*previous)) return false;
    }
    Temporary temp(backup);
    return *temp.name && CopyFileW(target,temp.name,FALSE) && Original(temp.name,build) &&
           (!previous || Original(backup,*previous)) && temp.Commit(backup,previous!=nullptr) &&
           Original(backup,build);
}
inline bool Restore(const wchar_t* backup,const wchar_t* target,const Build& build) {
    if(Original(target,build)) return true;
    if(!CanRestore(backup,target,build)) return false;
    Temporary temp(target);
    return *temp.name && CopyFileW(backup,temp.name,FALSE) && Original(temp.name,build) &&
           CanRestore(backup,target,build) && temp.Commit(target) && Original(target,build);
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
