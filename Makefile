# make            build/fruitdabs.elf (needs phoned running on the console)
# make release    build/install-fruitdabs.elf, the installer
# make send PS5=<console ip>
# make test       the PC tests (no console, no Puffco): the whole backend against sim/
# make ui-test   the pages' logic on the PC (tests/test_ui.c), and build/hero/sheet.png: the moving pictures' frames
# make art       icon.png and hero.png again, after a change to hero.c's device
# On Windows: sh wsl-build.sh <targets> in WSL (or build.ps1, in Docker).
# Needs FruitBasket's source for its SDK (see FRUITBASKET below).
APP := fruitdabs
# the backend: bt/ the Bluetooth host, puffco/ the Puffco's protocol and the thread that keeps the link (puffco/API.md)
BACKEND := $(addprefix bt/,bt_core.c bt_gap.c bt_att.c bt_smp.c bt_crypto.c bt_usb.c) \
           $(addprefix puffco/,sha256.c peak_values.c peak_mood.c peak_lorax.c peak_device.c peak_light.c peak_bright.c peak_store.c peak_link.c peak_session.c)
APP_SRCS := hero.c emoji.c $(BACKEND) bt/bt_usb_ps5.c puffco/peak_console.c
# Home (page 0) is a live page: its picture slot 0 (PIC_HERO) takes frames from app_tick, which runs 30 times a second
APP_CFLAGS := -Ibt -Ipuffco -I. -DPHONE_LIVE_PAGE=0 -DPHONE_TICK_S=0.033
# FruitBasket's source (its SDK builds the app): a clone next to this folder, or FRUITBASKET=/path/to/FruitBasket
FRUITBASKET ?= ../FruitBasket
ifeq ($(wildcard $(FRUITBASKET)/sdk/app.mk),)
$(error FruitBasket not found at $(FRUITBASKET): git clone --branch v0.3.7 https://github.com/hadobedo/FruitBasket next to this folder, or set FRUITBASKET=)
endif
export FRUITBASKET
# the PC tests (the SDK's own "make test" is for a single test.c: APP_TEST hands the target to the rules below)
APP_TEST := backend-test
include $(FRUITBASKET)/sdk/app.mk

# ---- the emoji's pictures (emoji.c), drawn at build time with the Noto Color Emoji font installed on this machine
# (Debian / Ubuntu: fonts-noto-color-emoji and unicode-data)
$(B)/emoji_data.h: tools/emoji.py
	@mkdir -p $(B)
	python3 tools/emoji.py $@
$(B)/$(APP).elf: $(B)/emoji_data.h emoji.h hero.h

# ---- PC tests of the backend: a simulated PS5 Bluetooth controller and Peak Pros (sim/). backend.mk has them
HB := $(B)/host
HOSTCC ?= cc
backend-test:
	@$(MAKE) --no-print-directory -s -f backend.mk test
.PHONY: backend-test

# ---- the pages on the PC: app.c against FruitBasket's desktop phone, with the test in the worker's place
UI_CFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -DFRUITDABS_TEST \
             -I$(RT) -I$(B) -I$(DESKTOP) $(APP_CFLAGS) -Itests
$(HB)/test_ui: tests/test_ui.c app.c hero.c hero.h emoji.c emoji.h $(B)/emoji_data.h $(BACKEND) $(wildcard bt/*.h puffco/*.h) $(LAYOUT_OUTPUTS)
	@mkdir -p $(HB)
	$(HOSTCC) $(UI_CFLAGS) -o $@ tests/test_ui.c $(DESKTOP)/phone.c hero.c emoji.c $(BACKEND) -lm -pthread
$(HB)/hero_preview: tests/hero_preview.c hero.c hero.h
	@mkdir -p $(HB)
	$(HOSTCC) -std=gnu11 -O2 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -DHERO_TOOLS -I. -o $@ tests/hero_preview.c hero.c -lm
ui-test: $(HB)/test_ui $(HB)/hero_preview
	@cd $(HB) && ./test_ui
	@mkdir -p $(B)/hero && rm -f $(B)/hero/hero_*.rgba && $(HB)/hero_preview $(B)/hero && python3 tools/hero_sheet.py $(B)/hero $(B)/hero/sheet.png
# icon.png and hero.png (Home's picture until its first frame), from hero.c's own drawing of the device
art: ui-test
	python3 tools/make_icon.py $(B)/hero icon.png hero.png
	@touch layout.py   # (the layout takes both in: make does not track them)
.PHONY: ui-test art
