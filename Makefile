# Ghoti.io Layout Paint.
#
# The test-executable rules take the static archive as a normal prerequisite,
# because the recipe links it, and the shared library as an order-only one,
# because check-symbols wants it and the tests do not link it.

SUITE := ghoti.io
PROJECT := layout-paint

# The libraries this one depends on.  Each is found by pkg-config and is a hard
# error when it is not.  `layout` and `shape-scene` are what the lowering is written
# between; `shape-geometry` builds its paths and `markup` is where its computed values are read.
DEPS := cutil layout layout-inline font math shape-scene shape-geometry markup image color vector

# No exemption from check-libm: every function of <math.h> comes from the math library, so a result is the same bits on
# every host (the lowering's doubles are goldens). tools/check-gates.sh requires this to be no.
LIBM_EXEMPT := no

# The Ghoti libraries this one may include or link (check-edges): exactly DEPS, so an edge is
# allowed only once the suite manifest declares it.
EDGES_ALLOWED := cutil|layout|layout-inline|font|math|shape-scene|shape-geometry|markup|image|color|vector

BUILD ?= release
MAJOR_VERSION := 0
MINOR_VERSION := 0.0
VERSION_MINOR_ONLY := $(word 1,$(subst ., ,$(MINOR_VERSION)))
VERSION_PATCH_ONLY := $(or $(word 2,$(subst ., ,$(MINOR_VERSION))),0)
VERSION := $(MAJOR_VERSION).$(MINOR_VERSION)

# Names this build everywhere: the .pc file, the install directory, the soname
# and the symbol token. Defaults to the major version. Override for a build
# that wants its own identity: make BRANCH=-dev
BRANCH ?= -$(MAJOR_VERSION)

ifeq ($(BRANCH),-$(MAJOR_VERSION))
VERSION_STRING := $(VERSION)
else
VERSION_STRING := $(VERSION)$(BRANCH)
endif

# override: BRANCH may have come from the command line, and a command-line
# variable otherwise beats a plain assignment. Without it, `make BRANCH=-dev
# BUILD=debug` produced a debug build carrying the release token.
ifeq ($(BUILD),debug)
    override BRANCH := $(BRANCH)-debug
    override VERSION_STRING := $(VERSION_STRING)-debug
endif

# Decided here, before the platform rewrite below. `BUILD := linux/$(BUILD)`
# is a plain assignment, so a command-line BUILD=debug stays "debug" and an
# environment BUILD=debug becomes "linux/debug". Testing it up here is true
# in both cases. Release is -O2 because that is what ships.
ifeq ($(BUILD),debug)
OPT_CFLAGS := -O0
else
OPT_CFLAGS := -O2
endif

# The shared object records only the libraries it uses a symbol from.
# pkg-config --libs of a dependency lists that dependency's own dependencies
# too, and without this they would all appear in NEEDED.
ifeq ($(shell uname -s),Linux)
AS_NEEDED := -Wl,--as-needed
else
AS_NEEDED :=
endif

BASE_NAME := lib$(SUITE)-$(PROJECT)$(BRANCH).so
LIBVER_SYMBOL := $(shell echo "ghotiio_$(PROJECT)$(BRANCH)" | sed 's/[.-]/_/g')
BASE_NAME_PREFIX := lib$(SUITE)-$(PROJECT)$(BRANCH)
SO_NAME := $(BASE_NAME).$(MAJOR_VERSION)
STATIC_TARGET := $(BASE_NAME_PREFIX).a
ENV_VARS :=

# Do not assign PKG_CONFIG_PATH. Make exports an inherited variable with
# whatever value the makefile last gave it, so overwriting it handed every
# sub-make a different path from the parent's.
PKG_CONFIG_PATH_ENV := $(PKG_CONFIG_PATH)

UNAME_S := $(shell uname -s)

ifeq ($(UNAME_S), Linux)
	OS_NAME := Linux
	LIB_EXTENSION := so
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG := -Wl,-soname,$(SO_NAME)
	TARGET := $(SO_NAME).$(MINOR_VERSION)
	EXE_EXTENSION :=
	PC_INSTALL_PATH := /usr/local/share/pkgconfig
	INCLUDE_INSTALL_PATH := /usr/local/include
	LIB_INSTALL_PATH := /usr/local/lib
	PC_INCLUDE_DIR := $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	PC_LIB_DIR := $(LIB_INSTALL_PATH)/$(SUITE)
	override BUILD := linux/$(BUILD)

else ifeq ($(UNAME_S), Darwin)
	OS_NAME := Mac
	LIB_EXTENSION := dylib
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG := -Wl,-install_name,$(BASE_NAME_PREFIX).dylib
	TARGET := $(BASE_NAME_PREFIX).dylib
	EXE_EXTENSION :=
	PC_INSTALL_PATH := /usr/local/share/pkgconfig
	INCLUDE_INSTALL_PATH := /usr/local/include
	LIB_INSTALL_PATH := /usr/local/lib
	PC_INCLUDE_DIR := $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	PC_LIB_DIR := $(LIB_INSTALL_PATH)/$(SUITE)
	override BUILD := mac/$(BUILD)

# TODO(windows): the Windows branches in this file have never been run for this
# library.
else ifeq ($(findstring MINGW32_NT,$(UNAME_S)),MINGW32_NT)
	OS_NAME := Windows
	LIB_EXTENSION := dll
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG = -Wl,--out-implib,$(APP_DIR)/$(BASE_NAME_PREFIX).dll.a
	TARGET := $(BASE_NAME_PREFIX).dll
	EXE_EXTENSION := .exe
	PC_INSTALL_PATH := /mingw32/lib/pkgconfig
	INCLUDE_INSTALL_PATH := /mingw32/include
	LIB_INSTALL_PATH := /mingw32/lib
	BIN_INSTALL_PATH := /mingw32/bin
	PC_INCLUDE_DIR = $(shell cygpath -m $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH))
	PC_LIB_DIR = $(shell cygpath -m $(LIB_INSTALL_PATH)/$(SUITE))
	override BUILD := win32/$(BUILD)

else ifeq ($(findstring MINGW64_NT,$(UNAME_S)),MINGW64_NT)
	OS_NAME := Windows
	LIB_EXTENSION := dll
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG = -Wl,--out-implib,$(APP_DIR)/$(BASE_NAME_PREFIX).dll.a
	TARGET := $(BASE_NAME_PREFIX).dll
	EXE_EXTENSION := .exe
	PC_INSTALL_PATH := /mingw64/lib/pkgconfig
	INCLUDE_INSTALL_PATH := /mingw64/include
	LIB_INSTALL_PATH := /mingw64/lib
	BIN_INSTALL_PATH := /mingw64/bin
	PC_INCLUDE_DIR = $(shell cygpath -m $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH))
	PC_LIB_DIR = $(shell cygpath -m $(LIB_INSTALL_PATH)/$(SUITE))
	override BUILD := win64/$(BUILD)

else
    $(error Unsupported OS: $(UNAME_S))
endif

ifdef PREFIX
INCLUDE_INSTALL_PATH := $(PREFIX)/include
LIB_INSTALL_PATH := $(PREFIX)/lib
BIN_INSTALL_PATH := $(PREFIX)/bin
PC_INSTALL_PATH := $(PREFIX)/share/pkgconfig
ifeq ($(OS_NAME), Windows)
PC_INCLUDE_DIR = $(shell cygpath -m $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH))
PC_LIB_DIR = $(shell cygpath -m $(LIB_INSTALL_PATH)/$(SUITE))
else
PC_INCLUDE_DIR := $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
PC_LIB_DIR := $(LIB_INSTALL_PATH)/$(SUITE)
endif
LDCONF_INSTALL_PATH :=
endif

PKG_CONFIG_LOOKUP_PATH := $(if $(PKG_CONFIG_PATH_ENV),$(PKG_CONFIG_PATH_ENV):)$(PC_INSTALL_PATH)

CXX := g++
CC := cc
# On 32-bit x86 a double is computed in SSE, not in the x87 stack, whose 80-bit registers round a
# sum twice; tools/check-no-x87.sh fails when an object holds an x87 instruction.
# The compiler is asked what it builds for, not the machine it runs on: a cross
# compiler and `CC="gcc -m32"` on a 64-bit host need the flags too
# (tools/check-arch-flags.sh).
ARCH_FP_FLAGS := $(if $(shell $(CC) $(EXTRA_CFLAGS) -dM -E -x c /dev/null 2>/dev/null | grep -w __i386__),-msse2 -mfpmath=sse)

