# Copyright 2014 The ChromiumOS Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

include common.mk

USE_GETTY ?= 1
USE_UNIFONT ?= 0

ifeq ($(USE_GETTY),1)
CPPFLAGS += -DUSE_GETTY=1
endif

ifeq ($(USE_UNIFONT),1)
FONT = unifont.bdf
else
FONT = ter-u16n.bdf
endif

PC_DEPS = libdrm libtsm
PC_DEPS += libudev
TARGET ?= frecon

PC_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(PC_DEPS))
PC_LIBS := $(shell $(PKG_CONFIG) --libs $(PC_DEPS))

CPPFLAGS += -std=c99 -D_GNU_SOURCE=1
CFLAGS += -Wall -Wsign-compare -Wpointer-arith -Wcast-qual -Wcast-align

CPPFLAGS += $(PC_CFLAGS) -I$(OUT)
LDLIBS += $(PC_LIBS)

$(OUT)glyphs.h: $(SRC)/font_to_c.py $(SRC)/$(FONT)
	$(SRC)/font_to_c $(SRC)/$(FONT) $(OUT)glyphs.h

font.o.depends: $(OUT)glyphs.h

CC_BINARY($(TARGET)): $(C_OBJECTS)

all: CC_BINARY($(TARGET))

clean: CLEAN($(TARGET))

install: all
	mkdir -p $(DESTDIR)/sbin
	install -m 755 $(OUT)/$(TARGET) $(DESTDIR)/sbin
