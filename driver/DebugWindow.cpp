#include "pch.h"
#include "DebugWindow.h"
#include "Settings.h"

#include <windows.h>
#include <commdlg.h>
#include <richedit.h>

#include <queue>
#include <deque>
#include <mutex>
#include <string>
#include <sstream>
#include <iomanip>
#include <future>
#include <memory>
#include <thread>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <vector>

namespace
{
	constexpr UINT kDebugTimerId = 1001;
	constexpr UINT kAppendMessage = WM_APP + 1;
	constexpr UINT kQuitMessage = WM_APP + 2;
	constexpr UINT kAutoCloseTimerId = 1002;
	constexpr int kExportCsvId = 2001;
	constexpr int kExportJsonId = 2002;
	constexpr int kClearId = 2003;
	constexpr int kToolbarHeight = 28;
	const wchar_t* kWindowClassName = L"DPDUShimDebugWindow";
	constexpr size_t kMaxQueuedLines = 5000;
	constexpr size_t kMaxRecords = 20000;
	constexpr int kMaxEditChars = 100000;

	struct TraceRecord
	{
		std::string Timestamp;
		std::string Level;
		std::string Text;
	};

	struct QueuedLine
	{
		std::wstring Text;
		COLORREF Color;
	};

	std::mutex g_lifecycleMutex;
	std::mutex g_windowMutex;
	std::mutex g_queueMutex;
	std::queue<QueuedLine> g_logQueue;
	std::deque<TraceRecord> g_records;
	HWND g_windowHandle = nullptr;
	HWND g_editHandle = nullptr;
	std::thread g_uiThread;
	HMODULE g_richeditDll = nullptr;
	bool g_autoClosePending = false;
	DWORD g_autoCloseDeadline = 0;
	std::mutex g_uiExitMutex;
	std::condition_variable g_uiExitCv;
	bool g_uiThreadRunning = false;

	void AbortAutoClose(HWND hwnd)
	{
		if (g_autoClosePending)
		{
			g_autoClosePending = false;
			KillTimer(hwnd, kAutoCloseTimerId);
			SetWindowTextW(hwnd, L"D-PDU Passthru Trace");
			DebugWindow::AppendLog("[INFO ] Trace auto-close cancelled");
		}
	}

