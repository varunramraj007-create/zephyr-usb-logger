# Linux side: the scopectl tool plus every host-runnable test (common/ + host/).
#
#   make            build scopectl (needs libusb-1.0 via pkg-config)
#   make test       build and run all tests with AddressSanitizer + UBSan
#   make tsan       run the threaded tests under ThreadSanitizer
#   make sim-demo   run scopectl against the simulated device (no hardware)
#   make clean

CC      ?= cc
COMMON  := ../common
BUILD   := build

WARN    := -Wall -Wextra -Werror -Wshadow -Wconversion -Wno-sign-conversion \
           -Wstrict-prototypes -Wmissing-prototypes -Wformat=2 -Wundef
CSTD    := -std=c11 -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L
INC     := -I$(COMMON) -Isrc
CFLAGS  ?= -O2 -g
CFLAGS  += $(CSTD) $(WARN) $(INC) -pthread
LDLIBS  += -pthread -lm

SAN     := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all
TSAN    := -fsanitize=thread -O1 -g

USB_CFLAGS := $(shell pkg-config --cflags libusb-1.0 2>/dev/null)
USB_LIBS   := $(shell pkg-config --libs libusb-1.0 2>/dev/null)

COMMON_SRC := $(COMMON)/scope_proto.c $(COMMON)/spsc_ring.c
CORE_SRC   := src/stats.c src/stream.c src/transport_sim.c src/writer.c src/scope_view.c src/cli.c
TOOL_SRC   := src/main.c src/session.c src/transport_usb.c

.PHONY: all test tsan sim-demo clean

all: $(BUILD)/scopectl

$(BUILD):
	mkdir -p $@

$(BUILD)/scopectl: $(COMMON_SRC) $(CORE_SRC) $(TOOL_SRC) $(wildcard src/*.h $(COMMON)/*.h) | $(BUILD)
	@if [ -z "$(USB_LIBS)" ]; then echo "libusb-1.0 not found by pkg-config (apt install libusb-1.0-0-dev)"; exit 1; fi
	$(CC) $(CFLAGS) $(USB_CFLAGS) -o $@ $(COMMON_SRC) $(CORE_SRC) $(TOOL_SRC) $(USB_LIBS) $(LDLIBS)

# ---- tests -----------------------------------------------------------------
TESTS := test_proto test_spsc_ring test_stats test_stream_sim test_writer test_scope_view test_cli

$(BUILD)/test_proto: $(COMMON)/tests/test_proto.c $(COMMON)/scope_proto.c | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -I$(COMMON)/tests -o $@ $^ $(LDLIBS)

$(BUILD)/test_spsc_ring: $(COMMON)/tests/test_spsc_ring.c $(COMMON)/spsc_ring.c | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -I$(COMMON)/tests -o $@ $^ $(LDLIBS)

$(BUILD)/test_%: tests/test_%.c $(COMMON_SRC) $(CORE_SRC) $(wildcard src/*.h $(COMMON)/*.h) | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -I$(COMMON)/tests -o $@ $< $(COMMON_SRC) $(CORE_SRC) $(LDLIBS)

test: $(addprefix $(BUILD)/,$(TESTS))
	@set -e; for t in $(TESTS); do echo "== $$t"; ./$(BUILD)/$$t; done

$(BUILD)/tsan_spsc_ring: $(COMMON)/tests/test_spsc_ring.c $(COMMON)/spsc_ring.c | $(BUILD)
	$(CC) $(CSTD) $(WARN) $(INC) -pthread $(TSAN) -I$(COMMON)/tests -o $@ $^ $(LDLIBS)

$(BUILD)/tsan_stream_sim: tests/test_stream_sim.c $(COMMON_SRC) $(CORE_SRC) | $(BUILD)
	$(CC) $(CSTD) $(WARN) $(INC) -pthread $(TSAN) -I$(COMMON)/tests -o $@ $< $(COMMON_SRC) $(CORE_SRC) $(LDLIBS)

# setarch -R turns off address randomisation for the run: kernels with high
# mmap entropy (Ubuntu 24.04, WSL2) otherwise make TSan abort at startup.
tsan: $(BUILD)/tsan_spsc_ring $(BUILD)/tsan_stream_sim
	@set -e; for t in tsan_spsc_ring tsan_stream_sim; do echo "== $$t"; setarch $$(uname -m) -R ./$(BUILD)/$$t; done

sim-demo: $(BUILD)/scopectl
	./$(BUILD)/scopectl --sim live --rate 20000 --seconds 5

clean:
	rm -rf $(BUILD)
