# Perft test binary: tests/test_board.cpp, the frozen BoardReference oracle and ../core/.
#
# Dynamic like the top-level Makefile: no source, header or object file is listed by hand.
# test_board.cpp is the entry point, every other .cpp in tests/ (BoardReference.cpp) and
# every .cpp in ../core/ is discovered with $(wildcard) and linked in, header dependencies
# come from the compiler (-MMD -MP), and objects live in build/<config>/ with their source
# subdirectory mirrored (../core/Board.cpp -> build/O2/core/Board.o), so two files with the
# same name can never collide and `make` (-O2) and `make debug` (-O0) never share objects.
# The default configuration builds ./test_board.exe; any other optimisation level writes
# build/<config>/test_board.exe.

# --- Platform --------------------------------------------------------------------------
ifeq ($(OS),Windows_NT)
EXEEXT      := .exe
# Run recipes through cmd.exe. Leaving the shell to make's own detection is unreliable on
# Windows: it sometimes picks an sh.exe that cannot spawn `rm`, which breaks `clean`.
SHELL       := cmd.exe
.SHELLFLAGS := /C
to_native   = $(subst /,\,$1)
make_dir    = if not exist "$(call to_native,$1)" mkdir "$(call to_native,$1)"
rm_dir      = if exist "$(call to_native,$1)" rmdir /S /Q "$(call to_native,$1)"
rm_file     = if exist "$(call to_native,$1)" del /Q /F "$(call to_native,$1)"
invoke      = $(call to_native,$1)
else
EXEEXT      :=
to_native   = $1
make_dir    = mkdir -p "$1"
rm_dir      = rm -rf "$1"
rm_file     = rm -f "$1"
invoke      = $(if $(findstring /,$1),$1,./$1)
endif

# Directory part of a path, without the trailing slash, in native separators.
dir_of = $(call to_native,$(patsubst %/,%,$(dir $1)))

# --- Toolchain and flags ---------------------------------------------------------------
# Override on the command line, e.g. `make OPT=-O0` or `make SFML_DIR=D:/libs/SFML-2.6.1`.
CXX         := g++ -m64
DEFAULT_OPT := -O2
OPT         ?= $(DEFAULT_OPT)
CXXFLAGS    ?= $(OPT) -g -Wall -std=c++17
CPPFLAGS    ?=
LDFLAGS     ?=
LDLIBS      := -lsfml-graphics-s-d -lsfml-window-s-d -lsfml-system-s-d -lopengl32 -lfreetype -lwinmm -lgdi32

# SFML 2.6.1 static debug libraries, in the default install location.
SFML_DIR ?= C:/SFML-2.6.1
CPPFLAGS += -I$(SFML_DIR)/include
LDFLAGS  += -L$(SFML_DIR)/lib

# --- Layout ----------------------------------------------------------------------------
# One object directory per optimisation level, derived from OPT: `make OPT=-O0` compiles
# into build/O0 and leaves build/O2 untouched.
empty     :=
space     := $(empty) $(empty)
CONFIG    := $(subst -,,$(strip $(OPT)))
CONFIG    := $(if $(strip $(CONFIG)),$(subst $(space),_,$(CONFIG)),default)
BUILD_DIR := build/$(CONFIG)

# test_board.cpp is the entry point; helpers next to it and all of ../core/ come along.
TEST_SRCS := test_board.cpp $(filter-out test_board.cpp,$(wildcard *.cpp))
CORE_SRCS := $(wildcard ../core/*.cpp)

TEST_OBJS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(TEST_SRCS))
CORE_OBJS := $(patsubst ../core/%.cpp,$(BUILD_DIR)/core/%.o,$(CORE_SRCS))
OBJS      := $(TEST_OBJS) $(CORE_OBJS)
DEPS      := $(OBJS:.o=.d)

# The default build keeps ./test_board.exe; other configurations get a binary in their own
# directory so switching OPT never overwrites the optimised one.
TARGET := $(if $(filter $(DEFAULT_OPT),$(OPT)),test_board$(EXEEXT),$(BUILD_DIR)/test_board$(EXEEXT))

# --- Rules -----------------------------------------------------------------------------
.PHONY: all clean bench debug
.DELETE_ON_ERROR:

all: $(TARGET)

$(TARGET): $(OBJS)
	@$(call make_dir,$(call dir_of,$@))
	$(CXX) $^ $(LDFLAGS) $(LDLIBS) -o $@

# Sources in tests/ itself: test_board.cpp -> build/O2/test_board.o.
$(BUILD_DIR)/%.o: %.cpp
	@$(call make_dir,$(call dir_of,$@))
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

# Sources one directory up: ../core/Board.cpp -> build/O2/core/Board.o.
$(BUILD_DIR)/core/%.o: ../core/%.cpp
	@$(call make_dir,$(call dir_of,$@))
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

# The compiler wrote one .d file next to every object while compiling it.
-include $(DEPS)

clean:
	@echo Removing build/ and $(TARGET)
	@$(call rm_dir,build)
	@$(call rm_file,$(TARGET))

# Runs the fixed benchmark (start position depth 5, Kiwipete depth 4).
bench: $(TARGET)
	@$(call invoke,$(TARGET)) --bench

# Unoptimised test binary for stepping through a debugger: build/O0/test_board.exe
# (build/O0 is what OPT=-O0 maps to). The optimised objects in build/O2 are left alone, so
# the next plain `make` has nothing to rebuild.
debug:
	$(MAKE) OPT=-O0
	@echo Unoptimised binary: build/O0/test_board$(EXEEXT)