	std::wstring ToWide(const std::string& value)
	{
		if (value.empty())
		{
			return std::wstring();
		}

		int required = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
		std::wstring wide(static_cast<size_t>(required > 0 ? required : 0), L'\0');
		if (required > 0)
		{
			MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, &wide[0], required);
		}
		if (!wide.empty() && wide.back() == L'\0')
		{
			wide.pop_back();
		}
		return wide;
	}

	std::string NowTimestamp()
	{
		SYSTEMTIME st = {};
		GetLocalTime(&st);
		char buf[32] = {};
		snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d ",
			st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
		return buf;
	}

	void SetTextColor(HWND edit, COLORREF color)
	{
		CHARFORMATW cf = {};
		cf.cbSize = sizeof(cf);
		cf.dwMask = CFM_COLOR;
		cf.crTextColor = color;
		cf.dwEffects = 0;
		SendMessageW(edit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&cf));
	}

	void AppendBatch(HWND edit, COLORREF color, const std::wstring& text)
	{
		if (text.empty())
		{
			return;
		}
		const int length = GetWindowTextLengthW(edit);
		SendMessageW(edit, EM_SETSEL, static_cast<WPARAM>(length), static_cast<LPARAM>(length));
		if (g_richeditDll != nullptr)
		{
			SetTextColor(edit, color);
		}
		SendMessageW(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
	}

	void DrainQueue()
	{
		HWND edit = g_editHandle;
		if (edit == nullptr)
		{
			return;
		}

		std::vector<QueuedLine> lines;
		{
			std::lock_guard<std::mutex> lock(g_queueMutex);
			while (!g_logQueue.empty())
			{
				lines.push_back(std::move(g_logQueue.front()));
				g_logQueue.pop();
			}
		}
		if (lines.empty())
		{
			return;
		}

		if (GetWindowTextLengthW(edit) > kMaxEditChars)
		{
			SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));
		}

		// Group consecutive lines with the same color into one EM_REPLACESEL.
		std::wstring batch;
		COLORREF batchColor = lines.front().Color;
		for (const auto& line : lines)
		{
			if (line.Color != batchColor)
			{
				AppendBatch(edit, batchColor, batch);
				batch.clear();
				batchColor = line.Color;
			}
			batch += line.Text;
			batch += L"\r\n";
		}
		AppendBatch(edit, batchColor, batch);
	}

	std::string CsvEscape(const std::string& value)
	{
		std::string out = "\"";
		for (char c : value)
		{
			if (c == '"')
			{
				out += "\"\"";
			}
			else
			{
				out += c;
			}
		}
		out += '"';
		return out;
	}

	std::string JsonEscape(const std::string& value)
	{
		std::string out;
		for (unsigned char c : value)
		{
			switch (c)
			{
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\r': out += "\\r"; break;
			case '\n': out += "\\n"; break;
			case '\t': out += "\\t"; break;
			default:
				if (c < 0x20)
				{
					char buf[8] = {};
					snprintf(buf, sizeof(buf), "\\u%04x", c);
					out += buf;
				}
				else
				{
					out += static_cast<char>(c);
				}
				break;
			}
		}
		return out;
	}

	std::wstring SaveFilePath(const wchar_t* title, const wchar_t* defaultName, const wchar_t* filter)
	{
		wchar_t path[MAX_PATH] = {};
		DWORD len = GetEnvironmentVariableW(L"USERPROFILE", path, MAX_PATH);
		if (len == 0 || len >= MAX_PATH - 20)
		{
			wcscpy_s(path, L"C:\\Users\\Public\\");
		}
		else
		{
			wcscat_s(path, L"\\");
		}
		wcscat_s(path, defaultName);

		OPENFILENAMEW ofn = {};
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = g_windowHandle;
		ofn.lpstrFilter = filter;
		ofn.nFilterIndex = 1;
		ofn.lpstrFile = path;
		ofn.nMaxFile = MAX_PATH;
		ofn.lpstrTitle = title;
		ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

		if (GetSaveFileNameW(&ofn) != TRUE)
		{
			return std::wstring();
		}
		return path;
	}

	std::deque<TraceRecord> SnapshotRecords()
	{
		std::lock_guard<std::mutex> lock(g_queueMutex);
		return g_records;
	}

	void ExportTrace(bool json)
	{
		std::deque<TraceRecord> records = SnapshotRecords();

		const std::wstring path = json
			? SaveFilePath(L"Export trace as JSON", L"dpdu_trace.json", L"JSON (*.json)\0*.json\0All Files (*.*)\0*.*\0\0")
			: SaveFilePath(L"Export trace as CSV", L"dpdu_trace.csv", L"CSV (*.csv)\0*.csv\0All Files (*.*)\0*.*\0\0");
		if (path.empty())
		{
			return;
		}

		std::string content;
		if (json)
		{
			content += "[\r\n";
			for (size_t i = 0; i < records.size(); ++i)
			{
				const auto& r = records[i];
				content += "  {\"timestamp\": \"" + JsonEscape(r.Timestamp)
					+ "\", \"level\": \"" + JsonEscape(r.Level)
					+ "\", \"message\": \"" + JsonEscape(r.Text) + "\"}"
					+ (i + 1 < records.size() ? "," : "") + "\r\n";
			}
			content += "]\r\n";
		}
		else
		{
			content += "timestamp,level,message\r\n";
			for (const auto& r : records)
			{
				content += CsvEscape(r.Timestamp) + ',' + CsvEscape(r.Level) + ','
					+ CsvEscape(r.Text) + "\r\n";
			}
		}

		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			return;
		}
		DWORD written = 0;
		WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
		CloseHandle(file);
	}

	LRESULT CALLBACK DebugWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		switch (message)
		{
		case WM_CREATE:
		{
			const wchar_t* className = L"EDIT";
			if (g_richeditDll != nullptr)
			{
				className = MSFTEDIT_CLASS;
			}
			else if (LoadLibraryW(L"riched20.dll") != nullptr)
			{
				g_richeditDll = LoadLibraryW(L"riched20.dll");
				className = RICHEDIT_CLASSW;
			}
			if (g_richeditDll == nullptr)
			{
				g_richeditDll = LoadLibraryW(L"msftedit.dll");
				if (g_richeditDll != nullptr)
				{
					className = MSFTEDIT_CLASS;
				}
			}

			CreateWindowExW(0, L"BUTTON", L"Export CSV", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
				4, 3, 90, 22, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kExportCsvId)),
				GetModuleHandleW(nullptr), nullptr);
			CreateWindowExW(0, L"BUTTON", L"Export JSON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
				98, 3, 95, 22, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kExportJsonId)),
				GetModuleHandleW(nullptr), nullptr);
			CreateWindowExW(0, L"BUTTON", L"Clear", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
				197, 3, 70, 22, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kClearId)),
				GetModuleHandleW(nullptr), nullptr);

			RECT clientRect = { 0 };
			GetClientRect(hwnd, &clientRect);
			g_editHandle = CreateWindowExW(
				WS_EX_CLIENTEDGE,
				className,
				L"",
				WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
				0,
				kToolbarHeight,
				clientRect.right - clientRect.left,
				clientRect.bottom - clientRect.top - kToolbarHeight,
				hwnd,
				nullptr,
				GetModuleHandleW(nullptr),
				nullptr);

			if (g_editHandle != nullptr)
			{
				SendMessageW(g_editHandle, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
				if (g_richeditDll != nullptr)
				{
					CHARFORMATW cf = {};
					cf.cbSize = sizeof(cf);
					cf.dwMask = CFM_FACE | CFM_SIZE;
					cf.yHeight = 160;
					wcscpy_s(cf.szFaceName, L"Segoe UI");
					SendMessageW(g_editHandle, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
				}
			}
			break;
		}
		case WM_SIZE:
			if (g_editHandle != nullptr)
			{
				MoveWindow(g_editHandle, 0, kToolbarHeight, LOWORD(lParam),
					HIWORD(lParam) > kToolbarHeight ? HIWORD(lParam) - kToolbarHeight : 0, TRUE);
			}
			break;
		case WM_LBUTTONDOWN:
		case WM_KEYDOWN:
			AbortAutoClose(hwnd);
			break;
		case WM_COMMAND:
			AbortAutoClose(hwnd);
			switch (LOWORD(wParam))
			{
			case kExportCsvId:
				ExportTrace(false);
				return 0;
			case kExportJsonId:
				ExportTrace(true);
				return 0;
			case kClearId:
			{
				{
					std::lock_guard<std::mutex> lock(g_queueMutex);
					g_logQueue = {};
					g_records.clear();
				}
				if (g_editHandle != nullptr)
				{
					SendMessageW(g_editHandle, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));
				}
				return 0;
			}
			}
			break;
		case kAppendMessage:
			DrainQueue();
			return 0;
		case kQuitMessage:
			PostQuitMessage(0);
			return 0;
		case WM_TIMER:
			if (wParam == kDebugTimerId)
			{
				DrainQueue();
			}
			else if (wParam == kAutoCloseTimerId && g_autoClosePending)
			{
				long remaining = static_cast<long>(g_autoCloseDeadline - GetTickCount()) / 1000;
				if (remaining <= 0)
				{
					g_autoClosePending = false;
					KillTimer(hwnd, kAutoCloseTimerId);
					PostQuitMessage(0);
				}
				else
				{
					std::wstring title = L"D-PDU Passthru Trace - closing in " +
						std::to_wstring(remaining) + L"s (click to keep open)";
					SetWindowTextW(hwnd, title.c_str());
				}
			}
			return 0;
		case WM_CLOSE:
			ShowWindow(hwnd, SW_HIDE);
			return 0;
		case WM_DESTROY:
			KillTimer(hwnd, kDebugTimerId);
			KillTimer(hwnd, kAutoCloseTimerId);
			{
				std::lock_guard<std::mutex> lock(g_windowMutex);
				g_windowHandle = nullptr;
				g_editHandle = nullptr;
			}
			PostQuitMessage(0);
			return 0;
		default:
			return DefWindowProcW(hwnd, message, wParam, lParam);
		}

		return 0;
	}

	HWND GetWindow()
	{
		std::lock_guard<std::mutex> lock(g_windowMutex);
		return g_windowHandle;
	}

	void WindowThread(std::shared_ptr<std::promise<bool>> ready)
	{
		WNDCLASSEXW wc = {};
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = DebugWndProc;
		wc.hInstance = GetModuleHandleW(nullptr);
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
		wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
		wc.lpszClassName = kWindowClassName;

		const ATOM classAtom = RegisterClassExW(&wc);
		HWND hwnd = nullptr;
		if (classAtom != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
		{
			hwnd = CreateWindowExW(
				0,
				kWindowClassName,
				L"D-PDU Passthru Trace",
				WS_OVERLAPPEDWINDOW | WS_VISIBLE,
				CW_USEDEFAULT,
				CW_USEDEFAULT,
				960,
				600,
				nullptr,
				nullptr,
				GetModuleHandleW(nullptr),
				nullptr);
		}

		const bool created = (hwnd != nullptr);
		if (created)
		{
			{
				std::lock_guard<std::mutex> lock(g_windowMutex);
				g_windowHandle = hwnd;
			}
			SetTimer(hwnd, kDebugTimerId, 100, nullptr);
			DrainQueue();
		}
		ready->set_value(created);
		if (!created)
		{
			return;
		}

		// Own message pump: the D-PDU host may call PDUConstruct from any thread.
		MSG msg = {};
		while (GetMessageW(&msg, nullptr, 0, 0) > 0)
		{
			DispatchMessageW(&msg);
		}

		{
			std::lock_guard<std::mutex> lock(g_windowMutex);
			g_windowHandle = nullptr;
			g_editHandle = nullptr;
		}
		if (g_richeditDll != nullptr)
		{
			FreeLibrary(g_richeditDll);
			g_richeditDll = nullptr;
		}
		{
			std::lock_guard<std::mutex> lock(g_uiExitMutex);
			g_uiThreadRunning = false;
		}
		g_uiExitCv.notify_all();
	}
}

