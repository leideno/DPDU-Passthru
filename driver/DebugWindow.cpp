#include "pch.h"
#include "DebugWindow.h"
#include "Settings.h"

#include <queue>
#include <mutex>
#include <string>
#include <sstream>
#include <iomanip>
#include <future>
#include <memory>
#include <thread>

namespace
{
	constexpr UINT kDebugTimerId = 1001;
	constexpr UINT kAppendMessage = WM_APP + 1;
	constexpr UINT kQuitMessage = WM_APP + 2;
	const wchar_t* kWindowClassName = L"DPDUShimDebugWindow";
	constexpr size_t kMaxQueuedLines = 5000;
	constexpr int kMaxEditChars = 100000;

	std::mutex g_lifecycleMutex;
	std::mutex g_windowMutex;
	std::mutex g_queueMutex;
	std::queue<std::string> g_logQueue;
	HWND g_windowHandle = nullptr;
	HWND g_editHandle = nullptr;
	std::thread g_uiThread;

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

	void DrainQueue()
	{
		HWND edit = g_editHandle;
		if (edit == nullptr)
		{
			return;
		}

		// Batch all pending lines into one EM_REPLACESEL to avoid O(n^2) appending.
		std::string batch;
		{
			std::lock_guard<std::mutex> lock(g_queueMutex);
			while (!g_logQueue.empty())
			{
				batch += g_logQueue.front();
				batch += "\r\n";
				g_logQueue.pop();
			}
		}
		if (batch.empty())
		{
			return;
		}

		if (GetWindowTextLengthW(edit) > kMaxEditChars)
		{
			SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));
		}

		const std::wstring wide = ToWide(batch);
		const int length = GetWindowTextLengthW(edit);
		SendMessageW(edit, EM_SETSEL, static_cast<WPARAM>(length), static_cast<LPARAM>(length));
		SendMessageW(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(wide.c_str()));
	}

	LRESULT CALLBACK DebugWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		switch (message)
		{
		case WM_CREATE:
		{
			RECT clientRect = { 0 };
			GetClientRect(hwnd, &clientRect);

			g_editHandle = CreateWindowExW(
				WS_EX_CLIENTEDGE,
				L"EDIT",
				L"",
				WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
				0,
				0,
				clientRect.right - clientRect.left,
				clientRect.bottom - clientRect.top,
				hwnd,
				nullptr,
				GetModuleHandleW(nullptr),
				nullptr);

			if (g_editHandle != nullptr)
			{
				SendMessageW(g_editHandle, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
			}
			break;
		}
		case WM_SIZE:
			if (g_editHandle != nullptr)
			{
				MoveWindow(g_editHandle, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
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
			return 0;
		case WM_CLOSE:
			ShowWindow(hwnd, SW_HIDE);
			return 0;
		case WM_DESTROY:
			KillTimer(hwnd, kDebugTimerId);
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
				L"D-PDU Shim Trace",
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
	}
}

bool DebugWindow::Create()
{
	std::lock_guard<std::mutex> lock(g_lifecycleMutex);
	if (GetWindow() != nullptr)
	{
		ShowWindow(GetWindow(), SW_SHOW);
		return true;
	}

	auto ready = std::make_shared<std::promise<bool>>();
	auto future = ready->get_future();
	g_uiThread = std::thread(WindowThread, ready);
	if (!future.get())
	{
		g_uiThread.join();
		return false;
	}
	return true;
}

void DebugWindow::Destroy()
{
	std::lock_guard<std::mutex> lock(g_lifecycleMutex);
	HWND hwnd = GetWindow();
	if (g_uiThread.joinable())
	{
		if (hwnd != nullptr)
		{
			PostMessageW(hwnd, kQuitMessage, 0, 0);
		}
		g_uiThread.join();
	}
}

void DebugWindow::AppendLog(const std::string& message)
{
	if (message.empty())
	{
		return;
	}

	{
		std::lock_guard<std::mutex> lock(g_queueMutex);
		if (g_logQueue.size() >= kMaxQueuedLines)
		{
			g_logQueue.pop();
		}
		g_logQueue.push(message);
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
	AppendLog(stream.str());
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
