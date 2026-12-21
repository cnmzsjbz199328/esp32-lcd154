# Host tests for lib/gemini_core: plain C++17, no board, no network, no key.
#   make -C tests/gemini test
CXX ?= g++
CXXFLAGS ?= -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -Werror -D_GLIBCXX_ASSERTIONS \
            -fsanitize=undefined -fsanitize-undefined-trap-on-error
CORE_DIR = ../../lib/gemini_core
CORE = $(wildcard $(CORE_DIR)/gemini/*.cpp)
HEADERS = $(wildcard $(CORE_DIR)/gemini/*.h)
LIBS =
ifeq ($(OS),Windows_NT)
EXE = .exe
endif

test: gemini_core_tests$(EXE) gemini_link_tests$(EXE) backlight_tests$(EXE)
	./gemini_core_tests$(EXE)
	./gemini_link_tests$(EXE)
	./backlight_tests$(EXE)

backlight-test: backlight_tests$(EXE)
	./backlight_tests$(EXE)

backlight_tests$(EXE): test_backlight.cpp backlight_stubs/Arduino.h ../../boards/touch_lcd_154/board.cpp
	$(CXX) $(CXXFLAGS) -Ibacklight_stubs -I../../lib/bsp_api -I../../boards/touch_lcd_154 test_backlight.cpp ../../boards/touch_lcd_154/board.cpp -o $@

gemini_core_tests$(EXE): test_core.cpp os_std.cpp $(CORE) $(HEADERS)
	$(CXX) $(CXXFLAGS) -I$(CORE_DIR) test_core.cpp os_std.cpp $(CORE) -o $@ $(LIBS) -lpthread

gemini_link_tests$(EXE): test_link.cpp os_std.cpp $(CORE) $(HEADERS)
	$(CXX) $(CXXFLAGS) -I$(CORE_DIR) test_link.cpp os_std.cpp $(CORE) -o $@ $(LIBS) -lpthread

clean:
	rm -f gemini_core_tests gemini_core_tests.exe gemini_link_tests gemini_link_tests.exe backlight_tests backlight_tests.exe

.PHONY: test backlight-test clean
