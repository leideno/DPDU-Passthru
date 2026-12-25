// Windows installer GUI + CLI for D-PDU Passthru.
// No PowerShell dependency; built from source by Makefile / CMake.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#ifdef _MSC_VER
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#endif

namespace
{
	const wchar_t* kInstallDir = L"C:\\Program Files (x86)\\D-PDU Passthru";
	const wchar_t* kApiDir = L"C:\\Program Files (x86)\\D-PDU API";
	const wchar_t* kRootXml = L"C:\\Program Files (x86)\\D-PDU API\\pdu_api_root.xml";
	std::wstring SettingsIniPath()
	{
		wchar_t profile[MAX_PATH] = {};
		DWORD len = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
		std::wstring dir = (len > 0 && len < MAX_PATH) ? profile : L"C:\\Users\\Public";
		return dir + L"\\.config\\DPDUPassthru.ini";
	}
	const wchar_t* kShortcutName = L"D-PDU Passthru Config.lnk";
	const char* kOwnShortName = "DPDU_PASSTHRU";

	constexpr int kIdInstall = 1001;
	constexpr int kIdRemove = 1002;
	constexpr int kIdClose = 1003;
	constexpr int kIdStatus = 1004;

	void AttachParentConsole()
	{
		if (AttachConsole(ATTACH_PARENT_PROCESS))
		{
			FILE* out = nullptr;
			freopen_s(&out, "CONOUT$", "w", stdout);
			freopen_s(&out, "CONOUT$", "w", stderr);
		}
	}

	std::string Trim(const std::string& s)
	{
		size_t start = s.find_first_not_of(" \t\r\n");
		if (start == std::string::npos) return "";
		size_t end = s.find_last_not_of(" \t\r\n");
		return s.substr(start, end - start + 1);
	}