bool DebugWindow::Create()
{
	std::lock_guard<std::mutex> lock(g_lifecycleMutex);
	HWND hwnd = GetWindow();
	if (hwnd != nullptr)
	{
		AbortAutoClose(hwnd);
		ShowWindow(hwnd, SW_SHOW);
		return true;
	}

	auto ready = std::make_shared<std::promise<bool>>();
	auto future = ready->get_future();
	{
		std::lock_guard<std::mutex> exitLock(g_uiExitMutex);
		g_uiThreadRunning = true;
	}
	g_uiThread = std::thread(WindowThread, ready);
	if (!future.get())
	{
		g_uiThread.join();
		{
			std::lock_guard<std::mutex> exitLock(g_uiExitMutex);
			g_uiThreadRunning = false;
		}
		return false;
	}
	// Detach so DLL unload/process exit never destroys a joinable std::thread.
	g_uiThread.detach();
	return true;
}

void DebugWindow::Destroy()
{
	std::lock_guard<std::mutex> lock(g_lifecycleMutex);
	HWND hwnd = GetWindow();
	g_autoClosePending = false;
	if (hwnd != nullptr)
	{
		PostMessageW(hwnd, kQuitMessage, 0, 0);
	}
	std::unique_lock<std::mutex> exitLock(g_uiExitMutex);
	g_uiExitCv.wait_for(exitLock, std::chrono::seconds(2), []() { return !g_uiThreadRunning; });
}

