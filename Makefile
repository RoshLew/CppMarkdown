# MinGW-w64 (MSYS2 UCRT64) build, for PCs without Visual Studio. Run it through build.cmd.
CONFIG ?= Release
SHELL := cmd.exe
.SHELLFLAGS := /c

CXX := g++
OUT := bin/$(CONFIG)
OBJ := obj/mingw/$(CONFIG)

CXXFLAGS := -std=c++20 -municode -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-missing-field-initializers -Wno-trigraphs -Wno-misleading-indentation -Wno-free-nonheap-object \
            -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000006 -MMD -MP
# Static, so the programs run without the MSYS2 DLLs.
LDFLAGS := -static
LDLIBS := -lcomctl32 -lcomdlg32 -ldwmapi -lgdiplus -lgdi32 -lshell32 -lshlwapi -luxtheme -lxmllite -lurlmon -loleaut32 -lole32 -luuid

ifeq ($(CONFIG),Debug)
CXXFLAGS += -O0 -g
else
CXXFLAGS += -O2
LDFLAGS += -s
endif

CORE := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard src/core/*.cpp))
APP := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard src/app/*.cpp))
TESTS := $(OBJ)/tests/tests.o
RES := $(OBJ)/res/app.res.o

$(foreach d,$(OUT) $(OBJ)/src/core $(OBJ)/src/app $(OBJ)/tests $(OBJ)/res,$(shell if not exist "$(subst /,\,$d)" mkdir "$(subst /,\,$d)"))

all: $(OUT)/CppMark.exe $(OUT)/Tests.exe

$(OUT)/CppMark.exe: $(CORE) $(APP) $(RES)
	$(CXX) $(LDFLAGS) -mwindows -municode $^ -o $@ $(LDLIBS)

$(OUT)/Tests.exe: $(CORE) $(TESTS)
	$(CXX) $(LDFLAGS) -mconsole $^ -o $@ $(LDLIBS)

$(OBJ)/%.o: %.cpp Makefile
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(RES): res/mingw.rc res/app.rc res/app.manifest res/resource.h res/cppmark.ico
	windres --include-dir res $< -o $@

-include $(CORE:.o=.d) $(APP:.o=.d) $(TESTS:.o=.d)

.PHONY: all