CXXFLAGS := -pedantic-errors -Wall -Wextra -Werror -Wno-error=unused-function -Wfatal-errors -std=c++20 -ffp-contract=off -O1 -g $(ARCH_FP_FLAGS) $(EXTRA_CXXFLAGS)
# -Wstrict-aliasing=1 and -fstrict-aliasing, named rather than inherited.
# -Wall sets the aliasing warning to level 3, which is silent on the probe
# check-aliasing compiles. An explicit level beats -Wall from either side.
# -fstrict-aliasing is off below -O2 unless named, so a debug or coverage
# tree would otherwise have the warning armed and the assumption off.
# The probe is a pointer parameter stored through a second variable: that
# shape is reported at level 1 and silent at 0, 2, and 3. Do not simplify it
# to `*(int *)&local`, which fires at every level from 1 up and certifies
# nothing. check-aliasing is the measurement.
CFLAGS := -pedantic-errors -Wall -Wextra -Werror -Wfloat-conversion -fstrict-aliasing -Wstrict-aliasing=1 -Wno-error=unused-function -Wfatal-errors -std=c17 -ffp-contract=off $(OPT_CFLAGS) -g $(ARCH_FP_FLAGS) $(EXTRA_CFLAGS)
ifeq ($(OS_NAME), Windows)
CFLAGS += -DGLAYPAINT_STATIC
CXXFLAGS += -DGLAYPAINT_STATIC
endif
LIB_CFLAGS := $(CFLAGS) -fvisibility=hidden -DGLAYPAINT_BUILD $(EXTRA_CFLAGS)
LDFLAGS := -L /usr/lib -lstdc++ -lm $(EXTRA_LDFLAGS)
ifdef PREFIX
LDFLAGS += -Wl,-rpath,$(LIB_INSTALL_PATH)/$(SUITE)
ifeq ($(OS_NAME), Windows)
export PATH := $(BIN_INSTALL_PATH):$(PATH)
endif
endif

BUILD_DIR := ./build/$(BUILD)
OBJ_DIR := $(BUILD_DIR)/objects
FLAGS_STAMP := $(OBJ_DIR)/.flags
GEN_DIR := $(BUILD_DIR)/generated
APP_DIR := $(BUILD_DIR)/apps

ifeq ($(UNAME_S), Linux)
	LIB_CFLAGS += -fPIC
endif

INCLUDE := -I include/ -I $(GEN_DIR)/

# libver-gen writes the generated header, which needs no dependency.
DEPLESS_GOALS := docs docs-pdf clean cloc help libver-gen
ifeq ($(filter-out $(DEPLESS_GOALS),$(or $(MAKECMDGOALS),all)),)
SKIP_DEP_CHECK := 1
endif

# The names carry $(BRANCH). ghoti.io-cutil never matches the installed file.
DEP_PCS := $(foreach d,$(DEPS),ghoti.io-$(d)$(BRANCH))
$(foreach pc,$(DEP_PCS),$(if $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --exists $(pc) 2>/dev/null && echo yes),,$(if $(SKIP_DEP_CHECK),,$(error $(pc) was not found by pkg-config. Build and install the suite's libraries in dependency order into a local prefix (the suite repository's install.sh does it), then pass the same PREFIX here - or point PKG_CONFIG_PATH at the directory holding its .pc file. There is deliberately no sibling-checkout fallback.))))
DEP_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(DEP_PCS) 2>/dev/null)
DEP_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(DEP_PCS) 2>/dev/null)
INCLUDE += $(DEP_CFLAGS)

SOURCES := $(shell find src -type f -name '*.c')
LIBOBJECTS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(SOURCES))

TESTFLAGS := `PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs --cflags gtest`

# There is no `fuzz` target: nothing here reads input yet.  The first function
# that does brings its fuzzer with it.
#
# coverage clears this: --coverage links the gcov runtime, whose mangle_path
# check-symbols is right to reject in a shipping library.
TEST_GATES ?= check-symbols check-aliasing check-stamps check-arch-flags check-fp-contract check-scale check-edges check-libm check-no-x87 check-gates check-fonts check-sections check-paint-ledger check-pixels check-wpt-runner check-mixed check-refusals check-printed check-released pixel-score check-plant-anchors check-page check-tags fuzz-replay examples check-sanitizer-build

VALGRIND_FLAGS := --leak-check=full --show-leak-kinds=definite,indirect,possible --track-origins=yes --error-exitcode=1

TEST_HELPER_SRC := $(wildcard tests/test_helpers.cpp)
TEST_HELPER_OBJ := $(patsubst tests/%.cpp,$(OBJ_DIR)/tests/%.o,$(TEST_HELPER_SRC))

# The archive, not the shared library: a static link resolves hidden symbols.
# --whole-archive because a constructor-registered object would otherwise be
# dropped. The archive is a normal prerequisite of every test, so a clean
# tree builds it; the .so is order-only because check-symbols wants it and
# the tests do not link it.
SELF_LIBRARY := -Wl,--whole-archive $(APP_DIR)/$(STATIC_TARGET) -Wl,--no-whole-archive $(DEP_LIBS)

ifeq ($(OS_NAME), Windows)
TEST_LDFLAGS := -Wl,--wrap=__mingw_fprintf
else
TEST_LDFLAGS :=
endif

TEST_PAIRS := $(shell find tests -type f -name 'test_*.cpp' 2>/dev/null | sort | grep -v test_helpers | while read f; do \
	echo "$$f|$$(basename "$$f" .cpp | sed 's/test_/test/; s/^test\([a-z]\)/test\U\1/')"; done)
TEST_SOURCES := $(foreach pair,$(TEST_PAIRS),$(word 1,$(subst |, ,$(pair))))
TEST_NAMES := $(foreach pair,$(TEST_PAIRS),$(word 2,$(subst |, ,$(pair))))
TEST_EXECUTABLES := $(addprefix $(APP_DIR)/,$(addsuffix $(EXE_EXTENSION),$(TEST_NAMES)))

EXAMPLE_SOURCES := $(shell find examples -type f -name '*.c' 2>/dev/null)
EXAMPLES := $(patsubst examples/%.c,$(APP_DIR)/examples/%$(EXE_EXTENSION),$(EXAMPLE_SOURCES))

all: $(APP_DIR)/$(TARGET) $(APP_DIR)/$(STATIC_TARGET) ## Build shared + static libraries

TEST_DEPFILES := $(foreach pair,$(TEST_PAIRS),$(OBJ_DIR)/tests/$(basename $(notdir $(word 1,$(subst |, ,$(pair))))).d)
DEPFILES := $(LIBOBJECTS:.o=.d) $(TEST_HELPER_OBJ:.o=.d) $(TEST_DEPFILES)
-include $(DEPFILES)

LIBVER_GEN := $(GEN_DIR)/ghoti.io/$(PROJECT)/libver_gen.h

.PHONY: force-libver
force-libver:

$(LIBVER_GEN): force-libver
	@if [ -z "$(LIBVER_SYMBOL)" ]; then \
		printf "### LIBVER_SYMBOL is empty ###\n" >&2; \
		printf "Every exported symbol would lose its version namespace.\n" >&2; \
		exit 1; \
	fi
	@mkdir -p $(@D)
	@printf '%s\n' \
		'// Generated by the Makefile. Do not edit; it is written from the Makefile'"'"'s BRANCH.' \
		'#ifndef GHOTI_IO_GLAYPAINT_LIBVER_GEN_H' \
		'#define GHOTI_IO_GLAYPAINT_LIBVER_GEN_H' \
		'' \
		'/** The symbol namespace for this build, from the Makefile'"'"'s BRANCH. */' \
		'#define GHOTIIO_LAYOUT_PAINT_NAME $(LIBVER_SYMBOL)' \
		'' \
		'/** Human-readable version of this build. */' \
		'#define GHOTIIO_LAYOUT_PAINT_VERSION "$(VERSION_STRING)"' \
		'' \
		'/** The same version as three integers. */' \
		'#define GHOTIIO_LAYOUT_PAINT_VERSION_MAJOR $(MAJOR_VERSION)' \
		'#define GHOTIIO_LAYOUT_PAINT_VERSION_MINOR $(VERSION_MINOR_ONLY)' \
		'#define GHOTIIO_LAYOUT_PAINT_VERSION_PATCH $(VERSION_PATCH_ONLY)' \
		'' \
		'#endif // GHOTI_IO_GLAYPAINT_LIBVER_GEN_H' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi

