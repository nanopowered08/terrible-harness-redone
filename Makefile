CC      := clang
PKG_CFLAGS := $(shell pkg-config --cflags libcurl 2>/dev/null)
PKG_LIBS   := $(shell pkg-config --libs libcurl 2>/dev/null)
ifeq ($(strip $(PKG_LIBS)),)
PKG_LIBS   := -lcurl
endif

WARN_FLAGS := -Wall -Wextra -Werror=implicit-function-declaration -Wshadow -Wformat=2 -Wpedantic
SAN_FLAGS  := -fsanitize=address,undefined -fno-omit-frame-pointer
BASE_CFLAGS := -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude $(PKG_CFLAGS) $(WARN_FLAGS)

CFLAGS  ?= $(BASE_CFLAGS) -O1 -g $(SAN_FLAGS)
LDFLAGS ?= $(SAN_FLAGS)
LDLIBS  := $(PKG_LIBS)

CORE_SRCS := \
	src/strbuf.c \
	src/json.c \
	src/config.c \
	src/reasoning.c \
	src/attachments.c \
	src/http_sse.c \
	src/tools.c \
	src/openai.c \
	src/repl.c

CORE_OBJS := $(patsubst src/%.c,build/%.o,$(CORE_SRCS))
MAIN_OBJ  := build/main.o
TEST_OBJ  := build/test_main.o

TARGET    := askgpt
TEST_BIN  := build/test_askgpt

.PHONY: all release test clean

all: $(TARGET)

$(TARGET): $(CORE_OBJS) $(MAIN_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

release:
	$(MAKE) clean
	$(MAKE) CFLAGS="$(BASE_CFLAGS) -O2" LDFLAGS=""

build/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

build/test_main.o: tests/test_main.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(TEST_BIN): $(CORE_OBJS) $(TEST_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

test: $(TEST_BIN)
	./$(TEST_BIN)

MUSL_DEPS ?= $(HOME)/musl-deps

STATIC_CFLAGS := -std=c11 -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 \
                 -D_DEFAULT_SOURCE -Iinclude -I$(MUSL_DEPS)/include \
                 -DCURL_STATICLIB -DASKGPT_STATIC_DNS \
                 -Os -ffunction-sections -fdata-sections
STATIC_LDFLAGS := -static -s -Wl,--gc-sections
STATIC_LIBS := -L$(MUSL_DEPS)/lib -lcurl -lcares -lssl -lcrypto -lz

static:
	MUSL_DEPS=$(MUSL_DEPS) ./scripts/static-deps.sh
	$(MAKE) clean
	$(MAKE) CC="$$(cat $(MUSL_DEPS)/cc.txt)" \
	        CFLAGS="$(STATIC_CFLAGS)" \
	        LDFLAGS="$(STATIC_LDFLAGS)" \
	        LDLIBS="$(STATIC_LIBS)"

clean:
	rm -rf build $(TARGET)
