CXX := i686-w64-mingw32-g++
# D3D9 reduces x87 precision; keep clock arithmetic on SSE2.
CXXFLAGS := -std=c++17 -Wall -Wextra -O2 -msse2 -mfpmath=sse -mstackrealign -static -Ibuild
TOOLS := ../../tools
SOURCES := fps.cpp engine.cpp engine.h fps.h fps_menu.h

.DEFAULT_GOAL := build/fps-test.exe

build:
	mkdir -p $@

fps_menu.h: fps_menu.py $(TOOLS)/menu_settings.py
	PYTHONPATH=$(TOOLS) python3 -B $< > $@.tmp && mv $@.tmp $@

build/menu.qb: $(TOOLS)/menu_settings.py | build
	PYTHONPATH=$(TOOLS) python3 -B -c 'import menu_settings as qb; open("$@", "wb").write(qb.DEFS + qb.NAMES + bytes(1))'

# The developer harness maps absolute game addresses. The loader must reserve
# that range before the CRT or another DLL can allocate it. Only this test EXE
# is fixed-base; the shipping ASI keeps its usual ASLR/relocation settings.
TEST_LDFLAGS := -Wl,--image-base,0x3f0000,--disable-dynamicbase,--disable-reloc-section \
	-Wl,--section-start,.mtxmap=0x3f1000,--section-start,.text=0x7a8000

build/fps-test.exe: test.cpp ../src/motion_history.h ../src/menu_presses.h $(SOURCES) Makefile | build
	$(CXX) $(CXXFLAGS) $(TEST_LDFLAGS) test.cpp engine.cpp -o $@

# MSYS2/MinGW on Windows runs the native test directly; Linux can use Wine.
TEST_RUNNER ?= $(if $(filter Windows_NT,$(OS)),,wine)

.PHONY: test
test: build/fps-test.exe build/menu.qb
	env -u MTX_TEST_HOST_FIRST $(TEST_RUNNER) ./$< "$(GAME)/MTX.exe" build/menu.qb
	MTX_TEST_HOST_FIRST=1 $(TEST_RUNNER) ./$< "$(GAME)/MTX.exe" build/menu.qb
