# SPDX-License-Identifier: GPL-3.0-or-later
PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
VERSION ?= 1.0.0
CC5 := $(PS5_PAYLOAD_SDK)/bin/prospero-clang
SQLITE := -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_WAL -w
FLAGS := -O2 -Wall -Wextra -std=gnu11 -Isrc -DVERSION=\"$(VERSION)\" -DPAGE=\"$(CURDIR)/src/page.html\"

gta6-save-names.elf: src/main.c src/page.html build/sqlite3-ps5.o
	$(CC5) $(FLAGS) -D_BSD_SOURCE -o $@ src/main.c build/sqlite3-ps5.o -lkernel_sys -lSceSystemService -lSceUserService
build/sqlite3-ps5.o: src/sqlite3.c
	mkdir -p build; $(CC5) -O2 -std=gnu11 -D_BSD_SOURCE $(SQLITE) -c -o $@ $<

test: build/test-server
build/test-server: src/main.c src/page.html build/sqlite3-pc.o
	gcc $(FLAGS) -D_GNU_SOURCE -DTEST -g -fsanitize=address,undefined -o $@ src/main.c build/sqlite3-pc.o -lpthread -lm
build/sqlite3-pc.o: src/sqlite3.c
	mkdir -p build; clang -O1 -std=gnu11 -D_GNU_SOURCE $(SQLITE) -c -o $@ $<
.PHONY: test
