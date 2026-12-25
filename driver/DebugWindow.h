#pragma once

#include <string>

namespace DebugWindow
{
	bool Create();
	void Destroy();
	void ScheduleClose(unsigned int seconds);
	void AppendLog(const std::string& message);
	void LogTraffic(const char* direction, const void* data, size_t length);
	void SetVisible(bool visible);
	bool IsVisible();
	void ExportCsv();
	void ExportJson();
}
