#include "pch.h"
#include "DebugWindow.h"
#include "Settings.h"

#include <queue>
#include <mutex>
#include <string>
#include <sstream>
#include <iomanip>

namespace
{
	constexpr UINT kDebugTimerId = 1001;
	constexpr UINT kAppendMessage = WM_APP + 1;
	const wchar_t* kWindowClassName = L"DPDUShimDebugWindow";

	HWND g_windowHandle = nullptr;
	HWND g_editHandle = nullptr;
	std::mutex g_queueMutex;
	std::queue<std::string> g_logQueue;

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
		if (g_editHandle == nullptr)
		{
			return;
		}

		while (true)
		{
			std::string line;
			{
				std::lock_guard<std::mutex> lock(g_queueMutex);
				if (g_logQueue.empty())
				{
					break;
				}

				line = g_logQueue.front();
				g_logQueue.pop();
			}

			if (line.empty())
			{
				continue;
			}

			const std::wstring wide = ToWide(line + "\r\n");
			const int length = GetWindowTextLengthW(g_editHandle);
			SendMessageW(g_editHandle, EM_SETSEL, static_cast<WPARAM>(length), static_cast<LPARAM>(length));
			SendMessageW(g_editHandle, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(wide.c_str()));
		}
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
			g_windowHandle = nullptr;
			g_editHandle = nullptr;
			return 0;
		default:
			return DefWindowProcW(hwnd, message, wParam, lParam);
		}

		return 0;
	}
}

bool DebugWindow::Create()
{
	if (g_windowHandle != nullptr)
	{
		ShowWindow(g_windowHandle, SW_SHOW);
		return true;
	}

	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = DebugWndProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
	wc.lpszClassName = kWindowClassName;

	const ATOM classAtom = RegisterClassExW(&wc);
	if (classAtom == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
	{
		return false;
	}

	g_windowHandle = CreateWindowExW(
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

	if (g_windowHandle == nullptr)
	{
		return false;
	}

	SetTimer(g_windowHandle, kDebugTimerId, 100, nullptr);
	return true;
}

void DebugWindow::Destroy()
{
	if (g_windowHandle != nullptr)
	{
		DestroyWindow(g_windowHandle);
		g_windowHandle = nullptr;
	}
	g_editHandle = nullptr;
}

void DebugWindow::AppendLog(const std::string& message)
{
	if (message.empty())
	{
		return;
	}

	{
		std::lock_guard<std::mutex> lock(g_queueMutex);
		g_logQueue.push(message);
	}

	if (g_windowHandle != nullptr)
	{
		PostMessageW(g_windowHandle, kAppendMessage, 0, 0);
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
	if (g_windowHandle == nullptr)
	{
		if (visible)
		{
			Create();
		}
		Settings::ShowDebugWindow = visible;
		Settings::Save();
		return;
	}

	ShowWindow(g_windowHandle, visible ? SW_SHOW : SW_HIDE);
	Settings::ShowDebugWindow = visible;
	Settings::Save();
}

bool DebugWindow::IsVisible()
{
	return g_windowHandle != nullptr && IsWindowVisible(g_windowHandle);
}
