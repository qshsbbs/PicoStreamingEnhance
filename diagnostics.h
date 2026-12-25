#pragma once
#include <windows.h>
#include <shlobj.h>
#include <wtsapi32.h>
#include <shellapi.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <string>
#include <memory>
#pragma comment(lib,"advapi32.lib")
#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"wtsapi32.lib")
#pragma comment(lib,"user32.lib")

namespace pse {
inline constexpr wchar_t Key[]=L"SOFTWARE\\PicoStreamingEnhance";
inline constexpr wchar_t Filename[]=L"PicoStreamingEnhance.log";
inline constexpr DWORD Limit=512*1024, Keep=464*1024;
inline volatile LONG forced=-1;
inline void Force(bool on) { InterlockedExchange(&forced,on?1:0); }
inline bool Enabled() {
    LONG value=forced;
    if(value>=0) return value==1;
    DWORD v=0, size=sizeof(v);
    return RegGetValueW(HKEY_LOCAL_MACHINE,Key,L"Diagnostics",RRF_RT_REG_DWORD|RRF_SUBKEY_WOW6464KEY,
                        nullptr,&v,&size)==ERROR_SUCCESS && v==1;
}
inline bool SetEnabled(bool on) {
    HKEY key=nullptr;
    if(RegCreateKeyExW(HKEY_LOCAL_MACHINE,Key,0,nullptr,0,KEY_SET_VALUE|KEY_WOW64_64KEY,
                       nullptr,&key,nullptr)!=ERROR_SUCCESS) return false;
    DWORD v=1;
    LONG result=on?RegSetValueExW(key,L"Diagnostics",0,REG_DWORD,(BYTE*)&v,sizeof(v)):
                   RegDeleteValueW(key,L"Diagnostics");
    RegCloseKey(key);
    return result==ERROR_SUCCESS || (!on && result==ERROR_FILE_NOT_FOUND);
}
struct Handle {
    HANDLE h=nullptr;
    ~Handle(){ if(h && h!=INVALID_HANDLE_VALUE) CloseHandle(h); }
};
struct DesktopUser {
    Handle token;
    bool impersonating=false;
    ~DesktopUser(){ if(impersonating) RevertToSelf(); }
    // 服务和提权安装器均先降到交互用户权限。不会用 SYSTEM 代写用户可替换的文件。
    bool Path(wchar_t (&out)[MAX_PATH]) {
#ifdef PSE_LOG_TEST
        return GetEnvironmentVariableW(L"PSE_QA_LOG",out,MAX_PATH)>0 && out[0];
#else
        DWORD session=0;
        if(!ProcessIdToSessionId(GetCurrentProcessId(),&session)) return false;
        if(session==0) {
            if(!WTSQueryUserToken(WTSGetActiveConsoleSessionId(),&token.h)) return false;
        } else {
            Handle process;
            DWORD n=0;
            TOKEN_ELEVATION elevation{};
            if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&process.h) ||
               !GetTokenInformation(process.h,TokenElevation,&elevation,sizeof(elevation),&n)) return false;
            if(elevation.TokenIsElevated) {
                // UAC 的关联令牌可能只有 Identification 级别，能取得句柄但文件访问报 1346。
                // 只使用本会话桌面的非提权身份，不能以管理员身份直接写入用户可修改的路径。
                DWORD pid=0,shellSession=0;
                if(!GetWindowThreadProcessId(GetShellWindow(),&pid) || !pid ||
                   !ProcessIdToSessionId(pid,&shellSession) || shellSession!=session) return false;
                Handle shell;
                shell.h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
                if(!shell.h || !OpenProcessToken(shell.h,TOKEN_QUERY|TOKEN_DUPLICATE,&token.h) ||
                   !GetTokenInformation(token.h,TokenElevation,&elevation,sizeof(elevation),&n) ||
                   elevation.TokenIsElevated) return false;
            }
        }
        if(token.h) {
            Handle previous;
            if(OpenThreadToken(GetCurrentThread(),TOKEN_QUERY,TRUE,&previous.h) ||
               GetLastError()!=ERROR_NO_TOKEN || !ImpersonateLoggedOnUser(token.h)) return false;
            impersonating=true;
        }
        wchar_t dir[MAX_PATH]{};
        return SUCCEEDED(SHGetFolderPathW(nullptr,CSIDL_DESKTOPDIRECTORY,token.h,SHGFP_TYPE_CURRENT,dir))
            && dir[0] && _snwprintf_s(out,MAX_PATH,_TRUNCATE,L"%s\\%s",dir,Filename)>0;
#endif
    }
};
inline bool Position(HANDLE f,LONGLONG n) {
    LARGE_INTEGER pos{}; pos.QuadPart=n;
    return SetFilePointerEx(f,pos,nullptr,FILE_BEGIN)!=FALSE;
}
inline bool Write(HANDLE f,const char* p,DWORD len) {
    DWORD n=0;
    return WriteFile(f,p,len,&n,nullptr) && n==len;
}
// 以 Windows 文件共享模式串行化跨进程写入。轮转前先判断文件归属，只保留完整行。
inline bool Append(const char* bytes,DWORD len) {
    if(!len || len>Limit-Keep) return false;
    static SRWLOCK fileLock=SRWLOCK_INIT;
    struct ScopedLock{
        SRWLOCK* l;
        explicit ScopedLock(SRWLOCK* p):l(p){AcquireSRWLockExclusive(l);}
        ~ScopedLock(){ReleaseSRWLockExclusive(l);}
    } guard(&fileLock);
    DesktopUser user;
    wchar_t path[MAX_PATH]{};
    if(!user.Path(path)) return false;
    Handle file;
    for(int i=0;i<16;++i) {
        file.h=CreateFileW(path,GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_ALWAYS,
            FILE_FLAG_OPEN_REPARSE_POINT|FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file.h!=INVALID_HANDLE_VALUE) break;
        if(GetLastError()!=ERROR_SHARING_VIOLATION) return false;
        Sleep(2);
    }
    HANDLE f=file.h;
    BY_HANDLE_FILE_INFORMATION meta{};
    LARGE_INTEGER size{};
    if(f==INVALID_HANDLE_VALUE || GetFileType(f)!=FILE_TYPE_DISK ||
       !GetFileInformationByHandle(f,&meta) || meta.nNumberOfLinks!=1 ||
       (meta.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) || !GetFileSizeEx(f,&size)) return false;
    if(size.QuadPart) {
        char prefix[5]; DWORD count=0;
        if(!ReadFile(f,prefix,5,&count,nullptr)||count!=5||memcmp(prefix,"PSE3 ",5)) return false;
    }
    if(size.QuadPart+len>Limit) {
        auto tail=std::unique_ptr<char[]>(new(std::nothrow) char[Keep]);
        DWORD count=0;
        if(!tail || !Position(f,size.QuadPart-Keep) ||
           !ReadFile(f,tail.get(),Keep,&count,nullptr) || count!=Keep) return false;
        DWORD start=0;
        while(start<Keep && tail[start++]!='\n') {}
        if(!Position(f,0) || !Write(f,tail.get()+start,Keep-start) || !SetEndOfFile(f)) return false;
    } else if(!Position(f,size.QuadPart)) return false;
    return Write(f,bytes,len);
}
inline bool Record(const SYSTEMTIME& t,DWORD tid,const wchar_t* component,const wchar_t* message) {
    wchar_t line[1600]{};
    int n=_snwprintf_s(line,_countof(line),_TRUNCATE,
        L"PSE3 %04u-%02u-%02u %02u:%02u:%02u.%03u 3.02 [%s %lu/%lu] %.1200s",
        t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds,
        component,GetCurrentProcessId(),tid,message);
    if(n<=0) return false;
    for(int i=0;i<n;++i) if(line[i]<' ') line[i]=L' ';
    char utf8[6400]{};
    int count=WideCharToMultiByte(CP_UTF8,0,line,n,utf8,sizeof(utf8)-2,nullptr,nullptr);
    if(count<=0) return false;
    utf8[count++]='\r'; utf8[count++]='\n';
    return Append(utf8,count);
}
inline bool Log(const wchar_t* component,const wchar_t* format,...) {
    if(!Enabled()) return false;
    SYSTEMTIME st{}; GetLocalTime(&st);
    wchar_t msg[1201]{};
    va_list ap; va_start(ap,format);
    _vsnwprintf_s(msg,_countof(msg),_TRUNCATE,format,ap);
    va_end(ap);
    return Record(st,GetCurrentThreadId(),component,msg);
}
enum class LogView { Ok, ReadOnly, Disabled, Desktop, Missing, Access, Explorer };
inline LogView ShowLog() {
    if(!Enabled()) return LogView::Disabled;
    // 即使用户刚删掉日志也能重新创建。写入失败时仍可定位被占用的已有文件。
    bool written=Log(L"panel",L"log.open");
    wchar_t path[MAX_PATH]{};
    {
        DesktopUser user;
        if(!user.Path(path)) return LogView::Desktop;
        DWORD attr=GetFileAttributesW(path);
        if(attr==INVALID_FILE_ATTRIBUTES)
            return GetLastError()==ERROR_FILE_NOT_FOUND ? LogView::Missing : LogView::Access;
        if(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) return LogView::Access;
    }
    // 结束临时模拟身份后再调用 Shell，避免在 COM 回调内带着模拟令牌访问资源管理器。
    HRESULT hr=E_FAIL;
    PIDLIST_ABSOLUTE item=ILCreateFromPathW(path);
    if(item) {
        hr=SHOpenFolderAndSelectItems(item,0,nullptr,0);
        ILFree(item);
    }
    if(FAILED(hr)) {
        wchar_t dir[MAX_PATH]{};
        UINT len=GetWindowsDirectoryW(dir,MAX_PATH);
        if(!len || len>=MAX_PATH) return LogView::Explorer;
        std::wstring exe=std::wstring(dir)+L"\\explorer.exe";
        std::wstring args=L"/select,\""+std::wstring(path)+L"\"";
        if((INT_PTR)ShellExecuteW(nullptr,L"open",exe.c_str(),args.c_str(),nullptr,SW_SHOWNORMAL)<=32)
            return LogView::Explorer;
    }
    return written?LogView::Ok:LogView::ReadOnly;
}
} // namespace pse
