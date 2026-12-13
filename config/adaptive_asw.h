#pragma once
#include <string>

struct AswSettings {
    bool enabled;
    int enterFps, exitFps, holdSeconds;
};
AswSettings LoadAsw();
bool ValidAsw(const AswSettings& settings);
bool RegisterAdaptiveAsw(bool enabled);
bool ApplyAdaptiveAswRegistration(bool enabled);
int RunAdaptiveAsw();
std::string AdaptiveAswStatus();
int TogglePicoAsw(bool expected, bool nativeMode = false);
bool DriverUnlockEnabled();
