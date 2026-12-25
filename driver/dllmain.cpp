// dllmain.cpp : Defines the entry point for the DLL application.
#include "pch.h"
#include "dpdu.h"
#include "version.h"
#include "Logger.h"
#include "Settings.h"

BOOL APIENTRY DllMain( HMODULE hModule,
                       DWORD  ul_reason_for_call,
                       LPVOID lpReserved
                     )
{
    // DllMain runs under the loader lock: avoid creating/destroying windows,
    // loading DLLs or performing other operations that can deadlock.
    switch (ul_reason_for_call)
    {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
        Settings::Load();
        LOGGER.setDebugTrafficEnabled(Settings::DebugTrafficEnabled);
        LOGGER.logInfo("VERSION", "dpdu-passthru version: %s", BUILD_VERSION);
        break;
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
    case DLL_PROCESS_DETACH:
        break;
    }

    return TRUE;
}