void DebugWindow::ScheduleClose(unsigned int seconds)
{
	HWND hwnd = GetWindow();
	if (hwnd == nullptr)
	{
		return;
	}
	// 0 disables auto-close (keep the trace window open indefinitely).
	if (seconds == 0)
	{
		g_autoClosePending = false;
		return;
	}

	g_autoCloseDeadline = GetTickCount() + seconds * 1000;
	g_autoClosePending = true;
	SetTimer(hwnd, kAutoCloseTimerId, 1000, nullptr);
	AppendLog("[INFO ] Trace window will close in " + std::to_string(seconds) +
		" seconds; click the window or press a key to keep it open");
}

void DebugWindow::AppendLog(const std::string& message)
{
	if (message.empty())
	{
		return;
	}

	// Parse "[LEVEL] " tags produced by the logger.
	std::string timestamp;
	std::string level = "INFO";
	std::string text = message;
	const char* tags[] = { " [INFO ] ", " [WARN ] ", " [ERROR] ", " [DEBUG] ", " [TRAFFIC] " };
	const char* levels[] = { "INFO", "WARN", "ERROR", "DEBUG", "TRAFFIC" };
	for (int i = 0; i < 5; ++i)
	{
		size_t pos = message.find(tags[i]);
		if (pos != std::string::npos)
		{
			timestamp = message.substr(0, pos);
			level = levels[i];
			text = message.substr(pos + strlen(tags[i]));
			break;
		}
	}
	if (timestamp.empty() || timestamp.size() < 10 || timestamp[4] != '-')
	{
		timestamp = NowTimestamp();
	}

	{
		std::lock_guard<std::mutex> lock(g_queueMutex);
		if (g_records.size() >= kMaxRecords)
		{
			g_records.pop_front();
		}
		g_records.push_back(TraceRecord{ timestamp, level, text });

		// Errors get a red X, warnings an orange asterisk; other lines are plain.
		std::wstring prefix;
		COLORREF color = RGB(0, 0, 0);
		if (level == "ERROR")
		{
			prefix = L"\u2717 ";
			color = RGB(200, 0, 0);
		}
		else if (level == "WARN")
		{
			prefix = L"* ";
			color = RGB(205, 130, 0);
		}

		if (g_logQueue.size() >= kMaxQueuedLines)
		{
			g_logQueue.pop();
		}
		g_logQueue.push(QueuedLine{ prefix + ToWide(message), color });
	}

	HWND hwnd = GetWindow();
	if (hwnd != nullptr)
	{
		PostMessageW(hwnd, kAppendMessage, 0, 0);
	}
}