libver-gen: $(LIBVER_GEN) ## Write the generated version header (needs no dependency)

$(OBJ_DIR)/%.o: src/%.c $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(LIB_CFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(APP_DIR)/$(TARGET): $(LIBOBJECTS)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -shared -o $@ $^ $(LDFLAGS) $(AS_NEEDED) $(DEP_LIBS) $(OS_SPECIFIC_LIBRARY_NAME_FLAG)
ifeq ($(OS_NAME), Linux)
	@ln -f -s $(TARGET) $(APP_DIR)/$(SO_NAME)
	@ln -f -s $(SO_NAME) $(APP_DIR)/$(BASE_NAME)
endif

$(APP_DIR)/$(STATIC_TARGET): $(LIBOBJECTS)
	@mkdir -p $(@D)
	@rm -f $@
	ar rcs $@ $^

ifneq ($(TEST_HELPER_SRC),)
$(TEST_HELPER_OBJ): $(TEST_HELPER_SRC) $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@
endif

$(OBJ_DIR)/tests/%.o: tests/%.cpp $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(OBJ_DIR)/tests/%.o: tests/unit/%.cpp $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

define test-executable-rule
TEST_OBJ_$1 := $(OBJ_DIR)/tests/$(basename $(notdir $1)).o

$(APP_DIR)/$2$(EXE_EXTENSION): $$(TEST_OBJ_$1) $(TEST_HELPER_OBJ) \
		$(APP_DIR)/$(STATIC_TARGET) | $(APP_DIR)/$(TARGET)
	@mkdir -p $$(@D)
	$(CXX) $(CXXFLAGS) -o $$@ $$(TEST_OBJ_$1) $(TEST_HELPER_OBJ) $(LDFLAGS) $(TEST_LDFLAGS) $(SELF_LIBRARY) $(DEP_LIBS) $(TESTFLAGS)
endef

$(foreach pair,$(TEST_PAIRS),\
	$(eval $(call test-executable-rule,$(word 1,$(subst |, ,$(pair))),$(word 2,$(subst |, ,$(pair))))))

$(APP_DIR)/examples/%$(EXE_EXTENSION): examples/%.c $(APP_DIR)/$(STATIC_TARGET) \
		$(FLAGS_STAMP) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ $< $(LDFLAGS) $(SELF_LIBRARY) $(DEP_LIBS)

.PHONY: clean cloc docs docs-pdf examples coverage check-symbols check-stamps check-aliasing check-edges check-fp-contract check-scale check-libm check-no-x87 check-gates check-fonts check-sections check-paint-ledger check-pixels pixel-score check-refusals check-printed check-released check-plant-anchors
.PHONY: libver-gen
.PHONY: all install test test-quiet test-asan test-valgrind test-valgrind-quiet test-watch uninstall watch check-sanitizer-build
.PHONY: all-debug install-debug test-debug test-valgrind-debug test-watch-debug uninstall-debug watch-debug

watch: ## Watch sources and rebuild
	@while true; do \
		make --no-print-directory all; \
		inotifywait -qr -e modify -e create -e delete -e move src include tests Makefile; \
		done

test-watch: ## Watch sources and rerun the tests
	@while true; do \
		make --no-print-directory test; \
		inotifywait -qr -e modify -e create -e delete -e move src include tests Makefile; \
		done

examples: $(APP_DIR)/$(TARGET) $(EXAMPLES) ## Build the examples

# The dependencies' library directories, from the -L words pkg-config gave, so
# a test run finds them when they are installed in a prefix of their own.
EMPTY :=
SPACE := $(EMPTY) $(EMPTY)
DEP_LIB_DIRS := $(subst $(SPACE),:,$(strip $(patsubst -L%,%,$(filter -L%,$(DEP_LIBS)))))
TEST_LD_PATH := $(APP_DIR):$(LIB_INSTALL_PATH)/$(SUITE)$(if $(DEP_LIB_DIRS),:$(DEP_LIB_DIRS))

check-aliasing: ## Fail if -Wstrict-aliasing is not armed at level 1
	@mkdir -p $(BUILD_DIR)
	@printf 'int glaypaint_alias_probe(float * f);\nint glaypaint_alias_probe(float * f) { int * i = (int *)f; *i = 7; return *i; }\n' > $(BUILD_DIR)/alias_probe.c
	@printf 'int glaypaint_alias_clean(int * i);\nint glaypaint_alias_clean(int * i) { *i = 7; return *i; }\n' > $(BUILD_DIR)/alias_clean.c
	@probe=$$($(CC) $(CFLAGS) -Wno-error -c $(BUILD_DIR)/alias_probe.c -o $(BUILD_DIR)/alias_probe.o 2>&1); \
	ctl=$$($(CC) $(CFLAGS) -Wno-error -c $(BUILD_DIR)/alias_clean.c -o $(BUILD_DIR)/alias_clean.o 2>&1); ctlrc=$$?; \
	if [ $$ctlrc -ne 0 ]; then \
		printf 'check-aliasing: the control file did not compile, so this gate is measuring nothing:\n%s\n' "$$ctl" >&2; \
		exit 1; \
	fi; \
	if printf '%s' "$$ctl" | grep -q 'strict-aliasing'; then \
		printf 'check-aliasing: the control file drew a strict-aliasing diagnostic, so the probe proves nothing:\n%s\n' "$$ctl" >&2; \
		exit 1; \
	fi; \
	if printf '%s' "$$probe" | grep -q 'strict-aliasing'; then \
		printf 'check-aliasing: the planted violation is reported\n'; \
		exit 0; \
	fi; \
	qout=$$($(CC) -Q --help=warnings $(CFLAGS) 2>/dev/null); qrc=$$?; \
	level=$$(printf '%s' "$$qout" | awk '/-Wstrict-aliasing=</{print $$2}'); \
	if [ $$qrc -ne 0 ] || [ -z "$$level" ]; then \
		printf 'check-aliasing: no diagnostic, and %s reports no -Wstrict-aliasing level. That is a compiler which accepts the option and implements nothing.\n' "$(CC)" >&2; \
	elif [ "$$level" = 1 ]; then \
		printf 'check-aliasing: level 1 is set and the planted store still drew no diagnostic.\n' >&2; \
	else \
		printf 'check-aliasing: CFLAGS resolves to -Wstrict-aliasing=%s; only level 1 reports this probe.\n' "$$level" >&2; \
	fi; \
	exit 1

check-gates: ## Prove each gate fails on its planted violation and passes its control
	@CC='$(CC)' GATE_PROJECT='$(PROJECT)' GATE_ALLOWED='$(EDGES_ALLOWED)' GATE_LIBM_EXEMPT='$(LIBM_EXEMPT)' tools/check-gates.sh

check-scale: ## Fail if a style's zoom or a written 64 is used beside its one accessor
	@tools/check-scale.sh

check-fp-contract: ## Fail if a compile-flag set lacks -ffp-contract=off (a fused multiply-add changes bits)
	@tools/check-fp-contract.sh

.PHONY: check-arch-flags print-arch-fp-flags
print-arch-fp-flags:
	@echo '$(ARCH_FP_FLAGS)'

check-arch-flags: ## Fail unless the SSE flags follow the compiler's target, not the build machine
	@CC='$(CC)' EXTRA_CFLAGS='$(EXTRA_CFLAGS)' MAKE='$(MAKE_COMMAND)' tools/check-arch-flags.sh

check-libm: $(APP_DIR)/$(TARGET) $(APP_DIR)/$(STATIC_TARGET) ## Fail if any libm function is referenced or defined
	@tools/check-libm.sh $(APP_DIR)/$(TARGET) $(APP_DIR)/$(STATIC_TARGET)

check-no-x87: $(APP_DIR)/$(STATIC_TARGET) ## Fail if an x86 object holds an x87 instruction
	@tools/check-no-x87.sh $(APP_DIR)/$(STATIC_TARGET)

check-stamps: ## Fail if a compile rule names no flags stamp, or a stamp omits a variable
	@python3 tools/check-stamps.py

check-edges: $(APP_DIR)/$(TARGET) ## Fail on an #include or NEEDED edge outside EDGES_ALLOWED
	@tools/check-edges.sh --allowed '$(EDGES_ALLOWED)' --self $(PROJECT) --includes .
	@tools/check-edges.sh --allowed '$(EDGES_ALLOWED)' --self $(PROJECT) --links $(APP_DIR)

# The fonts the pixel corpus is recorded in and the renderer sets text in: every file tools/fonts/FONTS pins, which
# tools/fonts/fetch.sh puts in third_party/fonts/. A file that is missing or does not hash as pinned fails here, naming
# the fetch.
FONTS_DIR ?= third_party/fonts

check-fonts: ## Fail unless every pinned font is in third_party/fonts (tools/fonts/fetch.sh)
	@grep -v '^#' tools/fonts/FONTS | grep -v '^$$' | while IFS='	' read -r name family want source license; do \
	  test -f $(FONTS_DIR)/$$name || { printf 'check-fonts: %s is missing: run tools/fonts/fetch.sh\n' "$(FONTS_DIR)/$$name" >&2; exit 1; }; \
	  got=$$(sha256sum $(FONTS_DIR)/$$name | cut -d' ' -f1); \
	  if [ "$$got" != "$$want" ]; then printf 'check-fonts: %s hashes %s, pinned %s: run tools/fonts/fetch.sh\n' "$(FONTS_DIR)/$$name" "$$got" "$$want" >&2; exit 1; fi; \
	done

####################################################################
# The pixel gate (tools/pixels/): the comparator and the renderer are test code, so they
# link image and shape-cpu, which the library's own sources do not (check-edges reads
# src, include and examples only). `make test` reads the committed recordings and never
# starts a browser; tools/pixels/record.py makes them.
####################################################################

PIXEL_PCS := $(foreach d,image shape-cpu,ghoti.io-$(d)$(BRANCH))
pixel_pc_missing = $(strip $(foreach pc,$(PIXEL_PCS),$(if $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --exists $(pc) 2>/dev/null && echo yes),,$(pc))))
pixel_cflags = $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(PIXEL_PCS) 2>/dev/null)
pixel_libs = $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(PIXEL_PCS) 2>/dev/null) -lm
PIXEL_COMPARE := $(APP_DIR)/tools/compare$(EXE_EXTENSION)
PIXEL_RENDER := $(APP_DIR)/tools/render$(EXE_EXTENSION)

