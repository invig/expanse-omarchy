CXX ?= g++

OUT     ?= expanse.so
SOURCES  = src/main.cpp src/Canvas.cpp src/CanvasInput.cpp src/CanvasStore.cpp src/CanvasScreen.cpp src/CanvasSpaces.cpp src/Render.cpp src/Arrange.cpp src/Nearest.cpp src/Store.cpp src/Json.cpp src/HotCorner.cpp src/Later.cpp src/Perf.cpp src/Toast.cpp src/Mode.cpp src/Log.cpp
HEADERS  = $(wildcard src/*.hpp)
# The Lua Hyprland itself links (5.5 for 0.56), found the way its CMake does.
LUA_PKG ?= $(shell for p in lua55 lua5.5 lua-55 lua-5.5 lua; do pkg-config --exists "$$p >= 5.5" && echo $$p && break; done)
PKGS     = pixman-1 libdrm hyprland pangocairo libinput libudev wayland-server xkbcommon $(LUA_PKG)

CXXFLAGS ?= -O2 -g
CXXFLAGS += -shared -fPIC -std=c++2b -Wno-narrowing
ifeq ($(CXX),g++)
    # Lets Hyprland unload and reload the plugin in one session.
    CXXFLAGS += -fno-gnu-unique
endif

.PHONY: all clean

all: $(OUT)

$(OUT): $(SOURCES) $(HEADERS)
	$(CXX) $(CXXFLAGS) $(SOURCES) -o $@.next `pkg-config --cflags $(PKGS)`
	mv -f $@.next $@

clean:
	rm -rf $(OUT) $(OUT).next .build

.PHONY: test layer-click-test
test: .build/nearest_test .build/store_test
	.build/nearest_test
	.build/store_test

# Clicks, scrolls and pinches over a top or overlay layer while zoomed out.
# g++ 14: the plugin is C++23. Fails until that input is left for the layer.
LAYER_CLICK_SRC = tests/layer_click_test.cpp tests/support/toast_link.cpp \
	src/Canvas.cpp src/CanvasInput.cpp src/CanvasScreen.cpp src/CanvasSpaces.cpp src/CanvasStore.cpp \
	src/Mode.cpp src/Later.cpp src/Log.cpp src/HotCorner.cpp src/Arrange.cpp src/Nearest.cpp src/Store.cpp src/Json.cpp \
	tests/support/hyprutils/src/math/Box.cpp tests/support/hyprutils/src/math/Vector2D.cpp
.build/layer_click_test: $(LAYER_CLICK_SRC) $(HEADERS) tests/support/shim/expanse_hyprland_stub.hpp
	@mkdir -p .build
	g++-14 -std=c++2b -O1 -g -Itests/support/shim -Itests/support/hyprutils/include $(LAYER_CLICK_SRC) -o $@ -lwayland-server

layer-click-test: .build/layer_click_test
	.build/layer_click_test

.build/nearest_test: tests/nearest_test.cpp src/Nearest.cpp src/Nearest.hpp
	@mkdir -p .build
	$(CXX) -std=c++2b -O1 -g tests/nearest_test.cpp src/Nearest.cpp -o $@ `pkg-config --cflags --libs hyprutils`

.build/store_test: tests/store_test.cpp src/Store.cpp src/Store.hpp src/Json.cpp src/Json.hpp
	@mkdir -p .build
	$(CXX) -std=c++2b -O1 -g tests/store_test.cpp src/Store.cpp src/Json.cpp -o $@ `pkg-config --cflags --libs hyprutils`
