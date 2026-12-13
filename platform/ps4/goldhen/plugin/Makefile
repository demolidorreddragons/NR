ROOT := ../../../..
OBJDIR := $(ROOT)/build/ps4
OUTDIR := $(ROOT)/dist/ps4
TOOLCHAIN := $(OO_PS4_TOOLCHAIN)
GH_SDK := $(GOLDHEN_SDK)
PLUGIN := ps4_neural_engine
# GitHub HTTPS client is compiled into the PRX for opt-in Device Flow uploads.\n# Build validation follows every uploader source change.\n# Includes explicit local disconnect shortcut support.\n# CI verifies the final PS4 PRX and installer package.
TARGET_ELF := $(OUTDIR)/$(PLUGIN).elf
TARGET_PRX := $(OUTDIR)/$(PLUGIN).prx
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Linux)
CC := clang
CXX := clang++
LD := ld.lld
CDIR := linux
else
CC := clang
CXX := clang++
LD := ld.lld
CDIR := macos
endif
# Build identity for klog (plugin_load/toggle lines): exact
# git HEAD of this PRX, so a capture proves which binary ran.
PNE_BUILD_ID := $(shell git -C $(ROOT) rev-parse --short=12 HEAD 2>/dev/null || echo unknown)
COMMON_FLAGS := -DPNE_BUILD_ID=\"git-$(PNE_BUILD_ID)\" --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -fno-exceptions -fno-rtti -D__FINAL__=1 -D__USE_PRINTF__ -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include -isystem /usr/include/x86_64-linux-gnu -I$(GH_SDK)/include -I$(ROOT)/include -I.
CFLAGS := $(COMMON_FLAGS) -std=c11 -c
CXXFLAGS := $(COMMON_FLAGS) -std=c++17 -isystem $(TOOLCHAIN)/include/c++/v1 -c
LIBS := -lSceLibcInternal -lSceGnmDriver -lScePad -lSceVideoOut -lGoldHEN_Hook -lkernel -lSceSystemService -lSceUserService -lSceHttp -lSceSsl -lSceNet -lSceSysmodule -lc++
HOSTDIR := $(ROOT)/platform/ps4/gcn8/host
# Host contracts linked into the PRX behind nr_runtime_bridge
# (preflight/toggle/menu/framebuffer/scheduler/stage sequence,
# GNM backend/device/submit-gate, pacing/calibration, overlay
# raster + embedded .sb registry). Prepared observe-only:
# registers parsed and plans built, but no GNM dispatch,
# submission, framebuffer access or overlay blit runs until
# device evidence qualifies each gate.
OBJS := $(OBJDIR)/main.o $(OBJDIR)/plugin_common.o $(OBJDIR)/telemetry.o $(OBJDIR)/telemetry_bridge.o $(OBJDIR)/github_client.o $(OBJDIR)/nr_runtime_bridge.o $(OBJDIR)/plugin_runtime_contract.o $(OBJDIR)/stage_sequence.o $(OBJDIR)/render_config_menu.o $(OBJDIR)/neural_toggle.o $(OBJDIR)/framebuffer_adapter.o $(OBJDIR)/adaptive_sr_scheduler.o $(OBJDIR)/gnm_cs_backend.o $(OBJDIR)/gnm_device_layer.o $(OBJDIR)/gnm_submit_gate.o $(OBJDIR)/gnm_gpu_probe.o $(OBJDIR)/gnm_enhance_dispatch.o $(OBJDIR)/flip_pacing_calibration.o $(OBJDIR)/flip_probe.o $(OBJDIR)/display_buffer_probe.o $(OBJDIR)/display_overlay.o $(OBJDIR)/dlszika_own_neural.o $(OBJDIR)/fps_bubble_raster.o $(OBJDIR)/frame_generator.o $(OBJDIR)/frame_generator_presentation.o $(OBJDIR)/frame_generator_executor.o $(OBJDIR)/shader_binaries.o

.PHONY: all clean
all: $(TARGET_PRX)

$(OBJDIR) $(OUTDIR):
	mkdir -p $@

$(OBJDIR)/main.o: main.c plugin_common.h flip_status_probe.h gpu_hook_submit.h pad_suppress.h | $(OBJDIR)
	$(CC) $(CFLAGS) -o $@ $<
$(OBJDIR)/plugin_common.o: plugin_common.c plugin_common.h | $(OBJDIR)
	$(CC) $(CFLAGS) -o $@ $<
$(OBJDIR)/telemetry.o: $(ROOT)/src/telemetry.cpp $(ROOT)/include/pne/telemetry.hpp | $(OBJDIR)
	$(CXX) $(CXXFLAGS) -I$(ROOT)/include -o $@ $<
$(OBJDIR)/telemetry_bridge.o: $(ROOT)/src/telemetry_bridge.cpp $(ROOT)/include/pne/telemetry.hpp telemetry_bridge.h | $(OBJDIR)
	$(CXX) $(CXXFLAGS) -I$(ROOT)/include -o $@ $<
$(OBJDIR)/github_client.o: github_client.cpp $(ROOT)/include/pne/github_oauth.hpp plugin_common.h | $(OBJDIR)
	$(CXX) $(CXXFLAGS) -o $@ $<
$(OBJDIR)/nr_runtime_bridge.o: nr_runtime_bridge.cpp nr_runtime_bridge.h fg_synthesis_gate.h $(HOSTDIR)/frame_generator_executor.h $(HOSTDIR)/frame_generator_presentation.h | $(OBJDIR)
	$(CXX) $(CXXFLAGS) -I$(HOSTDIR) -I$(ROOT)/platform/ps4/gcn8/ps4 -o $@ $<
$(OBJDIR)/shader_binaries.o: $(ROOT)/platform/ps4/gcn8/ps4/shader_binaries.cpp $(ROOT)/platform/ps4/gcn8/ps4/shader_binaries.h | $(OBJDIR)
	$(CXX) $(CXXFLAGS) -o $@ $<
$(OBJDIR)/%.o: $(HOSTDIR)/%.cpp $(HOSTDIR)/%.h | $(OBJDIR)
	$(CXX) $(CXXFLAGS) -I$(HOSTDIR) -o $@ $<

$(TARGET_PRX): $(OBJS) | $(OUTDIR)
	$(LD) -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x -e _init --eh-frame-hdr -L$(TOOLCHAIN)/lib -L$(GH_SDK) $(GH_SDK)/build/crtprx.o $(OBJS) -o $(TARGET_ELF) $(LIBS)
	$(TOOLCHAIN)/bin/$(CDIR)/create-fself -in=$(TARGET_ELF) -out=$(TARGET_ELF).oelf --lib=$@ --paid 0x3800000000000011
	test -s $@

clean:
	rm -rf $(OBJDIR) $(OUTDIR)
