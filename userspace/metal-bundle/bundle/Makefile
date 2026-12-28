# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT

ARCH      ?= $(shell uname -m)
BUILD_DIR ?= ../../../build/metal-bundle-$(ARCH)
RUST_LIB  ?= ../target/release/libamdmacgpu_metal_bridge.a

BUNDLE_NAME := AMDMacGPUMetal
BUNDLE_DIR  := $(BUILD_DIR)/$(BUNDLE_NAME).bundle
MACOS_DIR   := $(BUNDLE_DIR)/Contents/MacOS
BUNDLE_BIN  := $(MACOS_DIR)/$(BUNDLE_NAME)
HOOK_DYLIB  := $(BUILD_DIR)/libAMDMacGPUMetalHook.dylib

CC := xcrun clang

OBJCFLAGS := -arch $(ARCH) -mmacosx-version-min=12.0 -fobjc-arc -O2 -g \
             -Wall -Wextra -Werror -I../include

FRAMEWORKS := -framework Foundation -framework Metal -framework IOKit -framework CoreFoundation

DEVICE_OBJ := $(BUILD_DIR)/AMDMacGPUMTLDevice.o
HOOK_OBJ   := $(BUILD_DIR)/AMDMacGPUMetalHook.o

.PHONY: all clean audit

all: $(BUNDLE_BIN) $(HOOK_DYLIB) audit

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(DEVICE_OBJ): AMDMacGPUMTLDevice.m AMDMacGPUMTLDevice.h ../include/amdmacgpu_metal_bridge.h | $(BUILD_DIR)
	$(CC) $(OBJCFLAGS) -c $< -o $@

$(HOOK_OBJ): AMDMacGPUMetalHook.m AMDMacGPUMTLDevice.h | $(BUILD_DIR)
	$(CC) $(OBJCFLAGS) -c $< -o $@

$(BUNDLE_BIN): $(DEVICE_OBJ) $(RUST_LIB) Info.plist
	mkdir -p $(MACOS_DIR)
	cp Info.plist $(BUNDLE_DIR)/Contents/Info.plist
	$(CC) -arch $(ARCH) -mmacosx-version-min=12.0 -bundle \
		$(DEVICE_OBJ) $(RUST_LIB) $(FRAMEWORKS) -o $@

$(HOOK_DYLIB): $(DEVICE_OBJ) $(HOOK_OBJ) $(RUST_LIB)
	$(CC) -arch $(ARCH) -mmacosx-version-min=12.0 -dynamiclib \
		-install_name @rpath/libAMDMacGPUMetalHook.dylib \
		$(DEVICE_OBJ) $(HOOK_OBJ) $(RUST_LIB) $(FRAMEWORKS) -o $@

audit: $(BUNDLE_BIN) $(HOOK_DYLIB)
	@echo "Auditing $(BUNDLE_BIN) and $(HOOK_DYLIB)..."
	@file $(BUNDLE_BIN)
	@file $(HOOK_DYLIB)
	@otool -l $(HOOK_DYLIB) | grep -q "__interpose"
	@echo "Verified __DATA,__interpose section in $(HOOK_DYLIB)."

clean:
	rm -rf $(BUILD_DIR)