void DebugWindow::LogTraffic(const char* direction, const void* data, size_t length)
{
	if (direction == nullptr || data == nullptr || length == 0)
	{
		return;
	}

	const auto* bytes = static_cast<const unsigned char*>(data);
	std::ostringstream stream;
	stream << direction << " ";
	for (size_t i = 0; i < length; ++i)
	{
		stream << std::hex << std::uppercase << std::setw(2) << std::setfill('0') << static_cast<int>(bytes[i]) << " ";
	}
	AppendLog("[TRAFFIC] " + stream.str());
}

void DebugWindow::SetVisible(bool visible)
{
	HWND hwnd = GetWindow();
	if (hwnd == nullptr)
	{
		if (visible)
		{
			Create();
		}
		Settings::ShowDebugWindow = visible;
		Settings::Save();
		return;
	}

	ShowWindow(hwnd, visible ? SW_SHOW : SW_HIDE);
	Settings::ShowDebugWindow = visible;
	Settings::Save();
}

bool DebugWindow::IsVisible()
{
	HWND hwnd = GetWindow();
	return hwnd != nullptr && IsWindowVisible(hwnd);
}

void DebugWindow::ExportCsv()
{
	ExportTrace(false);
}

void DebugWindow::ExportJson()
{
	ExportTrace(true);
}
