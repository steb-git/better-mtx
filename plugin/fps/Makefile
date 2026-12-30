CXX := i686-w64-mingw32-g++
# D3D9 reduces x87 precision; keep clock arithmetic on SSE2.
CXXFLAGS := -std=c++17 -Wall -Wextra -O2 -msse2 -mfpmath=sse -mstackrealign -static -Ibuild
TOOLS := ../../tools
SOURCES := fps.cpp engine.cpp engine.h build/fps_menu.h

build/MTXFPSUnlock.asi: $(SOURCES)
	$(CXX) $(CXXFLAGS) -shared -s fps.cpp engine.cpp -o $@

build:
	mkdir -p $@

build/fps_menu.h: fps_menu.py $(TOOLS)/menu_settings.py | build
	PYTHONPATH=$(TOOLS) python3 -B $< > $@.tmp && mv $@.tmp $@

build/menu.qb: $(TOOLS)/menu_settings.py | build
	PYTHONPATH=$(TOOLS) python3 -B -c 'import menu_settings as qb; open("$@", "wb").write(qb.DEFS + qb.NAMES + bytes(1))'

build/fps-test.exe: test.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -Wl,--image-base,0x10000000 test.cpp engine.cpp -o $@

.PHONY: test
test: build/fps-test.exe build/menu.qb
	wine $< "$(GAME)/MTX.exe" build/menu.qb
	MTX_TEST_HOST_FIRST=1 wine $< "$(GAME)/MTX.exe" build/menu.qb
