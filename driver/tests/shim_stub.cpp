// Stub implementations of shim_loader for the unit tests.
// driver/tests/pch.cpp supplies the mocked _PassThru* function pointers instead.
#include <windows.h>
#include "j2534/shim_loader.h"

namespace
{
	bool g_loaded = false;
}

bool shim_loadLibrary(LPCTSTR)
{
	g_loaded = true;
	return true;
}

void shim_unloadLibrary()
{
	g_loaded = false;
}

bool shim_hasLibraryLoaded()
{
	return g_loaded;
}

void shim_enumPassThruInterfaces(std::set<cPassThruInfo>& registryList)
{
	registryList.clear();
	registryList.insert(cPassThruInfo(L"MockVendor", L"Mock VCI", L"mock.dll", L""));
}
