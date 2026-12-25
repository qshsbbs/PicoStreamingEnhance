// 只运行窗口名称、采样和阈值逻辑，不启动 SteamVR、改配置或操作实际窗口。
#include "../config/adaptive_asw.cpp"
#include <cassert>
#include <cstdio>

int main() {
    for (auto title : {L"PICO Connect",L"PICO Connect LE",L"PICO互联LE",L"PICO 互联",L"PICO互聯 LE"})
        assert(IsPicoTitle(title));
    for (auto title : {L"",L"PICO",L"PICO Connect Settings",L"PICO互联LE - Chrome",L"PicoStreamingEnhance"})
        assert(!IsPicoTitle(title));
    AswSettings rule{true,45,45,10};
    assert(ValidAsw(rule));
    for (bool on : {false,true}) {
        assert(!ShouldSwitchAsw(on,0.0,rule));
        assert(!ShouldSwitchAsw(on,45.0,rule));
        assert(ShouldSwitchAsw(on,45.1,rule)==on);
        assert(ShouldSwitchAsw(on,44.9,rule)!=on);
    }
    rule.exitFps=90;
    assert(!ShouldSwitchAsw(true,65.0,rule));
    assert(ShouldSwitchAsw(true,90.1,rule));
    vr::Compositor_CumulativeStats before{},after{};
    before.m_nPid=after.m_nPid=101;
    before.m_nNumFrameSubmits=123;
    after.m_nNumFrameSubmits=188;
    assert(GameFrameRate(101,before,after,1000)==65.0);
    assert(GameFrameRate(101,before,after,2600)==0.0);
    assert(GameFrameRate(102,before,after,1000)==0.0);
    assert(GameFrameRate(101,after,before,1000)==0.0);
    puts("PASS PICO Connect / LE titles, unrelated windows, strict FPS boundaries, stale VR samples");
}
