#include "pch.h"
#include "Settings.h"
#include "Logger.h"

#include <windows.h>
#include <string>

#define SETTINGS_FILE "C:\\Users\\Public\\dpdu_settings.ini"

bool Settings::DisableTesterpresent = false;
bool Settings::FixTesterpresentDestination = false;
bool Settings::AutoRestartComm = false;
int Settings::TraceCloseTimeout = 10;
bool Settings::ShowDebugWindow = true;
bool Settings::DebugTrafficEnabled = false;

void Settings::Load()
{
    DisableTesterpresent = GetPrivateProfileIntA("Settings", "DisableTesterpresent", 0, SETTINGS_FILE);
    FixTesterpresentDestination = GetPrivateProfileIntA("Settings", "FixTesterpresentDestination", 0, SETTINGS_FILE);
    AutoRestartComm = GetPrivateProfileIntA("Settings", "AutoRestartComm", 0, SETTINGS_FILE);
    ShowDebugWindow = GetPrivateProfileIntA("Settings", "ShowDebugWindow", 1, SETTINGS_FILE);
    DebugTrafficEnabled = GetPrivateProfileIntA("Settings", "DebugTrafficEnabled", 0, SETTINGS_FILE);
    TraceCloseTimeout = GetPrivateProfileIntA("Settings", "TraceCloseTimeout", 10, SETTINGS_FILE);
    if (TraceCloseTimeout < 0 || TraceCloseTimeout > 3600)
    {
        TraceCloseTimeout = 10;
    }

    LOGGER.logInfo("Settings", "TraceCloseTimeout: %d", TraceCloseTimeout);
    LOGGER.logInfo("Settings", "DisableTesterpresent: %d", DisableTesterpresent);
    LOGGER.logInfo("Settings", "FixTesterpresentDestination: %d", FixTesterpresentDestination);
    LOGGER.logInfo("Settings", "AutoRestartComm: %d", AutoRestartComm);
    LOGGER.logInfo("Settings", "ShowDebugWindow: %d", ShowDebugWindow);
    LOGGER.logInfo("Settings", "DebugTrafficEnabled: %d", DebugTrafficEnabled);
}

void Settings::Save()
{
    // Persist all settings
    WritePrivateProfileStringA("Settings", "DisableTesterpresent", DisableTesterpresent ? "1" : "0", SETTINGS_FILE);
    WritePrivateProfileStringA("Settings", "FixTesterpresentDestination", FixTesterpresentDestination ? "1" : "0", SETTINGS_FILE);
    WritePrivateProfileStringA("Settings", "AutoRestartComm", AutoRestartComm ? "1" : "0", SETTINGS_FILE);
    WritePrivateProfileStringA("Settings", "ShowDebugWindow", ShowDebugWindow ? "1" : "0", SETTINGS_FILE);
    WritePrivateProfileStringA("Settings", "DebugTrafficEnabled", DebugTrafficEnabled ? "1" : "0", SETTINGS_FILE);
    WritePrivateProfileStringA("Settings", "TraceCloseTimeout", std::to_string(TraceCloseTimeout).c_str(), SETTINGS_FILE);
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

