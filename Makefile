BUILD := build
CFLAGS ?= -O2 -g
CXXFLAGS ?= -O2 -g
WARN := -Wall -Wextra

TRAY := $(BUILD)/quick-access-remap
HELPER := $(BUILD)/quick-access-remap-helper
QT_FLAGS = $(shell pkg-config --cflags Qt6Widgets)
QT_LIBS = $(shell pkg-config --libs Qt6Widgets)
BPF_LIBS = $(shell pkg-config --libs libbpf)

all: $(TRAY) $(HELPER)

$(BUILD):
	mkdir -p $@

$(BUILD)/qam.bpf.o: src/qam.bpf.c | $(BUILD)
	clang -O2 -g $(WARN) -Wno-unused-parameter -target bpf -mcpu=v3 -D__TARGET_ARCH_x86 -c $< -o $@

$(HELPER): src/helper.c $(BUILD)/qam.bpf.o
	$(CC) -std=gnu23 $(CFLAGS) $(WARN) --embed-dir=$(BUILD) $< -o $@ $(BPF_LIBS)

$(TRAY): src/tray.cpp | $(BUILD)
	$(CXX) -std=c++20 -fPIC $(CXXFLAGS) $(WARN) $(QT_FLAGS) $< -o $@ $(QT_LIBS)

# Asks where to install. Run without sudo.
install: all
	@./install.sh

uninstall:
	@./install.sh --uninstall

clean:
	rm -rf $(BUILD)

.PHONY: all install uninstall clean
