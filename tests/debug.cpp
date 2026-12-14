#define PSE_LOG_TEST
#include "../src/stream_trace.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>
namespace fs=std::filesystem;
int wmain(){
    auto file=fs::absolute("build")/("qa-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())+".log");
    assert(!fs::exists(file));
    SetEnvironmentVariableW(L"PSE_QA_LOG",file.c_str());
    pse::Force(false);
    assert(!pse::Log(L"qa",L"disabled")&&!fs::exists(file));
    pse::Force(true);
    {std::ofstream out(file);out<<"foreign";}
    assert(!pse::Log(L"qa",L"refuse") && fs::file_size(file)==7);
    fs::remove(file);
    assert(pse::Log(L"qa",L"first-event"));
    std::vector<std::thread> writers;
    for(int id=0;id<4;++id) writers.emplace_back([id](){
        for(int i=0;i<850;i++){
            assert(pse::Log(L"qa",L"线程 %d 序号 %d 测试内容 %s",id,i,std::wstring(100,L'测').c_str()));
            assert(fs::file_size([](){wchar_t buf[MAX_PATH]; GetEnvironmentVariableW(L"PSE_QA_LOG",buf,MAX_PATH);return fs::path(buf);}())<=pse::Limit);
            Sleep(1);
        }
    });
    for(auto& w:writers) w.join();
    streamtrace::active=1;
    std::thread t(streamtrace::Run);
    streamtrace::Observe(3,1920,1920,76800);
    Sleep(300);InterlockedExchange(&streamtrace::active,0);t.join();
    assert(pse::Log(L"qa",L"USER_MARK 标记问题时刻"));
    std::ifstream in(file,std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)),{});
    assert(bytes.size()<=pse::Limit && bytes.size()>450*1024 && bytes.rfind("PSE3 ",0)==0);
    assert(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.c_str(),-1,nullptr,0));
    assert(bytes.find("first-event")==std::string::npos && bytes.find("USER_MARK")!=std::string::npos);
    assert(bytes.find("PCVR codec=3 (AV1)")!=std::string::npos);
    for(auto p=bytes.find('\n');p!=std::string::npos && p+1<bytes.size();p=bytes.find('\n',p+1))
        assert(bytes.compare(p+1,5,"PSE3 ")==0);
    printf("PASS opt-out, foreign file protection, 4 concurrent writers, 3400 events, UTF-8, rolling %zu/524288, AV1 queue and USER_MARK\n",bytes.size());
    in.close();fs::remove(file);
}