$(PIXEL_COMPARE): tools/pixels/compare.c $(FLAGS_STAMP) | $(LIBVER_GEN)
	@if [ -n "$(pixel_pc_missing)" ]; then printf '%s was not found by pkg-config. The pixel gate links image and shape-cpu; build and install them into the prefix (install.sh in the suite repository builds every library in order).\n' "$(pixel_pc_missing)" >&2; exit 1; fi
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) $(pixel_cflags) -o $@ $< $(LDFLAGS) $(pixel_libs)

$(PIXEL_RENDER): tools/pixels/render.c tools/pixels/page.h $(wildcard tools/pixels/render_*.h) $(APP_DIR)/$(STATIC_TARGET) $(FLAGS_STAMP) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@if [ -n "$(pixel_pc_missing)" ]; then printf '%s was not found by pkg-config. The pixel gate links image and shape-cpu; build and install them into the prefix (install.sh in the suite repository builds every library in order).\n' "$(pixel_pc_missing)" >&2; exit 1; fi
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) $(pixel_cflags) -o $@ $< $(LDFLAGS) $(SELF_LIBRARY) $(pixel_libs)

PAGE_CHECK := $(APP_DIR)/tools/pagecheck$(EXE_EXTENSION)
PAGE_HEADERS := tools/pixels/page.h $(wildcard tools/pixels/render_*.h)

$(PAGE_CHECK): tools/pixels/pagecheck.c $(PAGE_HEADERS) $(APP_DIR)/$(STATIC_TARGET) $(FLAGS_STAMP) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@if [ -n "$(pixel_pc_missing)" ]; then printf '%s was not found by pkg-config. The page checks link image and shape-cpu; build and install them into the prefix.\n' "$(pixel_pc_missing)" >&2; exit 1; fi
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) $(pixel_cflags) -o $@ $< $(LDFLAGS) $(SELF_LIBRARY) $(pixel_libs)

check-page: $(PAGE_CHECK) check-fonts ## Check determinism, repaint, the limits and allocation failure on whole pages
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(PAGE_CHECK) tools/fonts/FONTS $(FONTS_DIR)

TAG_CHECK := $(APP_DIR)/tools/tagcheck$(EXE_EXTENSION)

$(TAG_CHECK): tools/pixels/tagcheck.c $(PAGE_HEADERS) $(APP_DIR)/$(STATIC_TARGET) $(FLAGS_STAMP) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@if [ -n "$(pixel_pc_missing)" ]; then printf '%s was not found by pkg-config. The tag check links image and shape-cpu; build and install them into the prefix.\n' "$(pixel_pc_missing)" >&2; exit 1; fi
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) $(pixel_cflags) -o $@ $< $(LDFLAGS) $(SELF_LIBRARY) $(pixel_libs)

check-tags: $(TAG_CHECK) check-fonts ## Check the caller's tags on whole pages: each kind of item, a repeated header, a running header
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(TAG_CHECK) tools/fonts/FONTS $(FONTS_DIR)

EDIT_CHECK := $(APP_DIR)/tools/editcheck$(EXE_EXTENSION)
EDIT_STEPS ?= 30
EDIT_SEED ?= 1
EDIT_JOBS ?= 4

$(EDIT_CHECK): tools/pixels/editcheck.c $(PAGE_HEADERS) $(APP_DIR)/$(STATIC_TARGET) $(FLAGS_STAMP) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@if [ -n "$(pixel_pc_missing)" ]; then printf '%s was not found by pkg-config. The edit check links image and shape-cpu; build and install them into the prefix.\n' "$(pixel_pc_missing)" >&2; exit 1; fi
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) $(pixel_cflags) -o $@ $< $(LDFLAGS) $(SELF_LIBRARY) $(pixel_libs)

