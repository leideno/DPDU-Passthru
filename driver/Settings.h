#pragma once
class Settings
{
public:
	static void Load();
	static void Save();

	static void SetDisableTesterpresent(bool value);
	static void SetFixTesterpresentDestination(bool value);
	static void SetAutoRestartComm(bool value);
	static void SetShowDebugWindow(bool value);
	static void SetDebugTrafficEnabled(bool value);
	static void SetTraceCloseTimeout(int value);

	static int TraceCloseTimeout;
	static bool DisableTesterpresent;
	static bool FixTesterpresentDestination;
	static bool AutoRestartComm;
	static bool ShowDebugWindow;
	static bool DebugTrafficEnabled;
};

