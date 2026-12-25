# Build the D-PDU-to-J2534 shim with MinGW-w64 (no Visual Studio required).
#
# Tech2Win and J2534 interfaces are 32-bit, so the default target is a 32-bit
# driver.dll. Install MinGW-w64 i686 (e.g. MSYS2 MINGW32) and run `make`.
# Override with `make ARCH=64` to build a 64-bit DLL for testing only.
#
# Targets:
#   make            build build/driver.dll
#   make test       build and run the unit tests
#   make install    copy build/driver.dll into installer/
#   make clean      remove build artifacts

CXX ?= g++
BUILD_DIR ?= build
BUILD_VERSION ?= $(shell git describe --tags --always --dirty 2>/dev/null || echo dev)

ifeq ($(ARCH),64)
  ARCH_FLAGS :=
else
  ARCH_FLAGS := -m32
endif

CXXFLAGS += -std=c++20 -O2 -Wall -Wextra -Wno-cast-function-type \
	-Wno-missing-field-initializers -Wno-unused-parameter $(ARCH_FLAGS) \
	-DWIN32 -D_WIN32_WINNT=0x0601 -DUNICODE -D_UNICODE \
	-D_CRT_SECURE_NO_WARNINGS -DDRIVER_EXPORTS \
	-I$(BUILD_DIR) -Idriver
LDFLAGS += $(ARCH_FLAGS) -static -static-libgcc -static-libstdc++

DRIVER_CORE_SRCS := $(filter-out driver/pch.cpp driver/dllmain.cpp,$(wildcard driver/*.cpp))
DLL_SRCS := $(DRIVER_CORE_SRCS) driver/dllmain.cpp driver/j2534/shim_loader.cpp
TEST_SRCS := $(filter-out driver/pch.cpp,$(wildcard driver/*.cpp driver/tests/*.cpp))

DLL_OBJS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(DLL_SRCS))
TEST_OBJS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(TEST_SRCS))

TARGET := $(BUILD_DIR)/driver.dll
TEST_TARGET := $(BUILD_DIR)/protocol_tests.exe

.PHONY: all test install clean

all: $(TARGET)

$(BUILD_DIR)/version.h:
	@mkdir -p $(BUILD_DIR)
	@echo '#define BUILD_VERSION "$(BUILD_VERSION)"' > $@

$(BUILD_DIR)/%.o: %.cpp $(BUILD_DIR)/version.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# --kill-at removes the @N stdcall decoration on 32-bit MinGW exports.
$(TARGET): $(DLL_OBJS)
	$(CXX) -shared $(LDFLAGS) -Wl,--kill-at -Wl,--output-def,$(BUILD_DIR)/driver.def $(DLL_OBJS) -o $@ -lgdi32

$(TEST_TARGET): $(TEST_OBJS)
	$(CXX) $(LDFLAGS) $(TEST_OBJS) -o $@ -lgdi32

test: $(TEST_TARGET)
	$(TEST_TARGET)

install: $(TARGET)
	cp $(TARGET) installer/driver.dll

clean:
	rm -rf $(BUILD_DIR)
