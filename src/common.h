// ============================================================================
//  common.h —— 代理 DLL 内部共享的日志接口
//  说明：LogLine / LogFmt 的实现放在 dllmain.cpp，统一写 pico_hook.log
// ============================================================================
#pragma once
#include <windows.h>

// 写一行日志（自动加时间戳、自动限长 1MB 轮转、线程安全）
void LogLine(const wchar_t* msg);

// printf 风格的日志封装（内部 1KB 缓冲，超长截断）
void LogFmt(const wchar_t* fmt, ...);

// 按需重载 ini（内部 2Hz 节流，线程安全）。守卫线程每秒调用来实现配置热生效。
void ConfigTick();
