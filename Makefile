CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
PREFIX ?= $(HOME)/.local
BUILD_DIR := build
BIN := $(BUILD_DIR)/daqn
SRCS := $(wildcard src/*.cpp)
OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(SRCS))

.PHONY: all clean install test examples

all: $(BIN)

$(BIN): $(OBJS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJS)

$(BUILD_DIR)/%.o: src/%.cpp src/daqn.hpp
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c -o $@ $<

install: $(BIN)
	@mkdir -p $(PREFIX)/bin $(PREFIX)/share/daqn/std
	cp $(BIN) $(PREFIX)/bin/daqn
	cp std/*.dqn $(PREFIX)/share/daqn/std/
	@echo "installed daqn to $(PREFIX)/bin/daqn"

test: $(BIN)
	bash tests/run.sh

examples: $(BIN)
	@mkdir -p $(BUILD_DIR)/examples
	@for f in examples/*.dqn; do \
		name=$$(basename $$f .dqn); \
		if [ "$$name" = "c_calls_daqn" ]; then continue; fi; \
		if [ "$$name" = "c_interop" ]; then \
			$(BIN) build $$f examples/c_math.c -o $(BUILD_DIR)/examples/$$name || exit 1; \
		elif [ "$$name" = "boot_sector" ]; then \
			$(BIN) build $$f --freestanding --format bin --base 0x7c00 -o $(BUILD_DIR)/examples/$$name.bin || exit 1; \
		elif [ "$$name" = "multiboot_kernel" ]; then \
			$(BIN) build $$f --freestanding --multiboot1 --base 0x100000 -o $(BUILD_DIR)/examples/$$name.elf || exit 1; \
		else \
			$(BIN) build $$f -o $(BUILD_DIR)/examples/$$name || exit 1; \
		fi; \
	done
	@$(BIN) build examples/c_calls_daqn.dqn examples/c_calls_daqn.c -o $(BUILD_DIR)/examples/c_calls_daqn

clean:
	rm -rf $(BUILD_DIR)
