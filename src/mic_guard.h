// ============================================================================
//  mic_guard.h —— 麦克风延迟守卫
// ----------------------------------------------------------------------------
//  问题：PICO 互联把“把耳机麦音频灌进虚拟麦克风”这件事做成了「被动拉取」模型：
//        虚拟声卡驱动只有在有程序打开 PicoStreamingMicrophone 时才会来拉数据。
//        切换 VRChat 世界时，VRChat 会停止/重建自己的采集流，此刻没有任何客户端
//        在读该设备 -> 驱动不再拉 -> 积压堆在设备/驱动的环形缓冲里。
//        等 VRChat 恢复采集，先读到的是最旧的一段，延迟就此固化并逐次累加，
//        最终表现为“说话比口型慢一秒”。
//
//  本模块的作用：在 ps_server 进程内保持一个「常驻静默消费者」——
//        用 WASAPI 共享模式一直打开 PicoStreamingMicrophone 并持续读走数据
//        （读到的数据直接丢弃）。这样驱动永远有人拉，环形缓冲永远保持在
//        近空状态；切世界时最多抖一下，而不会固化成永久延迟。
//
//  为什么不用 VB-Cable：VB-Cable 只是“制造一个能被侦听的虚拟输出设备”，
//        真正起作用的是「有程序常驻打开并消费该麦克风」。本模块把这句话
//        直接做进 ps_server，省掉虚拟声卡和手工勾选「侦听此设备」。
// ============================================================================
#pragma once
#include <windows.h>

struct MicGuardConfig {
    int  Enable;            // 1=启用守卫
    int  IdleSleepMs;       // 事件等待超时 / 纯轮询间隔（毫秒）
    int  StatsIntervalSec;  // 状态文件 + 统计日志刷新间隔（秒）
    int  SelfHealSec;       // 连续多久没数据就主动自检/重建流（秒）
    int  FlushThresholdMs;  // 积压达到该毫秒数时一次性抽干；0=每轮都抽干
    int  LogLevel;          // 0=静默 1=关键事件 2=详细
    wchar_t DeviceMatch[128];  // 设备友好名匹配串（大小写不敏感的子串）
    wchar_t DeviceId[256];     // 精确设备 ID（非空时优先于名字匹配）
};

// 记录状态文件输出目录（ps_common.dll 所在目录），并启动守卫线程。幂等。
void MicGuard_Init(const wchar_t* moduleDir);

// 配置热更新（由 ini 变更触发）
void MicGuard_SetConfig(const MicGuardConfig& c);
