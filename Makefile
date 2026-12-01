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

.PHONY: test test-app-id-placement
test: .build/nearest_test .build/store_test test-app-id-placement
	.build/nearest_test
	.build/store_test

# Fails until a new window is anchored to its own process, not to a copied app id.
# Needs hyprutils (pkg-config), pixman, and wayland-server.
PLACEMENT_SRC = src/Canvas.cpp src/CanvasInput.cpp src/CanvasStore.cpp src/CanvasScreen.cpp src/CanvasSpaces.cpp src/Arrange.cpp src/Nearest.cpp src/Store.cpp src/Json.cpp src/Later.cpp src/Log.cpp
.build/app_id_placement_test: tests/app_id_placement_test.cpp tests/support/expanse_test_hyprland.hpp $(PLACEMENT_SRC) $(HEADERS)
	@mkdir -p .build
	$(CXX) -std=c++2b -O1 -g -Wno-narrowing -I tests/support -I src tests/app_id_placement_test.cpp $(PLACEMENT_SRC) -o $@ \
		`pkg-config --cflags --libs hyprutils pixman-1 wayland-server`

test-app-id-placement: .build/app_id_placement_test
	.build/app_id_placement_test

.build/nearest_test: tests/nearest_test.cpp src/Nearest.cpp src/Nearest.hpp
	@mkdir -p .build
	$(CXX) -std=c++2b -O1 -g tests/nearest_test.cpp src/Nearest.cpp -o $@ `pkg-config --cflags --libs hyprutils`

.build/store_test: tests/store_test.cpp src/Store.cpp src/Store.hpp src/Json.cpp src/Json.hpp
	@mkdir -p .build
	$(CXX) -std=c++2b -O1 -g tests/store_test.cpp src/Store.cpp src/Json.cpp -o $@ `pkg-config --cflags --libs hyprutils`
