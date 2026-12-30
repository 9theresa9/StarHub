BUILD ?= build
CXX ?= c++
CMAKE ?= cmake
SANITIZE ?= OFF
WARN = -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion -Wformat=2

.PHONY: all configure tbox tbox-run service test tbox-test sanitize analyze test-vcan test-vcan-isolated check-layers
all: configure
	+@$(CMAKE) --build "$(BUILD)" --target gateway_link

configure:
	@$(CMAKE) -S . -B "$(BUILD)" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
		-DNCU_SANITIZE=$(SANITIZE) -DBUILD_TESTING=ON --log-level=WARNING >/dev/null

tbox: configure
	+@$(CMAKE) --build "$(BUILD)" --target tbox >/dev/null
tbox-run: tbox
	@"$(BUILD)/tbox"
service: tbox
	@NCU_BACKEND=service "$(BUILD)/tbox"
check-layers:
	python3 tests/architecture/check_layers.py
test tbox-test: configure
	+@$(CMAKE) --build "$(BUILD)"
	ctest --test-dir "$(BUILD)" --output-on-failure
test-vcan: all
	python3 tests/integration/test_vcan.py "$(BUILD)/gateway"
test-vcan-isolated: all
	tools/test-vcan.sh "$(BUILD)/gateway"
sanitize:
	+$(MAKE) BUILD="$(BUILD)/sanitize" SANITIZE=ON test
analyze: check-layers
	$(CXX) -std=c++20 -IProject $(WARN) $(CXXFLAGS) -fsyntax-only main.cpp $$(find Project -type f -name '*.cpp')
