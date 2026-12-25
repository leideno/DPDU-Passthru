// Stub implementations of shim_loader for the unit tests.
// driver/tests/pch.cpp supplies the mocked _PassThru* function pointers instead.
#include <windows.h>
#include "j2534/shim_loader.h"

bool shim_loadLibrary(LPCTSTR) { return false; }
void shim_unloadLibrary() {}
bool shim_hasLibraryLoaded() { return false; }
void shim_enumPassThruInterfaces(std::set<cPassThruInfo>&) {}