# The log has a line to a page: `equal`, `skipped` (it does not open), `DIFFERS`, or `EXIT` for a crash or a time-out.
check-edits: $(EDIT_CHECK) check-fonts ## Random edits of every pixel case: the layout that keeps results equals a fresh one
	@ls tools/pixels/cases/*.html | LD_LIBRARY_PATH="$(TEST_LD_PATH)" xargs -P $(EDIT_JOBS) -n 1 sh -c \
		'timeout 120 $(EDIT_CHECK) tools/fonts/FONTS $(FONTS_DIR) "$$1" $(EDIT_SEED) $(EDIT_STEPS) || echo "EXIT $$? $$1"' editcheck > $(APP_DIR)/edits.log 2>&1
	@grep -v '^equal\|^skipped\|^stopped\|^render\|^ ' $(APP_DIR)/edits.log | head -60; \
		printf 'equal %s, skipped %s, failed %s\n' $$(grep -c '^equal' $(APP_DIR)/edits.log) $$(grep -c '^skipped' $(APP_DIR)/edits.log) $$(grep -c '^DIFFERS\|^EXIT' $(APP_DIR)/edits.log); \
		! grep -q '^DIFFERS\|^EXIT' $(APP_DIR)/edits.log

LEDGER_DUMP := $(APP_DIR)/tools/ledger-dump$(EXE_EXTENSION)

$(LEDGER_DUMP): tools/ledger/dump.c $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ $< $(LDFLAGS) $(DEP_LIBS)

check-sections: ## Fail unless every citation in the rulings resolves to a pinned section, and prove the checker fails on planted ones
	@python3 -I tools/specs/sections.py check

check-paint-ledger: $(LEDGER_DUMP) ## Fail unless the drawn-state table covers layout's ledger exactly, and prove the check fails on planted tables
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/ledger/check-paint-ledger.py --dump $(LEDGER_DUMP) selftest
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/ledger/check-paint-ledger.py --dump $(LEDGER_DUMP) check

check-pixels: $(PIXEL_COMPARE) $(PIXEL_RENDER) check-fonts ## Check the recordings and the comparator, prove the comparator refuses planted pictures
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/pixels/check.py check --compare $(PIXEL_COMPARE) --fonts $(FONTS_DIR)
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/pixels/check.py selftest --compare $(PIXEL_COMPARE)

check-plant-anchors: ## Check that every planted defect's edit still applies exactly once, and the checker sees its own mistakes
	@python3 -I tools/check-plant-anchors.py
	@python3 -I tools/check-plant-anchors.py --controls

check-refusals: $(PIXEL_RENDER) check-fonts ## Check that what the painter does not draw is refused with the slice that will
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/pixels/check.py refusals --render $(PIXEL_RENDER) --fonts $(FONTS_DIR)

check-printed: $(PIXEL_RENDER) check-fonts ## Check that a box that pages divide is printed as whole boxes that each page cuts
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/pixels/check.py printed --render $(PIXEL_RENDER) --fonts $(FONTS_DIR)

check-released: $(PIXEL_RENDER) check-fonts ## Check that printed documents are drawn alike with finished pages let go
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/pixels/check.py released --render $(PIXEL_RENDER) --fonts $(FONTS_DIR)

pixel-score: $(PIXEL_COMPARE) $(PIXEL_RENDER) check-fonts ## Render every case and score it against the recordings (fails on a refused or wrong case)
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/pixels/check.py score --goldens --compare $(PIXEL_COMPARE) --render $(PIXEL_RENDER) --fonts $(FONTS_DIR)
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/pixels/measure_ours.py --compare $(PIXEL_COMPARE) --render $(PIXEL_RENDER) --fonts $(FONTS_DIR)

####################################################################
# Symbols
####################################################################

check-symbols: $(APP_DIR)/$(TARGET) ## Fail if any exported symbol lacks the version namespace
ifeq ($(OS_NAME), Linux)
	@leaked=$$(nm -D --defined-only $(APP_DIR)/$(TARGET) \
		| awk '$$2 ~ /^[TDBR]$$/ {print $$3}' \
		| grep -v '^$(LIBVER_SYMBOL)_' | grep -v '^_' || true); \
	if [ -n "$$leaked" ]; then \
		printf '### Exported symbols missing the $(LIBVER_SYMBOL)_ namespace ###\n%s\n' "$$leaked" >&2; \
		exit 1; \
	fi
	@unexported=$$(find include -name '*.h' -exec awk '/^#if DOXYGEN/{d=1} d==0 && /^[a-z_][A-Za-z0-9_ ]*\**[[:space:]]*glaypaint_[a-z0-9_]+[[:space:]]*\(/{print FILENAME": "$$0} /^#endif/{d=0}' {} + \
		| grep -vE 'typedef|static inline' || true); \
	if [ -n "$$unexported" ]; then \
		printf '### Public declarations without GLAYPAINT_API ###\n%s\n' "$$unexported" >&2; \
		exit 1; \
	fi
	@split=$$(nm -D --undefined-only $(APP_DIR)/$(TARGET) \
		| awk '{print $$2}' | grep '^$(LIBVER_SYMBOL)_' || true); \
	if [ -n "$$split" ]; then \
		printf '### Renamed but undefined - a split symbol ###\n%s\n' "$$split" >&2; \
		exit 1; \
	fi
	@nomacros=$$(find include src -name '*.h' \
		! -name 'libver.h' ! -name 'libver_gen.h' ! -name 'namespace.h' ! -name 'macros.h' \
		-exec grep -L '#include <ghoti.io/$(PROJECT)/macros.h>' {} + || true); \
	if [ -n "$$nomacros" ]; then \
		printf '### Headers that do not include macros.h ###\n%s\n' "$$nomacros" >&2; \
		exit 1; \
	fi
	@badguards=$$(find include src -name '*.h' -exec awk 'FNR==1{d=0} !d && /^#ifndef/{print $$2; d=1}' {} + \
		| awk '$$1 !~ /^GHOTI_IO_GLAYPAINT_/ {print $$1}' || true); \
	if [ -n "$$badguards" ]; then \
		printf '### Include guards with the wrong prefix ###\n%s\n' "$$badguards" >&2; \
		exit 1; \
	fi
	@dupguards=$$(find include src -name '*.h' -exec awk 'FNR==1{d=0} !d && /^#ifndef/{print $$2; d=1}' {} + \
		| sort | uniq -d || true); \
	if [ -n "$$dupguards" ]; then \
		printf '### Headers sharing an include guard ###\n%s\n' "$$dupguards" >&2; \
		exit 1; \
	fi
	@printf 'Every exported symbol carries the %s_ namespace.\n' "$(LIBVER_SYMBOL)"
else
	@printf 'check-symbols: skipped (Linux only)\n'
endif

# The programs are a target beside the gates, not the recipe of `test`: make does not run the recipe of a target one of
# whose prerequisites failed, with -k either, so one failing gate used to leave every test program unrun. With `make -k
# test` the programs now run whatever a gate does, and `test` fails if either does. .WAIT keeps them after the gates under
# -j, when the machine is free for the ones that measure time; a make older than 4.4 takes it for the empty target it is here.
.PHONY: run-tests .WAIT
.WAIT:

test: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES) $(TEST_GATES) .WAIT run-tests ## Build and run the tests

run-tests: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES)
	@failed=""; \
	for test_exe in $(TEST_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		printf '\n### Running %s ###\n\n' "$$test_name"; \
		LD_LIBRARY_PATH="$(TEST_LD_PATH)" $$test_exe --gtest_brief=1 || failed="$$failed $$test_name"; \
	done; \
	if [ -n "$$failed" ]; then printf '\n### Failing suites:%s ###\n' "$$failed" >&2; exit 1; fi

test-quiet: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES) ## Run tests, one line per suite
	@total_tests=0; total_passed=0; total_failed=0; total_time=0; failed_suites=""; any_failed=0; \
	printf '\n%-30s %8s %10s %s\n' "Test Suite" "Tests" "Time" "Status"; \
	for test_exe in $(TEST_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		output=$$(LD_LIBRARY_PATH="$(TEST_LD_PATH)" $$test_exe --gtest_brief=1 2>&1); \
		exit_code=$$?; \
		num_tests=$$(echo "$$output" | grep -oP '\[\s*=+\s*\]\s*\K\d+(?=\s+tests?)' | head -1); \
		time_ms=$$(echo "$$output" | grep -oP '\(\K\d+(?=\s*ms\s*total\))' | head -1); \
		[ -z "$$num_tests" ] && num_tests=0; \
		[ -z "$$time_ms" ] && time_ms=0; \
		total_tests=$$((total_tests + num_tests)); \
		total_time=$$((total_time + time_ms)); \
		if [ $$exit_code -eq 0 ]; then \
			total_passed=$$((total_passed + num_tests)); \
			printf '%-30s %8d %8dms PASS\n' "$$test_name" "$$num_tests" "$$time_ms"; \
		else \
			any_failed=1; \
			failures=$$(echo "$$output" | grep -oP '\[\s*FAILED\s*\]\s*\K\d+' | head -1); \
			[ -z "$$failures" ] && failures=$$num_tests; \
			[ "$$failures" -eq 0 ] && failures=1; \
			total_failed=$$((total_failed + failures)); \
			total_passed=$$((total_passed + num_tests - failures)); \
			printf '%-30s %8d %8dms FAIL (exit %d)\n' "$$test_name" "$$num_tests" "$$time_ms" "$$exit_code"; \
			failed_suites="$$failed_suites\n=== $$test_name FAILURES ===\n$$output\n"; \
		fi; \
	done; \
	if [ $$any_failed -eq 0 ]; then \
		printf '%-30s %8d %6dms PASS\n\n' "TOTAL" "$$total_tests" "$$total_time"; \
	else \
		printf '%-30s %8d %6dms FAIL (%d failed)\n' "TOTAL" "$$total_tests" "$$total_time" "$$total_failed"; \
		printf '%s\n' "$$failed_suites"; \
		exit 1; \
	fi

test-valgrind: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES) ## Run the tests under Valgrind
ifeq ($(OS_NAME), Linux)
	@for test_exe in $(TEST_EXECUTABLES); do \
		printf '\n### Valgrind %s ###\n\n' "$$(basename $$test_exe)"; \
		LD_LIBRARY_PATH="$(TEST_LD_PATH)" valgrind $(VALGRIND_FLAGS) $$test_exe --gtest_brief=1 || exit 1; \
	done
else
	@printf 'Valgrind is only available on Linux\n' >&2; exit 1
endif

test-valgrind-quiet: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES) ## Valgrind, one line per suite
ifeq ($(OS_NAME), Linux)
	@total_tests=0; total_failed=0; total_time=0; failed_suites=""; \
	printf '\n%-30s %8s %10s %s\n' "Test Suite (Valgrind)" "Tests" "Time" "Status"; \
	for test_exe in $(TEST_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		output=$$(LD_LIBRARY_PATH="$(TEST_LD_PATH)" valgrind $(VALGRIND_FLAGS) $$test_exe --gtest_brief=1 2>&1); \
		exit_code=$$?; \
		num_tests=$$(echo "$$output" | grep -oP '\[\s*=+\s*\]\s*\K\d+(?=\s+tests?)' | head -1); \
		time_ms=$$(echo "$$output" | grep -oP '\(\K\d+(?=\s*ms\s*total\))' | head -1); \
		[ -z "$$num_tests" ] && num_tests=0; \
		[ -z "$$time_ms" ] && time_ms=0; \
		total_tests=$$((total_tests + num_tests)); \
		total_time=$$((total_time + time_ms)); \
		has_leak=$$(echo "$$output" | grep -c "are definitely lost\|are indirectly lost\|are possibly lost" || true); \
		if [ $$exit_code -eq 0 ] && [ $$has_leak -eq 0 ]; then \
			printf '%-30s %8d %8dms PASS\n' "$$test_name" "$$num_tests" "$$time_ms"; \
		else \
			total_failed=$$((total_failed + 1)); \
			printf '%-30s %8d %8dms FAIL\n' "$$test_name" "$$num_tests" "$$time_ms"; \
			failed_suites="$$failed_suites\n=== $$test_name ===\n$$output\n"; \
		fi; \
	done; \
	if [ $$total_failed -eq 0 ]; then \
		printf '%-30s %8d %6dms PASS\n\n' "TOTAL" "$$total_tests" "$$total_time"; \
	else \
		printf '%-30s %8d %6dms FAIL (%d suites)\n' "TOTAL" "$$total_tests" "$$total_time" "$$total_failed"; \
		printf '%s\n' "$$failed_suites"; \
		exit 1; \
	fi
else
	@printf 'Valgrind is only available on Linux\n' >&2; exit 1
endif

####################################################################
# ASan + UBSan, in their own tree
####################################################################

UBSAN_CHECKS := undefined,float-cast-overflow
ASAN_UBSAN_FLAGS := -fsanitize=address,$(UBSAN_CHECKS) -fno-sanitize-recover=$(UBSAN_CHECKS) -fno-omit-frame-pointer -g -O1
COV_BUILD_DIR := ./build/$(BUILD)-cov
ASAN_BUILD_DIR := ./build/$(BUILD)-asan
ASAN_OBJ_DIR := $(ASAN_BUILD_DIR)/objects
ASAN_FLAGS_STAMP := $(ASAN_OBJ_DIR)/.flags
ASAN_APP_DIR := $(ASAN_BUILD_DIR)/apps
ASAN_LIBOBJECTS := $(patsubst src/%.c,$(ASAN_OBJ_DIR)/%.o,$(SOURCES))
ASAN_DEPFILES := $(ASAN_LIBOBJECTS:.o=.d) \
	$(foreach pair,$(TEST_PAIRS),$(ASAN_OBJ_DIR)/tests/$(basename $(notdir $(word 1,$(subst |, ,$(pair))))).d)
-include $(ASAN_DEPFILES)
ASAN_ARCHIVE := $(ASAN_APP_DIR)/$(STATIC_TARGET)
ASAN_SELF_LIBRARY := -Wl,--whole-archive $(ASAN_ARCHIVE) -Wl,--no-whole-archive $(DEP_LIBS)
ASAN_CFLAGS := $(CFLAGS) $(ASAN_UBSAN_FLAGS) -DGLAYPAINT_BUILD
ASAN_CXXFLAGS := $(CXXFLAGS) $(ASAN_UBSAN_FLAGS)
ASAN_LDFLAGS := $(LDFLAGS) $(ASAN_UBSAN_FLAGS)
ifeq ($(UNAME_S), Linux)
	ASAN_CFLAGS += -fPIC
endif

$(ASAN_OBJ_DIR)/%.o: src/%.c $(ASAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(ASAN_CFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(ASAN_ARCHIVE): $(ASAN_LIBOBJECTS)
	@mkdir -p $(@D)
	@rm -f $@
	ar rcs $@ $^

$(ASAN_OBJ_DIR)/tests/%.o: tests/%.cpp $(ASAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(ASAN_CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(ASAN_OBJ_DIR)/tests/%.o: tests/unit/%.cpp $(ASAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(ASAN_CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

define asan-test-executable-rule
ASAN_TEST_OBJ_$1 := $(ASAN_OBJ_DIR)/tests/$(basename $(notdir $1)).o

$(ASAN_APP_DIR)/$2$(EXE_EXTENSION): $$(ASAN_TEST_OBJ_$1) $(ASAN_ARCHIVE)
	@mkdir -p $$(@D)
	$(CXX) $(ASAN_CXXFLAGS) -o $$@ $$(ASAN_TEST_OBJ_$1) $(ASAN_LDFLAGS) $(ASAN_SELF_LIBRARY) $(DEP_LIBS) $(TESTFLAGS)
endef

$(foreach pair,$(TEST_PAIRS),\
	$(eval $(call asan-test-executable-rule,$(word 1,$(subst |, ,$(pair))),$(word 2,$(subst |, ,$(pair))))))

ASAN_TEST_EXECUTABLES := $(addprefix $(ASAN_APP_DIR)/,$(addsuffix $(EXE_EXTENSION),$(TEST_NAMES)))
ASAN_RUNTIME := $(shell $(CC) -print-file-name=libasan.so 2>/dev/null)

test-asan: $(ASAN_TEST_EXECUTABLES) ## Build with ASan+UBSan and run the tests
	@for test_exe in $(ASAN_TEST_EXECUTABLES); do \
		printf '\n### ASan+UBSan %s ###\n\n' "$$(basename $$test_exe)"; \
		LD_PRELOAD="$(ASAN_RUNTIME)$${LD_PRELOAD:+:$$LD_PRELOAD}" \
		LD_LIBRARY_PATH="$(ASAN_APP_DIR):$(LIB_INSTALL_PATH)/$(SUITE)$(if $(DEP_LIB_DIRS),:$(DEP_LIB_DIRS))" \
			$$test_exe --gtest_brief=1 || exit 1; \
	done
	@printf '\nASan+UBSan suite clean.\n'

# The ASan tree is built with its own flags (-O1 and the instrumentation), and
# with -Werror a warning that only those flags raise fails test-asan while
# `make test` passes; that goes unseen until someone runs test-asan, because
# nothing else builds the tree. So `make test` builds every ASan+UBSan test
# program, library objects and test objects and the link, without running
# them: running is test-asan's job. Linux only, where the sanitizer is part of
# the toolchain.
check-sanitizer-build: ## Fail if the ASan+UBSan test programs stop building
ifeq ($(OS_NAME), Linux)
check-sanitizer-build: $(ASAN_TEST_EXECUTABLES)
	@printf 'The ASan+UBSan test programs build.\n'
else
	@printf 'check-sanitizer-build: skipped (Linux only)\n'
endif

####################################################################
# Install
####################################################################

LDCONF_INSTALL_PATH ?= /etc/ld.so.conf.d
PC_REQUIRES := $(DEP_PCS)
PKGCONFIG_INSTALL_PATH ?= $(PC_INSTALL_PATH)

# The license texts and third-party notices, installed with the library.
INSTALL_DOCS := COPYING COPYING.LESSER
DOC_INSTALL_PATH ?= $(patsubst %/include,%/share,$(INCLUDE_INSTALL_PATH))/doc/$(SUITE)/$(PROJECT)$(BRANCH)

check-install-docs: ## Fail if install would leave a license or notice file behind
	@missing="$(filter-out $(INSTALL_DOCS),$(wildcard COPYING* NOTICE* THIRD_PARTY*))"; \
	if [ -n "$$missing" ]; then echo "check-install-docs: not in INSTALL_DOCS: $$missing"; exit 1; fi
	@$(MAKE) --no-print-directory -n -o all install | grep -F 'cp $(INSTALL_DOCS) $(DOC_INSTALL_PATH)/' >/dev/null || \
		{ echo "check-install-docs: install does not copy $(INSTALL_DOCS)"; exit 1; }

test: check-install-docs
.PHONY: check-install-docs

install: all ## Install the library
	@mkdir -p $(LIB_INSTALL_PATH)/$(SUITE)
ifeq ($(OS_NAME), Linux)
	@cp $(APP_DIR)/$(TARGET) $(LIB_INSTALL_PATH)/$(SUITE)/
	@ln -f -s $(TARGET) $(LIB_INSTALL_PATH)/$(SUITE)/$(SO_NAME)
	@ln -f -s $(SO_NAME) $(LIB_INSTALL_PATH)/$(SUITE)/$(BASE_NAME)
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then mkdir -p $(LDCONF_INSTALL_PATH); fi
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then echo "$(LIB_INSTALL_PATH)/$(SUITE)" > $(LDCONF_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).conf; fi
endif
ifeq ($(OS_NAME), Windows)
	@mkdir -p $(BIN_INSTALL_PATH) $(LIB_INSTALL_PATH)/$(SUITE)
	@cp $(APP_DIR)/$(TARGET).a $(LIB_INSTALL_PATH)/$(SUITE)/
	@cp $(APP_DIR)/$(TARGET) $(BIN_INSTALL_PATH)/
endif
	@rm -rf $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	@mkdir -p $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	@if [ -d include/ghoti.io ]; then \
		cp -r include/ghoti.io $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)/ ; \
	fi
	@if [ -d $(GEN_DIR)/ghoti.io ]; then \
		cp -r $(GEN_DIR)/ghoti.io $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)/ ; \
	fi
	@mkdir -p $(PKGCONFIG_INSTALL_PATH)
	@cat pkgconfig/$(SUITE)-$(PROJECT).pc | sed 's/(SUITE)/$(SUITE)/g; s/(PROJECT)/$(PROJECT)/g; s/(BRANCH)/$(BRANCH)/g; s/(VERSION)/$(VERSION)/g; s|(PC_LIB_DIR)|$(PC_LIB_DIR)|g; s|(PC_INCLUDE_DIR)|$(PC_INCLUDE_DIR)|g; s|(REQUIRES)|$(PC_REQUIRES)|g' > $(PKGCONFIG_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).pc
	@mkdir -p $(DOC_INSTALL_PATH)
	@cp $(INSTALL_DOCS) $(DOC_INSTALL_PATH)/
ifeq ($(OS_NAME), Linux)
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then ldconfig >> /dev/null 2>&1; fi
endif
	@echo "Ghoti.io $(PROJECT)$(BRANCH) installed"

uninstall: ## Delete the installed files
	@rm -rf $(DOC_INSTALL_PATH)
ifeq ($(OS_NAME), Linux)
	@rm -f $(LIB_INSTALL_PATH)/$(SUITE)/$(BASE_NAME)*
	@rm -f $(LDCONF_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).conf
endif
ifeq ($(OS_NAME), Windows)
	@rm -f $(LIB_INSTALL_PATH)/$(SUITE)/$(TARGET).a
	@rm -f $(BIN_INSTALL_PATH)/$(TARGET)
endif
	@rm -rf $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	@rm -f $(PKGCONFIG_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).pc
ifeq ($(OS_NAME), Linux)
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then ldconfig >> /dev/null 2>&1; fi
endif
	@echo "Ghoti.io $(PROJECT)$(BRANCH) has been uninstalled"

debug: ## Build in DEBUG mode
	make all BUILD=debug

install-debug: ## Install the DEBUG library
	make install BUILD=debug

uninstall-debug: ## Uninstall the DEBUG library
	make uninstall BUILD=debug

test-debug: ## Run the tests in DEBUG mode
	make test BUILD=debug

test-valgrind-debug: ## Valgrind in DEBUG mode
	make test-valgrind BUILD=debug

watch-debug: ## Watch and rebuild in DEBUG mode
	make watch BUILD=debug

test-watch-debug: ## Watch and test in DEBUG mode
	make test-watch BUILD=debug

docs: ## Generate documentation under docs/
	doxygen

docs-pdf: docs ## Generate the PDF manual
	cd ./docs/latex/ && make
	mv -f ./docs/latex/refman.pdf ./docs/$(SUITE)-$(PROJECT)$(BRANCH)-docs.pdf

cloc: ## Count the lines of code used in the project
	cloc src include tests Makefile

coverage: ## Build instrumented, run the tests, and report line coverage
	@rm -rf $(COV_BUILD_DIR)/objects/*.gcda \
		$(COV_BUILD_DIR)/objects/*/*.gcda 2> /dev/null || true
	@status=0; \
	$(MAKE) --no-print-directory test TEST_GATES= \
		BUILD_DIR=$(COV_BUILD_DIR) \
		EXTRA_CFLAGS="--coverage -O0 -fprofile-update=atomic" \
		EXTRA_LDFLAGS="--coverage" > /dev/null || status=$$?; \
	if [ $$status -eq 0 ]; then \
		tools/coverage.sh $(COV_BUILD_DIR)/objects || status=$$?; \
	else \
		printf 'coverage: the instrumented test run failed; no report\n' >&2; \
	fi; \
	exit $$status

