# Cross-platform build driver. Every knob is a variable, so one set of recipes covers
# every build tree; the tree itself is build/<platform>/<build_type> (conanfile.py
# pins that shape in layout()).
#
#   make                                    # Linux native, Release
#   make BUILD_TYPE=Debug                   # opt into Debug
#   make build-server                       # standalone server without graphics dependencies
#   make build-client                       # build just the client
#   make perf-baseline                      # propose a local performance baseline
#   make perf                               # check against the accepted baseline
#   make cs                                 # launch separate server and client processes
#   make server                             # headless TCP server on 127.0.0.1:24680
#   make client                             # connect to the local TCP server
#   make client ADDR=192.168.1.10:24680     # use the same ADDR on the server
#   make run-gdb                            # debug the client (linux-x86_64 only)
#   make cs PLATFORM=windows-x86_64         # the cross build, under wine
#   make build PLATFORM=windows-x86_64 BUILD_TYPE=Release
#   make deps  PLATFORM=windows-x86_64      # conan install only
#   make clean                              # rm -rf build/
#
# The platforms, and the preset each one selects:
#
#   linux-x86_64    profiles/linux    ->  cmake --preset linux-x86_64-release
#   windows-x86_64  profiles/mingw64  ->  cmake --preset windows-x86_64-release
#
# Preset names carry the platform because CMakeUserPresets.json includes every
# platform's generated presets at once, and CMake rejects duplicate preset names.

PLATFORM   ?= linux-x86_64
BUILD_TYPE ?= Release
ADDR       ?= 127.0.0.1:24680

# Parallelism for both halves of a build: conan passes it to every dependency it
# compiles (tools.build:jobs) and bakes it into the generated CMake preset, and the
# build step overrides the preset with it explicitly. Capped rather than left at nproc
# because the binding constraint on a desktop is RAM, not cores -- 32 concurrent C++
# translation units on a 15 GB machine is what makes the whole session stutter, and a
# first-time `--build=missing` per platform is the only step that ever needs it.
# `make JOBS=$(nproc)` when the machine is otherwise idle.
JOBS ?= 8

# Which slangc builds the shaders. Empty (the default) means whatever is on PATH, which
# is right on a machine with a complete Slang install. Set it when the one on PATH is
# incomplete -- a Release build needs slangc's spirv-opt shim, which some packages omit
# entirely (see the comment at the top of shaders/CMakeLists.txt):
#   make SLANGC=~/.local/share/nvim/mason/packages/slang/bin/slangc BUILD_TYPE=Release
SLANGC ?=

# Target -> host conan profile. The build profile is always `default`: that describes
# the machine doing the compiling, which stays Linux even when the host is Windows.
PROFILE_linux-x86_64   := profiles/linux
PROFILE_windows-x86_64 := profiles/mingw64
HOST_PROFILE := $(PROFILE_$(PLATFORM))

ifndef HOST_PROFILE
$(error no host profile for PLATFORM=$(PLATFORM); known platforms: linux-x86_64 windows-x86_64)
endif

# A headless Conan graph must never replace the full build's generators or presets.
TREE := $(PLATFORM)
ifeq ($(SERVER_ONLY),1)
TREE := $(PLATFORM)-server
CONAN_OPTIONS := -o:h "lc1/*:server_only=True"
endif
PRESET    := $(TREE)-$(shell echo $(BUILD_TYPE) | tr '[:upper:]' '[:lower:]')
BUILD_DIR := build/$(TREE)/$(BUILD_TYPE)
CONAN_TOOLCHAIN := $(BUILD_DIR)/generators/conan_toolchain.cmake
CONAN_BUILD_PROFILE := $(or $(CONAN_HOME),$(HOME)/.conan2)/profiles/default

# Windows binaries cannot be executed by Linux, but wine runs them, which is the only
# way to exercise the cross build without rebooting. Inside the gitignored build/ so
# `make clean` takes it along with everything else, and deliberately not ~/.wine: a
# throwaway prefix for a build artifact should not share a C: drive with whatever else
# the machine uses wine for. wine insists this be an absolute path.
WINE_PREFIX ?= $(CURDIR)/build/wine-prefix
WINE_ENV    := WINEPREFIX=$(WINE_PREFIX) WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="

.PHONY: all deps configure build build-server build-client build-cs cs server client run-gdb clean \
        build-debug run-debug install-debug-deps install-debug-deps-windows

all: build

