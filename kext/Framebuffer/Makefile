# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT

SDK       ?= ../../MacKernelSDK
BUILD_DIR ?= ../../build
KEXT_NAME := AMDMacGPUFB
KEXT_DIR  := $(BUILD_DIR)/$(KEXT_NAME).kext
MACOS_DIR := $(KEXT_DIR)/Contents/MacOS

CC        := xcrun clang
CXX       := xcrun clang++

COMMON_FLAGS := -arch x86_64 -mmacosx-version-min=11.0 \
                -mkernel -fapple-kext -fno-builtin -fno-common -O2 -g \
                -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT \
                -nostdinc -I$(SDK)/Headers -I$(SDK)/Headers/bsd

CXXFLAGS := $(COMMON_FLAGS) -std=c++17 -fno-rtti -fno-exceptions -Wall -Wextra
CFLAGS   := $(COMMON_FLAGS) -std=c11 -Wall -Wextra
LDFLAGS  := -arch x86_64 -mmacosx-version-min=11.0 -mkernel -nostdlib \
            -Xlinker -kext -L$(SDK)/Library/x86_64 \
            -lkmodc++ -lkmod -lcc_kext

OBJS := $(BUILD_DIR)/AMDMacGPUFB.o $(BUILD_DIR)/fb_kmod_info.o

.PHONY: all clean audit

all: $(MACOS_DIR)/$(KEXT_NAME) audit

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/AMDMacGPUFB.o: AMDMacGPUFB.cpp AMDMacGPUFB.hpp AMDGPUDcnProbe.hpp AMDGPUDcnAux.hpp AMDGPUDcnFlip.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/fb_kmod_info.o: kmod_info.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(MACOS_DIR)/$(KEXT_NAME): $(OBJS) Info.plist
	mkdir -p $(MACOS_DIR)
	cp Info.plist $(KEXT_DIR)/Contents/Info.plist
	$(CXX) $(LDFLAGS) $(OBJS) -o $@

audit: $(MACOS_DIR)/$(KEXT_NAME)
	@echo "Checking for accidental unresolved local globals..."
	@! nm -u $(MACOS_DIR)/$(KEXT_NAME) | grep -E " _g[A-Z]"
	@echo "Verifying IOFramebuffer inheritance..."
	@nm -u $(MACOS_DIR)/$(KEXT_NAME) | grep -q "IOFramebuffer"
	@file $(MACOS_DIR)/$(KEXT_NAME)

clean:
	rm -rf $(KEXT_DIR) $(OBJS)