clean: ## Remove the build directories
	-@rm -rf ./build

help: ## Display this help
	@grep -E '^[ a-zA-Z_-]+:.*?## .*$$' Makefile | sort | sed 's/\([^:]*\):.*## \(.*\)/\1:\2/' | awk -F: '{printf "%-22s %s\n", $$1, $$2}'

####################################################################
# Flag stamps. At the end so they are not the default goal, and so the
# directories they name have already been assigned.
####################################################################

####################################################################
# Fuzzing (libFuzzer) and the committed seeds' replay
####################################################################
#
# The fuzz build compiles the library again with -fsanitize=fuzzer-no-link: libFuzzer steers by the coverage it sees, and a
# harness linked against an uninstrumented library sees none of the painter's branches. -w: the fuzz tree is not a warning gate.
FUZZ_CC ?= clang
FUZZ_SAN := -fsanitize=address,$(UBSAN_CHECKS) -fno-sanitize-recover=all -fno-omit-frame-pointer -g -O1 -fstrict-aliasing -ffp-contract=off
FUZZ_DIR = $(BUILD_DIR)/fuzz
FUZZ_OBJECTS := $(patsubst src/%.c,$(BUILD_DIR)/fuzz/objects/%.o,$(SOURCES))
FUZZ_CORPUS := tests/fuzz/corpus/paint
# A smoke run by default; for a campaign: make fuzz FUZZ_TIME=3600
FUZZ_TIME ?= 60

