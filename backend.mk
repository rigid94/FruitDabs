# FruitDabs backend.
#
#   make test        build and run every PC test (gcc, ASan + UBSan, warnings are errors)
#   make ps5-check   compile everything the PS5 build needs with the SDK's compiler
#   make tsan        the threaded session test again, under the thread sanitizer
#   make clean
#
# To add code: append to the lists below. Nothing else needs to change.

# ---- what the console runs (the PS5 build compiles all of these) -------------
BT_SRC := \
	bt/bt_core.c \
	bt/bt_gap.c \
	bt/bt_att.c \
	bt/bt_smp.c \
	bt/bt_crypto.c \
	bt/bt_usb.c

PUFFCO_SRC := \
	puffco/sha256.c \
	puffco/peak_values.c \
	puffco/peak_mood.c \
	puffco/peak_lorax.c \
	puffco/peak_device.c \
	puffco/peak_light.c \
	puffco/peak_bright.c \
	puffco/peak_store.c \
	puffco/peak_link.c \
	puffco/peak_session.c

# compiled for the console only (FreeBSD headers)
PS5_ONLY_SRC := \
	bt/bt_usb_ps5.c \
	puffco/peak_console.c

# ---- PC only: the simulator and the tests --------------------------------------
SIM_SRC := \
	sim/sim_core.c \
	sim/sim_periph.c \
	sim/sim_peak.c

# one program per entry: tests/<name>.c, linked with everything above
TESTS := \
	test_crypto \
	test_usb \
	test_stack \
	test_faults \
	test_peak_data \
	test_lorax \
	test_link \
	test_session \
	test_pages

INCLUDES := -Ibt -Ipuffco -Isim -Itests

# ---- PC ----------------------------------------------------------------------------
HOSTCC ?= gcc
HOST_CFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror \
	-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
	$(INCLUDES)
HOST_LDFLAGS := -fsanitize=address,undefined -lpthread -lm
# a test that stops making progress is cut off here, as the last resort
TEST_TIMEOUT ?= 600

PC_DIR := build/pc
PC_LIB_OBJ := $(patsubst %.c,$(PC_DIR)/%.o,$(BT_SRC) $(PUFFCO_SRC) $(SIM_SRC))
PC_TEST_BIN := $(addprefix $(PC_DIR)/,$(TESTS))

# ---- PS5 ---------------------------------------------------------------------------
PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
PS5_CC := $(PS5_PAYLOAD_SDK)/bin/prospero-clang
PS5_CFLAGS := -std=gnu11 -O2 -Wall -Wextra -Werror -Ibt -Ipuffco
PS5_DIR := build/ps5
PS5_OBJ := $(patsubst %.c,$(PS5_DIR)/%.o,$(BT_SRC) $(PUFFCO_SRC) $(PS5_ONLY_SRC))

.PHONY: all test tsan ps5-check clean
all: test ps5-check

test: $(PC_TEST_BIN)
	@set -e; for t in $(PC_TEST_BIN); do \
		echo "== $$t"; \
		timeout $(TEST_TIMEOUT) $$t || { echo "FAILED: $$t"; exit 1; }; \
	done; \
	echo "ALL TESTS PASSED ($(words $(TESTS)) test programs)"

$(PC_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOST_CFLAGS) -MMD -MP -c $< -o $@

$(PC_DIR)/%: $(PC_DIR)/tests/%.o $(PC_LIB_OBJ)
	$(HOSTCC) $^ $(HOST_LDFLAGS) -o $@

# ASLR off (setarch -R): some kernels place things where this gcc's thread
# sanitizer does not expect them
TSAN_DIR := build/tsan
# -fno-builtin: a memcpy that gcc expands in place is invisible to the thread
# sanitizer, and the snapshot is copied with memcpy. The distribution's fortified
# headers bring the builtin back, so they are off here as well
TSAN_CFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=thread -fno-builtin \
	-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 $(INCLUDES)
TSAN_OBJ := $(patsubst %.c,$(TSAN_DIR)/%.o,$(BT_SRC) $(PUFFCO_SRC) $(SIM_SRC) tests/test_session.c)

tsan: $(TSAN_DIR)/test_session
	TSAN_OPTIONS=halt_on_error=1 timeout $(TEST_TIMEOUT) setarch -R $<
	@echo "THREAD CHECK PASSED"

$(TSAN_DIR)/test_session: $(TSAN_OBJ)
	$(HOSTCC) $^ -fsanitize=thread -lpthread -lm -o $@

$(TSAN_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(TSAN_CFLAGS) -MMD -MP -c $< -o $@

ps5-check: $(PS5_OBJ)
	@echo "PS5 CHECK PASSED ($(words $(PS5_OBJ)) objects, no warnings)"

$(PS5_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(PS5_CC) $(PS5_CFLAGS) -MMD -MP -c $< -o $@

clean:
	rm -rf build

.SECONDARY:
-include $(shell [ -d build ] && find build -name '*.d')
