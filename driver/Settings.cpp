#include "pch.h"
#include "Settings.h"
#include "Logger.h"

#include <windows.h>
#include <string>

static std::string GetSettingsPath()
{
    char profile[MAX_PATH] = {};
    DWORD len = GetEnvironmentVariableA("USERPROFILE", profile, MAX_PATH);
    std::string dir = (len > 0 && len < MAX_PATH) ? profile : "C:\\Users\\Public";
    return dir + "\\.config\\DPDUPassthru.ini";
}

int Settings::TraceCloseTimeout = 10;
bool Settings::DisableTesterpresent = false;
bool Settings::FixTesterpresentDestination = false;
bool Settings::AutoRestartComm = false;
bool Settings::ShowDebugWindow = true;
bool Settings::DebugTrafficEnabled = false;

void Settings::Load()
{
    const std::string path = GetSettingsPath();
    DisableTesterpresent = GetPrivateProfileIntA("Settings", "DisableTesterpresent", 0, path.c_str());
    FixTesterpresentDestination = GetPrivateProfileIntA("Settings", "FixTesterpresentDestination", 0, path.c_str());
    AutoRestartComm = GetPrivateProfileIntA("Settings", "AutoRestartComm", 0, path.c_str());
    ShowDebugWindow = GetPrivateProfileIntA("Settings", "ShowDebugWindow", 1, path.c_str());
    DebugTrafficEnabled = GetPrivateProfileIntA("Settings", "DebugTrafficEnabled", 0, path.c_str());
    TraceCloseTimeout = GetPrivateProfileIntA("Settings", "TraceCloseTimeout", 10, path.c_str());
    if (TraceCloseTimeout < 0 || TraceCloseTimeout > 3600)
    {
        TraceCloseTimeout = 10;
    }

    LOGGER.logInfo("Settings", "File: %s", path.c_str());
    LOGGER.logInfo("Settings", "TraceCloseTimeout: %d", TraceCloseTimeout);
    LOGGER.logInfo("Settings", "DisableTesterpresent: %d", DisableTesterpresent);
    LOGGER.logInfo("Settings", "FixTesterpresentDestination: %d", FixTesterpresentDestination);
    LOGGER.logInfo("Settings", "AutoRestartComm: %d", AutoRestartComm);
    LOGGER.logInfo("Settings", "ShowDebugWindow: %d", ShowDebugWindow);
    LOGGER.logInfo("Settings", "DebugTrafficEnabled: %d", DebugTrafficEnabled);
}

void Settings::Save()
{
    const std::string path = GetSettingsPath();
    std::string dir = path.substr(0, path.find_last_of('\\'));
    CreateDirectoryA(dir.c_str(), nullptr);

    WritePrivateProfileStringA("Settings", "DisableTesterpresent", DisableTesterpresent ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "FixTesterpresentDestination", FixTesterpresentDestination ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "AutoRestartComm", AutoRestartComm ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "ShowDebugWindow", ShowDebugWindow ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "DebugTrafficEnabled", DebugTrafficEnabled ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "TraceCloseTimeout", std::to_string(TraceCloseTimeout).c_str(), path.c_str());
}

void Settings::SetDisableTesterpresent(bool value)
{
    DisableTesterpresent = value;
    Save();
}

void Settings::SetFixTesterpresentDestination(bool value)
{
    FixTesterpresentDestination = value;
    Save();
}

void Settings::SetAutoRestartComm(bool value)
{
    AutoRestartComm = value;
    Save();
}

void Settings::SetShowDebugWindow(bool value)
{
    ShowDebugWindow = value;
    Save();
}

void Settings::SetDebugTrafficEnabled(bool value)
{
    DebugTrafficEnabled = value;
    Save();
}

void Settings::SetTraceCloseTimeout(int value)
{
    TraceCloseTimeout = (value >= 0 && value <= 3600) ? value : 10;
    Save();
}