$(BUILD_DIR)/fuzz/objects/%.o: src/%.c $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	@$(FUZZ_CC) $(FUZZ_SAN) -fsanitize=fuzzer-no-link -std=c17 -w $(INCLUDE) -c $< -o $@ -MMD -MP -MF $(@:.o=.d)

-include $(FUZZ_OBJECTS:.o=.d)

$(BUILD_DIR)/fuzz/apps/fuzz_paint: tests/fuzz/fuzz_paint.c $(PAGE_HEADERS) $(FUZZ_OBJECTS) $(FLAGS_STAMP)
	@command -v $(FUZZ_CC) >/dev/null || { echo "fuzzing requires $(FUZZ_CC); install clang or set FUZZ_CC"; exit 1; }
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_SAN) -fsanitize=fuzzer -std=c17 -D_GNU_SOURCE -w $(INCLUDE) $(pixel_cflags) -o $@ $< $(FUZZ_OBJECTS) $(LDFLAGS) $(DEP_LIBS) $(pixel_libs) -lm

# What the fuzzer finds stays in the build directory's corpus, from which an input worth keeping is committed as a seed.
fuzz: $(BUILD_DIR)/fuzz/apps/fuzz_paint check-fonts ## Run the painter's fuzzer for $(FUZZ_TIME) seconds (requires clang)
	@mkdir -p $(FUZZ_DIR)/corpus
	@GLAYPAINT_FUZZ_FONTS_DIR=$(FONTS_DIR) LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(FUZZ_DIR)/apps/fuzz_paint $(FUZZ_DIR)/corpus $(FUZZ_CORPUS) \
		-max_total_time=$(FUZZ_TIME) -timeout=60 -rss_limit_mb=4096 -print_final_stats=1 -artifact_prefix=$(FUZZ_DIR)/

