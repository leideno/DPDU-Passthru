#pragma once

// Standard includes
#include <vector>
#include <queue>
#include <mutex>
#include <map>
#include <string>
#include <memory>
#include <thread>
#include <chrono>
#include <iostream>
#include <cassert>
#include <cstring>
#include <cstdarg>
#include <sstream>
#include <algorithm>

// Test includes
#include "MockJ2534.h"

// Driver includes (for testing internal logic)
#include "pdu_api.h"
#include "ComPrimitive.h"
#include "ISO15765ComPrimitive.h"
#include "ISO14230ComPrimitive.h"
#include "CANComPrimitive.h"
#include "KW82ComPrimitive.h"
#include "ComLogicalLink.h"
#include "Logger.h"
#include "DelayComPrimitive.h"

// Mock J2534 function pointers for driver
// These are declared as extern in driver's shim_loader.h (included via driver headers)
// We just initialize them in pch.cpp