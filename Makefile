# eta-upnp: C11 library on pupnp. SPDX-License-Identifier: MIT
CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2
CFLAGS += -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE
UPNP_CFLAGS := $(shell pkg-config --cflags libupnp)
UPNP_LIBS := $(shell pkg-config --libs libupnp)
LIB := libeta_upnp.a
OBJ := src/eta_upnp.o

.PHONY: all test clean

all: $(LIB) tools/eta-upnp-play tools/eta-upnp-helper

$(LIB): $(OBJ)
	ar rcs $@ $(OBJ)

src/eta_upnp.o: src/eta_upnp.c include/eta_upnp.h
	$(CC) $(CFLAGS) $(UPNP_CFLAGS) -Iinclude -c src/eta_upnp.c -o $@

tools/eta-upnp-play: tools/play.c $(LIB)
	$(CC) $(CFLAGS) $(UPNP_CFLAGS) -Iinclude tools/play.c $(LIB) $(UPNP_LIBS) -o $@

tools/eta-upnp-helper: tools/helper.c $(LIB)
	$(CC) $(CFLAGS) $(UPNP_CFLAGS) -Iinclude tools/helper.c $(LIB) $(UPNP_LIBS) -o $@

tests/fixture: tests/fixture.c
	$(CC) $(CFLAGS) $(UPNP_CFLAGS) tests/fixture.c $(UPNP_LIBS) -o $@

tests/play_test: tests/play_test.c $(LIB)
	$(CC) $(CFLAGS) $(UPNP_CFLAGS) -Iinclude tests/play_test.c $(LIB) $(UPNP_LIBS) -o $@

test: tests/fixture tests/play_test tools/eta-upnp-play tools/eta-upnp-helper
	sh tests/run.sh
	sh tests/helper.sh oh eta-fixture-oh
	sh tests/helper.sh av eta-fixture-av

clean:
	rm -f $(OBJ) $(LIB) tools/eta-upnp-play tools/eta-upnp-helper tests/fixture tests/play_test