# Every committed seed, fed once in an ordinary build: a seed is a test, and needs no clang. The gate is seen to fail first: the
# replay built with GLAYPAINT_REPLAY_PLANT aborts after its first input.
FUZZ_REPLAY_DIR = $(APP_DIR)/fuzz-replay
FUZZ_REPLAY_DEPS = tests/fuzz/fuzz_paint.c tests/fuzz/replay_main.c $(PAGE_HEADERS) $(APP_DIR)/$(STATIC_TARGET) $(FLAGS_STAMP)
FUZZ_REPLAY_BUILD = $(CC) $(CFLAGS) $(INCLUDE) $(pixel_cflags) -o $@ tests/fuzz/fuzz_paint.c tests/fuzz/replay_main.c $(LDFLAGS) $(SELF_LIBRARY) $(pixel_libs)

$(APP_DIR)/fuzz-replay/fuzz_paint$(EXE_EXTENSION): $(FUZZ_REPLAY_DEPS) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(FUZZ_REPLAY_BUILD)

$(APP_DIR)/fuzz-replay/planted$(EXE_EXTENSION): $(FUZZ_REPLAY_DEPS) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(FUZZ_REPLAY_BUILD) -DGLAYPAINT_REPLAY_PLANT

fuzz-replay: $(APP_DIR)/fuzz-replay/fuzz_paint$(EXE_EXTENSION) $(APP_DIR)/fuzz-replay/planted$(EXE_EXTENSION) check-fonts ## Replay the fuzzer's committed seeds
	@bad=$$(find tests/fuzz/corpus -type f -name 'seed*'); \
	if [ -n "$$bad" ]; then printf 'fuzz-replay: FAIL: named so that .gitignore may hide them: %s\n' "$$bad" >&2; exit 1; fi; \
	seeds=$$(ls $(FUZZ_CORPUS)/*.seed 2>/dev/null); \
	if [ -z "$$seeds" ]; then printf 'fuzz-replay: FAIL: there are no committed seeds\n' >&2; exit 1; fi; \
	if GLAYPAINT_FUZZ_FONTS_DIR=$(FONTS_DIR) LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(FUZZ_REPLAY_DIR)/planted$(EXE_EXTENSION) $$seeds > $(BUILD_DIR)/fuzz-replay.log 2>&1; then \
		printf 'fuzz-replay: FAIL: the planted replay exited 0; this gate cannot see a crash\n' >&2; exit 1; fi; \
	if ! GLAYPAINT_FUZZ_FONTS_DIR=$(FONTS_DIR) LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(FUZZ_REPLAY_DIR)/fuzz_paint$(EXE_EXTENSION) $$seeds > $(BUILD_DIR)/fuzz-replay.log 2>&1; then \
		printf 'fuzz-replay: FAIL: crashed on %s\n' "$$(grep '^replay: ' $(BUILD_DIR)/fuzz-replay.log | tail -1 | cut -c9-)" >&2; \
		tail -20 $(BUILD_DIR)/fuzz-replay.log >&2; exit 1; fi; \
	printf 'fuzz-replay: %d committed seeds replayed without a crash; the planted replay was seen to fail\n' $$(echo "$$seeds" | wc -l)

.PHONY: fuzz fuzz-replay

# The web-platform-tests reftests of tools/wpt/DIRS: they need a checkout, so this is no gate of `make test`. The
# tests are fetched first (tools/wpt/fetch.sh).
WPT_ROOT ?= third_party/wpt
# WPT_PAGES, when set, limits a run to those tests or directories (paths under WPT_ROOT). Such a run says that it is
# partial and writes its own results file.
WPT_PAGES ?=
WPT_RESULTS = $(BUILD_DIR)/wpt-results$(if $(WPT_PAGES),-partial).tsv

check-wpt-runner: ## Prove the reftest runner finds planted wrong pictures, pages, page counts, unnamed fails and stale entries
	@python3 -B tools/wpt/wpt.py --selftest

wpt-score: $(PIXEL_RENDER) check-fonts ## Score the painter on the web-platform-tests reftests (tools/wpt/fetch.sh first)
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -B tools/wpt/wpt.py --render $(PIXEL_RENDER) --fonts $(FONTS_DIR) \
		--root $(WPT_ROOT) --out $(WPT_RESULTS) $(WPT_PAGES)

# The directories whose crash tests hold: each is drawn, or refused by name.
WPT_CRASHTESTS ?= mathml
wpt-crashtests: $(PIXEL_RENDER) check-fonts ## Draw the web-platform-tests crash tests of WPT_CRASHTESTS (tools/wpt/fetch.sh first)
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -B tools/wpt/wpt.py --crashtests --render $(PIXEL_RENDER) --fonts $(FONTS_DIR) \
		--root $(WPT_ROOT) $(WPT_CRASHTESTS)

.PHONY: wpt-score wpt-crashtests check-wpt-runner

# tools/mixed: pages that mix features. The comparison with the browsers is run by hand (documentation/design.md, 23).
check-mixed: $(PIXEL_COMPARE) $(PIXEL_RENDER) check-fonts ## Check the generator of mixed pages, its shrinker, and the kept pages against the browsers' recordings
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -B tools/mixed/mixed.py check --compare $(PIXEL_COMPARE) --render $(PIXEL_RENDER) --fonts $(FONTS_DIR)

.PHONY: check-mixed

.PHONY: force-flags

$(FLAGS_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC) $(CXX) $(LIB_CFLAGS) $(CFLAGS) $(CXXFLAGS) $(LDFLAGS) $(INCLUDE) $(SELF_LIBRARY) $(DEP_LIBS) $(AS_NEEDED) $(TESTFLAGS) $(TEST_LDFLAGS) $(OS_SPECIFIC_LIBRARY_NAME_FLAG) $(pixel_cflags) $(pixel_libs) $(FUZZ_CC) $(FUZZ_SAN)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@

$(ASAN_FLAGS_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC) $(CXX) $(ASAN_CFLAGS) $(ASAN_CXXFLAGS) $(ASAN_LDFLAGS) $(INCLUDE) $(ASAN_SELF_LIBRARY) $(DEP_LIBS) $(TESTFLAGS)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@

####################################################################
# tools/pdf/print.c: an HTML document printed to a tagged PDF. Built on request
# only; it links pdf-scene, which nothing else here needs.
####################################################################

PDF_PRINT := $(APP_DIR)/tools/print$(EXE_EXTENSION)
PDF_PRINT_PCS := $(foreach d,pdf-scene pdf image shape-cpu,ghoti.io-$(d)$(BRANCH))
pdf_print_pkg = $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config $(1) $(PDF_PRINT_PCS) 2>/dev/null)

$(PDF_PRINT): tools/pdf/print.c tools/pixels/page.h $(wildcard tools/pixels/render_*.h) $(APP_DIR)/$(STATIC_TARGET) $(FLAGS_STAMP) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --exists --print-errors $(PDF_PRINT_PCS) || { printf 'print-pdf links pdf-scene, pdf, image and shape-cpu; build and install them into the prefix.\n' >&2; exit 1; }
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) $(call pdf_print_pkg,--cflags) -o $@ $< $(LDFLAGS) $(SELF_LIBRARY) $(call pdf_print_pkg,--libs) -lm

.PHONY: print-pdf
print-pdf: $(PDF_PRINT) ## Build the HTML to tagged PDF tool

# On request as print-pdf is, and for its reason: `make test` does not need pdf-scene.
.PHONY: check-print-pdf
check-print-pdf: $(PDF_PRINT) check-fonts ## Check the tagging and the refusals of the HTML to PDF tool
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -I tools/pdf/check.py $(PDF_PRINT) tools/fonts/FONTS $(FONTS_DIR)