# --build=missing builds whatever the local cache has no binary for, which is every
# dependency the first time a platform is built.
deps $(CONAN_TOOLCHAIN): conanfile.py $(HOST_PROFILE) $(wildcard $(CONAN_BUILD_PROFILE) conan.lock)
	conan install . -pr:h $(HOST_PROFILE) -pr:b default --build=missing $(CONAN_OPTIONS) -s build_type=$(BUILD_TYPE) -c tools.build:jobs=$(JOBS)

# Bootstrap a fresh tree; subsequent builds let Ninja/CMake detect configuration
# changes themselves. Keep explicit configure and deps targets for manual refreshes.
# An explicit SLANGC override must reach the cache even in an existing tree.
configure $(BUILD_DIR)/CMakeCache.txt: | $(CONAN_TOOLCHAIN)
	cmake --preset $(PRESET) $(if $(SLANGC),-DSLANGC_EXECUTABLE=$(SLANGC))

build-server:
	$(MAKE) SERVER_ONLY=1 build

build-client: private targets = --target lc1-client
build-cs: private targets = --target lc1-server lc1-client
build build-client build-cs: $(CONAN_TOOLCHAIN) $(if $(SLANGC),configure,$(BUILD_DIR)/CMakeCache.txt)
	cmake --build --preset $(PRESET) -j $(JOBS) $(targets)

.PHONY: perf perf-baseline
ifeq ($(PRESET),linux-x86_64-release)
perf perf-baseline: $(CONAN_TOOLCHAIN)
	cmake --preset $(PRESET) -DBUILD_TESTING=ON $(if $(SLANGC),-DSLANGC_EXECUTABLE=$(SLANGC))
	cmake --build --preset $(PRESET) -j $(JOBS) --target lc1_frame_benchmark \
		lc1_population_benchmark lc1_swe_benchmark lc1_economy_benchmark
	cd $(BUILD_DIR) && . ./generators/conanrun.sh && \
		exec python3 "$(CURDIR)/scripts/performance.py" $(if $(filter perf-baseline,$@),--baseline)
else
perf perf-baseline:
	@echo "$@ requires the full Linux x86_64 Release build"; exit 1
endif

# Both executables resolve runtime files from their own build directory.
EXE := $(if $(filter windows-x86_64,$(PLATFORM)),.exe)
server: build-server
server: private BUILD_DIR = build/$(PLATFORM)-server/$(BUILD_TYPE)
server: private command = ./lc1-server$(EXE) --listen "$(ADDR)"
client: build-client
client: private command = ./lc1-client$(EXE) --connect "$(ADDR)"
cs: build-cs
cs: private launcher = python3 "$(CURDIR)/tools/run-cs.py" "$(ADDR)"
cs: private command = ./lc1-server$(EXE) ./lc1-client$(EXE) --
cs server client:
	@case "$(PLATFORM)" in \
	linux-x86_64) \
		cd $(BUILD_DIR) && . ./generators/conanrun.sh && exec $(launcher) $(command) $(ARGS) ;; \
	windows-x86_64) \
		command -v wine >/dev/null || { echo "$@: wine is not installed"; exit 1; }; \
		if [ ! -d $(WINE_PREFIX) ]; then \
			echo "$@: creating $(WINE_PREFIX) (first time only)"; \
			$(WINE_ENV) wineboot -u >/dev/null 2>&1; \
		fi; \
		cd $(BUILD_DIR) && $(WINE_ENV) exec $(launcher) wine $(command) $(ARGS) ;; \
	*) \
		echo "$@: unknown platform $(PLATFORM)"; exit 1 ;; \
	esac

# Debug the Client against an existing Server. Use BUILD_TYPE=Debug for symbols.
# Source the Conan environment for library lookup and exec gdb so it receives Ctrl-C.
run-gdb: build-client
	@case "$(PLATFORM)" in \
	linux-x86_64) \
		cd $(BUILD_DIR) && . ./generators/conanrun.sh && exec gdb --args ./lc1-client --connect "$(ADDR)" $(ARGS) ;; \
	*) \
		echo "run-gdb: cannot debug PLATFORM=$(PLATFORM); only linux-x86_64 runs natively"; exit 1 ;; \
	esac

clean:
	rm -rf build/

# Kept so muscle memory and older notes keep working. The parameterised targets above
# are the real interface now.
build-debug:
	$(MAKE) BUILD_TYPE=Debug build

run-debug:
	$(MAKE) BUILD_TYPE=Debug cs

install-debug-deps:
	$(MAKE) BUILD_TYPE=Debug deps

install-debug-deps-windows:
	$(MAKE) PLATFORM=windows-x86_64 BUILD_TYPE=Debug deps
