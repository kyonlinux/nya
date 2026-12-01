CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=gnu11 -fPIC
BASE_PKG_CFLAGS := $(shell pkg-config --cflags libcurl libzstd liblzma zlib 2>/dev/null)
BASE_PKG_LIBS := $(shell pkg-config --libs libcurl libzstd liblzma zlib 2>/dev/null)
LUA_PKG_CFLAGS := $(shell pkg-config --cflags lua 2>/dev/null)
LUA_PKG_LIBS := $(shell pkg-config --libs lua 2>/dev/null)

# VARIANT=imp builds the normal imperative nya.
# VARIANT=dec builds the nixos-ish declarative nya with lua configs + migration.
VARIANT ?=
BIN ?= nya

ifeq ($(VARIANT),dec)
VARIANT_CFLAGS := -DNYA_DECLARATIVE=1
DEC_SRCS := $(wildcard src/dec/*.c)
PKG_CFLAGS := $(BASE_PKG_CFLAGS) $(LUA_PKG_CFLAGS)
PKG_LIBS := $(BASE_PKG_LIBS) $(LUA_PKG_LIBS)
else
VARIANT_CFLAGS :=
DEC_SRCS :=
PKG_CFLAGS := $(BASE_PKG_CFLAGS)
PKG_LIBS := $(BASE_PKG_LIBS)
endif

SRCS := $(wildcard src/*.c) $(wildcard src/imp/*.c) $(DEC_SRCS)
OBJDIR := build/$(if $(VARIANT),$(VARIANT),imp)
OBJS := $(patsubst src/%.c,$(OBJDIR)/%.o,$(SRCS))
VARIANT_BIN := $(OBJDIR)/$(notdir $(BIN))

all: $(BIN)

$(VARIANT_BIN): $(OBJS)
	$(CC) $(CFLAGS) $(VARIANT_CFLAGS) -o $@ $(OBJS) $(PKG_LIBS)

$(BIN): $(VARIANT_BIN)
	cp -f $< $@

$(OBJDIR)/%.o: src/%.c src/nya.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(VARIANT_CFLAGS) -Isrc $(PKG_CFLAGS) -c -o $@ $<

# explicitly build the declarative test binary without clobbering ./nya
nya-dec:
	$(MAKE) VARIANT=dec BIN=build/nya-dec

# convenience targets
dec:
	$(MAKE) VARIANT=dec BIN=nya

imp:
	$(MAKE) VARIANT=imp BIN=nya

install:
	@v="$(VARIANT)"; \
	if [ -z "$$v" ]; then \
		if [ -t 0 ] && [ -r /dev/tty ]; then \
			printf 'build [i]mperative or [d]eclarative nya? [i] ' >/dev/tty; \
			IFS= read -r v </dev/tty; \
		fi; \
	fi; \
	case "$$v" in d|dec|declarative) v=dec;; *) v=imp;; esac; \
	$(MAKE) VARIANT=$$v BIN=nya; \
	install -Dm755 nya $(DESTDIR)/usr/local/bin/nya

clean:
	rm -rf build nya

test: nya-dec
	NYA=./build/nya-dec sh tests/run.sh

.PHONY: all clean install test dec imp nya-dec $(BIN)