	bool ReadFileAll(const std::wstring& path, std::string& out)
	{
		HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
			OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE) return false;
		DWORD size = GetFileSize(h, nullptr);
		out.clear();
		if (size != INVALID_FILE_SIZE)
		{
			out.resize(size);
			DWORD read = 0;
			if (size > 0 && !ReadFile(h, &out[0], size, &read, nullptr))
			{
				CloseHandle(h);
				return false;
			}
			out.resize(read);
		}
		CloseHandle(h);
		return true;
	}

	bool WriteFileAll(const std::wstring& path, const std::string& data)
	{
		HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE) return false;
		DWORD written = 0;
		bool ok = data.empty() || WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) != FALSE;
		CloseHandle(h);
		return ok;
	}

	bool CopyFileAll(const std::wstring& src, const std::wstring& dst)
	{
		std::string data;
		return ReadFileAll(src, data) && WriteFileAll(dst, data);
	}

	bool EnsureDir(const std::wstring& path)
	{
		return CreateDirectoryW(path.c_str(), nullptr) != FALSE || GetLastError() == ERROR_ALREADY_EXISTS;
	}

	std::wstring BackupPath(const std::wstring& target)
	{
		time_t now = time(nullptr);
		struct tm local = {};
		localtime_s(&local, &now);
		wchar_t stamp[32] = {};
		swprintf_s(stamp, L"%04d%02d%02d_%02d%02d%02d",
			local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
			local.tm_hour, local.tm_min, local.tm_sec);
		return target + L".bak." + stamp;
	}

	std::string ExtractEntry(const std::string& xml, std::string& shortName)
	{
		shortName.clear();
		size_t start = xml.find("<MVCI_PDU_API>");
		size_t end = xml.find("</MVCI_PDU_API>", start);
		if (start == std::string::npos || end == std::string::npos) return "";
		std::string block = xml.substr(start, end + strlen("</MVCI_PDU_API>") - start);

		size_t ns = block.find("<SHORT_NAME>");
		size_t ne = block.find("</SHORT_NAME>", ns);
		if (ns != std::string::npos && ne != std::string::npos)
		{
			shortName = Trim(block.substr(ns + strlen("<SHORT_NAME>"),
				ne - ns - strlen("<SHORT_NAME>")));
		}
		return block;
	}

	// Removes our own entry and the legacy DPDU_J2534 entry; returns remaining entries.
	int RemoveOwnEntries(std::string& content)
	{
		size_t pos = 0;
		while ((pos = content.find("<MVCI_PDU_API>", pos)) != std::string::npos)
		{
			size_t end = content.find("</MVCI_PDU_API>", pos);
			if (end == std::string::npos) break;
			end += strlen("</MVCI_PDU_API>");
			std::string block = content.substr(pos, end - pos);
			std::string name;
			size_t ns = block.find("<SHORT_NAME>");
			size_t ne = block.find("</SHORT_NAME>", ns);
			if (ns != std::string::npos && ne != std::string::npos)
			{
				name = Trim(block.substr(ns + strlen("<SHORT_NAME>"),
					ne - ns - strlen("<SHORT_NAME>")));
			}
			if (name == kOwnShortName || name == "DPDU_J2534")
			{
				content.erase(pos, end - pos);
			}
			else
			{
				pos = end;
			}
		}
		int remaining = 0;
		size_t scan = 0;
		while ((scan = content.find("<MVCI_PDU_API>", scan)) != std::string::npos)
		{
			++remaining;
			scan += strlen("<MVCI_PDU_API>");
		}
		return remaining;
	}

	int CmdXml(const std::wstring& templatePath, const std::wstring& targetPath)
	{
		std::string tpl;
		if (!ReadFileAll(templatePath, tpl))
		{
			fwprintf(stderr, L"Error: cannot read template %s\n", templatePath.c_str());
			return 1;
		}

		std::string shortName;
		std::string entry = ExtractEntry(tpl, shortName);
		if (entry.empty() || shortName.empty())
		{
			fwprintf(stderr, L"Error: template has no MVCI_PDU_API/SHORT_NAME entry\n");
			return 1;
		}

		std::string content;
		if (!ReadFileAll(targetPath, content))
		{
			if (!WriteFileAll(targetPath, tpl))
			{
				fwprintf(stderr, L"Error: cannot create %s\n", targetPath.c_str());
				return 1;
			}
			wprintf(L"Created %s\n", targetPath.c_str());
			return 0;
		}

		std::wstring backup = BackupPath(targetPath);
		if (!CopyFileAll(targetPath, backup))
		{
			fwprintf(stderr, L"Error: cannot back up %s\n", targetPath.c_str());
			return 1;
		}
		wprintf(L"Backed up existing root file to %s\n", backup.c_str());

		RemoveOwnEntries(content);

		size_t rootEnd = content.rfind("</MVCI_PDU_API_ROOT>");
		if (rootEnd == std::string::npos)
		{
			fwprintf(stderr, L"Error: no MVCI_PDU_API_ROOT element in %s\n", targetPath.c_str());
			return 1;
		}
		if (rootEnd > 0 && content[rootEnd - 1] != '\n')
		{
			content.insert(rootEnd, "\r\n");
			rootEnd += 2;
		}
		content.insert(rootEnd, "\r\n  " + entry + "\r\n");

		if (!WriteFileAll(targetPath, content))
		{
			fwprintf(stderr, L"Error: cannot write %s\n", targetPath.c_str());
			return 1;
		}
		wprintf(L"Appended/updated '%hs' entry in %s\n", shortName.c_str(), targetPath.c_str());
		return 0;
	}

	int CmdShortcut(const std::wstring& target, const std::wstring& name = L"",
		const std::wstring& description = L"D-PDU Passthru Configuration")
	{
		if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			wprintf(L"Config tool not found at %s; skipping desktop shortcut.\n", target.c_str());
			return 0;
		}

		std::wstring path = name;
		if (path.empty() || path.find(L'\\') == std::wstring::npos)
		{
			wchar_t desktop[MAX_PATH] = {};
			if (FAILED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, desktop)))
			{
				fwprintf(stderr, L"Error: cannot locate Desktop folder\n");
				return 1;
			}
			path = std::wstring(desktop) + L"\\" + (path.empty() ? kShortcutName : path);
		}

		CoInitialize(nullptr);
		IShellLinkW* link = nullptr;
		HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
			IID_IShellLinkW, reinterpret_cast<void**>(&link));
		if (SUCCEEDED(hr))
		{
			std::wstring dir = target.substr(0, target.find_last_of(L'\\'));
			link->SetPath(target.c_str());
			link->SetWorkingDirectory(dir.c_str());
			link->SetDescription(description.c_str());
			IPersistFile* persist = nullptr;
			hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&persist));
			if (SUCCEEDED(hr))
			{
				hr = persist->Save(path.c_str(), TRUE);
				persist->Release();
			}
			link->Release();
		}
		CoUninitialize();

		if (FAILED(hr))
		{
			fwprintf(stderr, L"Error: cannot create shortcut %s (0x%08lx)\n", path.c_str(), hr);
			return 1;
		}
		wprintf(L"Created desktop shortcut: %s\n", path.c_str());
		return 0;
	}

	bool IsElevated()
	{
		HANDLE token = nullptr;
		if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
		TOKEN_ELEVATION elevation = {};
		DWORD size = sizeof(elevation);
		bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) != FALSE &&
			elevation.TokenIsElevated != 0;
		CloseHandle(token);
		return ok;
	}

	int CmdInstall(std::wstring staging)
	{
		while (!staging.empty() && (staging.back() == L'\\' || staging.back() == L'/'))
		{
			staging.pop_back();
		}

		if (!EnsureDir(kInstallDir) || !EnsureDir(kApiDir))
		{
			fwprintf(stderr, L"Error: cannot create install directories\n");
			return 1;
		}

		if (!CopyFileW((staging + L"\\DPDUPassthru.dll").c_str(), (std::wstring(kInstallDir) + L"\\DPDUPassthru.dll").c_str(), FALSE) ||
			!CopyFileW((staging + L"\\DPDUConfig.exe").c_str(), (std::wstring(kInstallDir) + L"\\DPDUConfig.exe").c_str(), FALSE))
		{
			fwprintf(stderr, L"Error: cannot copy DPDUPassthru.dll or DPDUConfig.exe from %s\n", staging.c_str());
			return 1;
		}
		wprintf(L"Installed DPDUPassthru.dll and DPDUConfig.exe to %s\n", kInstallDir);

		int ret = CmdXml(staging + L"\\pdu_api_root.xml", kRootXml);
		if (ret != 0) return ret;

		HKEY key = nullptr;
		LONG regRet = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\D-PDU API", 0, nullptr,
			0, KEY_SET_VALUE | KEY_WOW64_32KEY, nullptr, &key, nullptr);
		if (regRet == ERROR_SUCCESS)
		{
			regRet = RegSetValueExW(key, L"Root File", 0, REG_SZ,
				reinterpret_cast<const BYTE*>(kRootXml),
				static_cast<DWORD>((wcslen(kRootXml) + 1) * sizeof(wchar_t)));
			RegCloseKey(key);
		}
		if (regRet != ERROR_SUCCESS)
		{
			fwprintf(stderr, L"Error: cannot set Root File registry value (%ld)\n", regRet);
			return 1;
		}
		wprintf(L"Set registry Root File to %s\n", kRootXml);

		std::wstring ini = SettingsIniPath();
		if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			std::wstring iniDir = ini.substr(0, ini.find_last_of(L'\\'));
			CreateDirectoryW(iniDir.c_str(), nullptr);
			if (!CopyFileW((staging + L"\\DPDUPassthru.ini").c_str(), ini.c_str(), FALSE))
			{
				fwprintf(stderr, L"Error: cannot copy default DPDUPassthru.ini\n");
				return 1;
			}
			wprintf(L"Created default settings: %s\n", ini.c_str());
		}

		ret = CmdShortcut(std::wstring(kInstallDir) + L"\\DPDUConfig.exe", kShortcutName);
		if (ret != 0) return ret;

		wprintf(L"Install complete!\n");
		return 0;
	}

	int CmdRemove()
	{
		int remaining = -1;
		std::string content;
		if (ReadFileAll(kRootXml, content))
		{
			std::wstring backup = BackupPath(kRootXml);
			if (!CopyFileAll(kRootXml, backup))
			{
				fwprintf(stderr, L"Error: cannot back up %s\n", kRootXml);
				return 1;
			}
			remaining = RemoveOwnEntries(content);
			if (!WriteFileAll(kRootXml, content))
			{
				fwprintf(stderr, L"Error: cannot write %s\n", kRootXml);
				return 1;
			}
			wprintf(L"Backed up and updated %s\n", backup.c_str());
		}

		DeleteFileW((std::wstring(kInstallDir) + L"\\DPDUPassthru.dll").c_str());
		DeleteFileW((std::wstring(kInstallDir) + L"\\DPDUConfig.exe").c_str());
		DeleteFileW((std::wstring(kInstallDir) + L"\\install_tools.exe").c_str());
		RemoveDirectoryW(kInstallDir);

		wchar_t desktop[MAX_PATH] = {};
		if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, desktop)))
		{
			DeleteFileW((std::wstring(desktop) + L"\\" + kShortcutName).c_str());
		}

		if (remaining == 0)
		{
			HKEY key = nullptr;
			if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\D-PDU API", 0,
				KEY_SET_VALUE | KEY_WOW64_32KEY, &key) == ERROR_SUCCESS)
			{
				RegDeleteValueW(key, L"Root File");
				RegCloseKey(key);
			}
		}

		wprintf(L"Removal complete! (settings and logs in %%USERPROFILE%% were kept)\n");
		return 0;
	}

	int RunElevated(const std::wstring& params)
	{
		wchar_t exe[MAX_PATH] = {};
		GetModuleFileNameW(nullptr, exe, MAX_PATH);

		SHELLEXECUTEINFOW sei = {};
		sei.cbSize = sizeof(sei);
		sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
		sei.lpVerb = L"runas";
		sei.lpFile = exe;
		sei.lpParameters = params.c_str();
		sei.nShow = SW_SHOW;
		if (!ShellExecuteExW(&sei))
		{
			return 1;
		}
		DWORD code = 1;
		if (sei.hProcess != nullptr)
		{
			WaitForSingleObject(sei.hProcess, INFINITE);
			GetExitCodeProcess(sei.hProcess, &code);
			CloseHandle(sei.hProcess);
		}
		return static_cast<int>(code);
	}

	std::wstring ExeDir()
	{
		wchar_t exe[MAX_PATH] = {};
		GetModuleFileNameW(nullptr, exe, MAX_PATH);
		std::wstring path = exe;
		return path.substr(0, path.find_last_of(L'\\'));
	}

	LRESULT CALLBACK InstallerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_CREATE:
		{
			const wchar_t* intro = L"D-PDU Passthru - J2534 to D-PDU API shim";
			CreateWindowExW(0, L"STATIC", intro, WS_CHILD | WS_VISIBLE | SS_LEFT,
				16, 16, 380, 22, hwnd, nullptr, nullptr, nullptr);
			SetDlgItemTextW(hwnd, kIdStatus, L"Ready. Choose Install or Remove (administrator rights required).");
			HICON hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
			if (hIcon != nullptr)
			{
				SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIcon));
				SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIcon));
			}
			break;
		}
		case WM_COMMAND:
		{
			int id = LOWORD(wParam);
			if (id == kIdClose)
			{
				DestroyWindow(hwnd);
				return 0;
			}
			if (id == kIdInstall || id == kIdRemove)
			{
				bool installing = (id == kIdInstall);
				std::wstring staging = ExeDir();
				int result = 1;
				if (IsElevated())
				{
					result = installing ? CmdInstall(staging) : CmdRemove();
					MessageBoxW(hwnd,
						result == 0
							? (installing ? L"Installation complete!" : L"Removal complete!")
							: (installing ? L"Installation failed. Check the log/messages above." : L"Removal failed."),
						L"D-PDU Passthru", result == 0 ? MB_OK | MB_ICONINFORMATION : MB_OK | MB_ICONERROR);
				}
				else
				{
					std::wstring params = installing ? L"gui-install" : L"gui-remove";
					params += L" \"" + staging + L"\"";
					result = RunElevated(params);
				}
				SetDlgItemTextW(hwnd, kIdStatus,
					installing
						? (result == 0 ? L"Installation complete." : L"Installation failed or cancelled.")
						: (result == 0 ? L"Removal complete." : L"Removal failed or cancelled."));
				return 0;
			}
			break;
		}
		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
		default:
			return DefWindowProcW(hwnd, msg, wParam, lParam);
		}
		return 0;
	}

	int RunGui(HINSTANCE hInstance, const std::wstring& statusMessage)
	{
		WNDCLASSEXW wc = {};
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = InstallerWndProc;
		wc.hInstance = hInstance;
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
		wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
		wc.lpszClassName = L"DPDUPassthruInstaller";
		if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		{
			return 1;
		}

		HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"D-PDU Passthru Installer",
			WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
			CW_USEDEFAULT, CW_USEDEFAULT, 420, 190, nullptr, nullptr, hInstance, nullptr);
		if (hwnd == nullptr) return 1;

		int y = 54;
		CreateWindowExW(0, L"BUTTON", L"Install", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
			24, y, 110, 30, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdInstall)), hInstance, nullptr);
		CreateWindowExW(0, L"BUTTON", L"Remove", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
			154, y, 110, 30, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdRemove)), hInstance, nullptr);
		CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
			284, y, 110, 30, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdClose)), hInstance, nullptr);

		HWND status = CreateWindowExW(0, L"STATIC", statusMessage.c_str(), WS_CHILD | WS_VISIBLE | SS_LEFT,
			24, 104, 370, 36, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdStatus)), hInstance, nullptr);
		SendMessageW(status, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);

		ShowWindow(hwnd, SW_SHOW);
		UpdateWindow(hwnd);
		MSG msg = {};
		while (GetMessageW(&msg, nullptr, 0, 0) > 0)
		{
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
		return 0;
	}
}

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int)
{
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (argv == nullptr) return 1;

	std::wstring cmd = (argc > 1) ? argv[1] : L"";
	int rc = 1;

	if (cmd.empty() || cmd == L"gui")
	{
		rc = RunGui(hInstance, L"Ready. Choose Install or Remove (administrator rights required).");
	}
	else if (cmd == L"gui-install" || cmd == L"gui-remove")
	{
		bool installing = (cmd == L"gui-install");
		std::wstring staging = (argc > 2) ? argv[2] : ExeDir();
		rc = installing ? CmdInstall(staging) : CmdRemove();
		MessageBoxW(nullptr,
			rc == 0
				? (installing ? L"Installation complete!" : L"Removal complete!")
				: (installing ? L"Installation failed!" : L"Removal failed!"),
			L"D-PDU Passthru", rc == 0 ? MB_OK | MB_ICONINFORMATION : MB_OK | MB_ICONERROR);
	}
	else
	{
		AttachParentConsole();
		if (cmd == L"install")
		{
			std::wstring staging = (argc > 2) ? argv[2] : ExeDir();
			if (!IsElevated()) rc = RunElevated(L"install \"" + staging + L"\"");
			else rc = CmdInstall(staging);
		}
		else if (cmd == L"remove")
		{
			if (!IsElevated()) rc = RunElevated(L"remove");
			else rc = CmdRemove();
		}
		else if (cmd == L"xml" && argc == 4)
		{
			rc = CmdXml(argv[2], argv[3]);
		}
		else if (cmd == L"shortcut")
		{
			rc = CmdShortcut(argv[2], argc > 3 ? argv[3] : L"",
				argc > 4 ? argv[4] : L"D-PDU Passthru Configuration");
		}
		else
		{
			fwprintf(stderr, L"Usage:\n"
				L"  install_tools                 [GUI: Install / Remove]\n"
				L"  install_tools install [dir]   (install, self-elevating)\n"
				L"  install_tools remove          (remove, self-elevating)\n"
				L"  install_tools xml <tpl> <dst>\n"
				L"  install_tools shortcut <exe> [lnk] [desc]\n");
		}
	}

	LocalFree(argv);
	return rc;
}
