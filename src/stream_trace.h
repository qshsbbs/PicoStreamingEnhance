#pragma once
#include "../diagnostics.h"
// 只在调试安装中复用初始化线程冲刷有界队列，串流和音频路径不做新增磁盘或注册表操作。
namespace streamtrace {
struct Event { SYSTEMTIME time; DWORD tid; wchar_t msg[384]; };
inline Event pending[128]{};
inline SRWLOCK lock=SRWLOCK_INIT;
inline LONG next=0,first=0;
inline volatile LONG active=0,lost=0;
inline void Push(const wchar_t* text){
    if(!active) return;
    if(!TryAcquireSRWLockExclusive(&lock)){InterlockedIncrement(&lost);return;}
    if(next-first>=128){++first;InterlockedIncrement(&lost);}
    auto& e=pending[next++%128];
    GetLocalTime(&e.time); e.tid=GetCurrentThreadId();
    wcsncpy_s(e.msg,text,_TRUNCATE);
    ReleaseSRWLockExclusive(&lock);
}
inline void Trace(const wchar_t* fmt,...){
    if(!active) return;
    wchar_t text[384]{};va_list ap;va_start(ap,fmt);
    _vsnwprintf_s(text,_countof(text),_TRUNCATE,fmt,ap);va_end(ap);
    Push(text);
}
inline void Observe(int codec,int width,int height,int orig) {
    if(!active) return;
    static volatile LONG lastCodec=-1,lastWidth=0,lastTick=0;
    LONG now=(LONG)GetTickCount();
    if(lastCodec==codec && lastWidth==width && DWORD(now)-DWORD(lastTick)<15000) return;
    InterlockedExchange(&lastCodec,codec); InterlockedExchange(&lastWidth,width); InterlockedExchange(&lastTick,now);
    Trace(L"ApplyOverride input PCVR codec=%d (%s) size=%dx%d input_units=%d",codec,
        codec==3?L"AV1":codec==2?L"HEVC":codec==1?L"H264":L"other",width,height,orig);
}
inline void Run(){
    unsigned ticks=0;
    while(active) {
        Event e{};
        AcquireSRWLockExclusive(&lock);
        bool any=first<next;
        if(any) e=pending[first++%128];
        if(first==next) first=next=0;
        ReleaseSRWLockExclusive(&lock);
        if(any) {
            if(!pse::Record(e.time,e.tid,L"Stream",e.msg)){
                InterlockedIncrement(&lost); Sleep(250);
            }
        } else {
            Sleep(100);
        }
        if(++ticks%100==0){
            if(!pse::Enabled()){InterlockedExchange(&active,0);break;}
            LONG dropped=InterlockedExchange(&lost,0);
            if(!pse::Log(L"Stream",L"worker alive | dropped=%ld",dropped)) InterlockedExchangeAdd(&lost,dropped+1);
        }
    }
}
}
