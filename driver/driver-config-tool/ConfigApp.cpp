// ConfigApp.cpp : Configuration application for D-PDU Passthru J2534 device

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <string>

#ifdef _MSC_VER
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#pragma comment(lib, "comctl32.lib")
#endif

// Resource IDs
#define IDI_APP_ICON                    101
#define IDD_CONFIG_DIALOG               101
#define IDC_STATIC_GROUP1               1001
#define IDC_STATIC_GROUP2               1002
#define IDC_CHECK_DISABLE_TESTER_PRESENT 1003
#define IDC_CHECK_FIX_TESTER_DEST       1004
#define IDC_CHECK_AUTO_RESTART          1005
#define IDC_CHECK_SHOW_DEBUG_WINDOW     1006
#define IDC_CHECK_DEBUG_TRAFFIC         1007
#define IDC_STATIC_DEBUG_HINT           1008
#define IDC_STATIC_INI_PATH             1009
#define IDC_STATIC_TRACE_TIMEOUT        1010
#define IDC_EDIT_TRACE_TIMEOUT          1011

static std::string GetSettingsPath()
{
    char profile[MAX_PATH] = {};
    DWORD len = GetEnvironmentVariableA("USERPROFILE", profile, MAX_PATH);
    std::string dir = (len > 0 && len < MAX_PATH) ? profile : "C:\\Users\\Public";
    return dir + "\\.config\\DPDUPassthru.ini";
}

struct AppSettings
{
    bool DisableTesterpresent = false;
    bool FixTesterpresentDestination = false;
    bool AutoRestartComm = false;
    bool ShowDebugWindow = true;
    bool DebugTrafficEnabled = false;
    int TraceCloseTimeout = 10;
};

AppSettings g_settings;

void LoadSettings()
{
    const std::string path = GetSettingsPath();
    g_settings.DisableTesterpresent = GetPrivateProfileIntA("Settings", "DisableTesterpresent", 0, path.c_str());
    g_settings.FixTesterpresentDestination = GetPrivateProfileIntA("Settings", "FixTesterpresentDestination", 0, path.c_str());
    g_settings.AutoRestartComm = GetPrivateProfileIntA("Settings", "AutoRestartComm", 0, path.c_str());
    g_settings.ShowDebugWindow = GetPrivateProfileIntA("Settings", "ShowDebugWindow", 1, path.c_str());
    g_settings.DebugTrafficEnabled = GetPrivateProfileIntA("Settings", "DebugTrafficEnabled", 0, path.c_str());
    g_settings.TraceCloseTimeout = GetPrivateProfileIntA("Settings", "TraceCloseTimeout", 10, path.c_str());
    if (g_settings.TraceCloseTimeout < 0 || g_settings.TraceCloseTimeout > 3600)
    {
        g_settings.TraceCloseTimeout = 10;
    }
}

void SaveSettings()
{
    const std::string path = GetSettingsPath();
    std::string dir = path.substr(0, path.find_last_of('\\'));
    CreateDirectoryA(dir.c_str(), nullptr);

    WritePrivateProfileStringA("Settings", "DisableTesterpresent", g_settings.DisableTesterpresent ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "FixTesterpresentDestination", g_settings.FixTesterpresentDestination ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "AutoRestartComm", g_settings.AutoRestartComm ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "ShowDebugWindow", g_settings.ShowDebugWindow ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "DebugTrafficEnabled", g_settings.DebugTrafficEnabled ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "TraceCloseTimeout", std::to_string(g_settings.TraceCloseTimeout).c_str(), path.c_str());
}

BOOL CALLBACK ConfigDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
        // Load current settings
        LoadSettings();

        // Set checkbox states
        CheckDlgButton(hwnd, IDC_CHECK_DISABLE_TESTER_PRESENT, g_settings.DisableTesterpresent ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_CHECK_FIX_TESTER_DEST, g_settings.FixTesterpresentDestination ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_CHECK_AUTO_RESTART, g_settings.AutoRestartComm ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_CHECK_SHOW_DEBUG_WINDOW, g_settings.ShowDebugWindow ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_CHECK_DEBUG_TRAFFIC, g_settings.DebugTrafficEnabled ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemInt(hwnd, IDC_EDIT_TRACE_TIMEOUT, g_settings.TraceCloseTimeout, FALSE);

        // Center dialog on screen
        {
            RECT rc;
            GetWindowRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;
            int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
            int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
            SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        }

        SetWindowText(hwnd, L"D-PDU Passthru Configuration");
        {
            HICON hIcon = LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(IDI_APP_ICON));
            if (hIcon != nullptr)
            {
                SendMessage(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIcon));
                SendMessage(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIcon));
            }
        }
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDOK:
            // Save settings
            g_settings.DisableTesterpresent = (IsDlgButtonChecked(hwnd, IDC_CHECK_DISABLE_TESTER_PRESENT) == BST_CHECKED);
            g_settings.FixTesterpresentDestination = (IsDlgButtonChecked(hwnd, IDC_CHECK_FIX_TESTER_DEST) == BST_CHECKED);
            g_settings.AutoRestartComm = (IsDlgButtonChecked(hwnd, IDC_CHECK_AUTO_RESTART) == BST_CHECKED);
            g_settings.ShowDebugWindow = (IsDlgButtonChecked(hwnd, IDC_CHECK_SHOW_DEBUG_WINDOW) == BST_CHECKED);
            g_settings.DebugTrafficEnabled = (IsDlgButtonChecked(hwnd, IDC_CHECK_DEBUG_TRAFFIC) == BST_CHECKED);
            {
                BOOL valid = FALSE;
                UINT timeout = GetDlgItemInt(hwnd, IDC_EDIT_TRACE_TIMEOUT, &valid, FALSE);
                g_settings.TraceCloseTimeout = (valid && timeout <= 3600) ? static_cast<int>(timeout) : 10;
            }

            SaveSettings();
            EndDialog(hwnd, IDOK);
            return TRUE;

        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    // Initialize common controls
    INITCOMMONCONTROLSEX icc = { sizeof(INITCOMMONCONTROLSEX), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    // Create dialog
    DialogBox(hInstance, MAKEINTRESOURCE(IDD_CONFIG_DIALOG), NULL, ConfigDlgProc);
    return 0;
}
