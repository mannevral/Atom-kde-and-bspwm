PYTHON ?= python3
CXX ?= g++
CXXFLAGS ?= -O2 -Wall -Wextra -Wpedantic
QMLFORMAT ?= /usr/lib/qt6/bin/qmlformat
BSPWM_CFLAGS = $(shell pkg-config --cflags x11 xrender xext cairo json-c)
BSPWM_LIBS = $(shell pkg-config --libs x11 xrender xext cairo json-c)

NATIVE_TESTS = build/test-interaction build/test-lava build/test-state
CPP_SOURCES = $(wildcard atom/*.cpp atom/*.hpp tests/*.cpp)
QML_SOURCES = $(wildcard shell/*.qml shell/theme/*.qml)

.PHONY: test test-python test-native preview renderer-bspwm format check-format clean

test: test-python test-native

test-python:
	$(PYTHON) -m unittest discover -v

test-native: $(NATIVE_TESTS)
	@for test in $(NATIVE_TESTS); do echo "Running $$test"; "$$test" || exit $$?; done

build:
	mkdir -p $@

build/test-interaction: tests/atom_interaction.cpp atom/interaction.hpp | build
	$(CXX) -std=c++26 $(CXXFLAGS) $< -o $@

build/test-lava: tests/atom_lava.cpp atom/lava.hpp | build
	$(CXX) -std=c++26 $(CXXFLAGS) $< -o $@

build/test-state: tests/atom_state.cpp atom/state.hpp | build
	$(CXX) -std=c++26 $(CXXFLAGS) $< $$(pkg-config --cflags --libs json-c) -o $@

preview: build/atom-preview

renderer-bspwm: build/atom-bspwm-renderer

build/atom-bspwm-renderer: backends/bspwm/renderer.cpp | build
	$(CXX) -std=c++20 $(CXXFLAGS) $(BSPWM_CFLAGS) $< -o $@ $(BSPWM_LIBS)

build/atom-preview: atom/preview.cpp atom/compositor-shader.hpp atom/lava.hpp atom/interaction.hpp | build
	$(CXX) -std=c++26 $(CXXFLAGS) $< -lEGL -lGLESv2 -o $@

format:
	$(PYTHON) -m black atom_runtime tests bin/atom
	clang-format -i $(CPP_SOURCES)
	$(QMLFORMAT) -i $(QML_SOURCES)

check-format:
	$(PYTHON) -m black --check atom_runtime tests bin/atom
	clang-format --dry-run --Werror $(CPP_SOURCES)
	@for file in $(QML_SOURCES); do $(QMLFORMAT) "$$file" | diff -u "$$file" - || exit $$?; done

clean:
	rm -rf build
