# If RACK_DIR is not defined when calling the Makefile, default to the local Rack SDK path.
RACK_DIR ?= $(HOME)/Rack-SDK

# FLAGS will be passed to both the C and C++ compiler
FLAGS +=
CFLAGS +=
CXXFLAGS +=

# Careful about linking to shared libraries, since you can't assume much about the user's environment and library search path.
# Static libraries are fine, but they should be added to this plugin's build system.
LDFLAGS +=
ifdef ARCH_MAC
	LDFLAGS += -framework CoreFoundation -framework Cocoa
endif

# Add .cpp files to the build
SOURCES += $(wildcard src/*.cpp)
SOURCES += $(wildcard src/*.mm)

# ClipboardPath.mm is macOS-only (Cocoa pasteboard); exclude it elsewhere
# (ClipboardPathStub.cpp provides the non-macOS implementation).
ifneq ($(shell uname -s),Darwin)
SOURCES := $(filter-out src/ClipboardPath.mm,$(SOURCES))
endif

# Add files to the ZIP package when running `make dist`
# The compiled plugin and "plugin.json" are automatically added.
DISTRIBUTABLES += res
DISTRIBUTABLES += $(wildcard LICENSE*)
DISTRIBUTABLES += $(wildcard THIRD_PARTY_NOTICES*)
DISTRIBUTABLES += $(wildcard presets)

# Include the Rack plugin Makefile framework
include $(RACK_DIR)/plugin.mk
