# shuttle - concurrent TCP file server, client, network probe, load generator
# and a read-only UNIX v6 file system library.
#
#   make            build every program whose sources are present, plus unit tests
#   make test       unit tests + integration tests
#   make asan       the full test suite under AddressSanitizer + UBSan
#   make tsan       the concurrency tests under ThreadSanitizer
#   make bench      loopback benchmark (thread pool vs thread-per-client)
#   make clean
#
# Components are discovered from the tree: a program is built only when its
# main.c exists and unit tests are found by glob, so partial trees still build.

CC      ?= cc
AR      ?= ar
BUILD   ?= build
OPT     ?= -O2
SAN     ?=

CFLAGS   := -std=c11 -Wall -Wextra -Wpedantic -Werror $(OPT) $(SAN)
CPPFLAGS := -Isrc -D_POSIX_C_SOURCE=200809L
DEPFLAGS := -MMD -MP
LDFLAGS  := $(SAN)
LDLIBS   := -lpthread -lm

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
CPPFLAGS += -D_DARWIN_C_SOURCE
else
CPPFLAGS += -D_GNU_SOURCE
endif

OBJDIR := $(BUILD)/obj

# Everything except the program entry points goes into one static library;
# programs and tests link against it and pull only what they need.
LIB_SRCS := $(filter-out %/main.c,$(wildcard src/*.c src/*/*.c))
LIB_OBJS := $(LIB_SRCS:%.c=$(OBJDIR)/%.o)
LIB      := $(if $(LIB_OBJS),$(BUILD)/libshuttle.a)

BINS :=
ifneq ($(wildcard src/server/main.c),)
BINS += $(BUILD)/shuttled
endif
ifneq ($(wildcard src/client/main.c),)
BINS += $(BUILD)/shuttle
endif
ifneq ($(wildcard src/probe/main.c),)
BINS += $(BUILD)/shuttle-probe
endif
ifneq ($(wildcard src/load/main.c),)
BINS += $(BUILD)/shuttle-load
endif
ifneq ($(wildcard tools/v6dump/main.c),)
BINS += $(BUILD)/v6dump
endif

TEST_SRCS := $(wildcard tests/unit/test_*.c)
TEST_BINS := $(TEST_SRCS:tests/unit/%.c=$(BUILD)/tests/%)

MAIN_OBJS := $(patsubst %.c,$(OBJDIR)/%.o,$(wildcard src/*/main.c tools/*/main.c))
TEST_OBJS := $(TEST_SRCS:%.c=$(OBJDIR)/%.o)
DEPS      := $(LIB_OBJS:.o=.d) $(MAIN_OBJS:.o=.d) $(TEST_OBJS:.o=.d)

# Tests run under ThreadSanitizer (matched against test file names).
TSAN_TESTS := bqueue pool locktable net concurrent shutdown load v6

SAN_ASAN := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
SAN_TSAN := -fsanitize=thread

.PHONY: all test asan tsan bench clean

# Keep test and program objects (make would delete them as intermediates).
.SECONDARY:

all: $(BINS) $(TEST_BINS)

$(OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(BUILD)/libshuttle.a: $(LIB_OBJS)
	@rm -f $@
	$(AR) rcs $@ $^

$(BUILD)/shuttled: $(OBJDIR)/src/server/main.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/shuttle: $(OBJDIR)/src/client/main.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/shuttle-probe: $(OBJDIR)/src/probe/main.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/shuttle-load: $(OBJDIR)/src/load/main.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/v6dump: $(OBJDIR)/tools/v6dump/main.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/tests/%: $(OBJDIR)/tests/unit/%.o $(LIB)
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

test: all
	@if [ -f tests/run.sh ]; then \
		BUILD="$(BUILD)" TEST_FILTER="$(TEST_FILTER)" sh tests/run.sh; \
	else \
		echo "no tests yet"; \
	fi

asan:
	@$(MAKE) --no-print-directory BUILD=build/asan OPT="-O1 -g" SAN="$(SAN_ASAN)" test

tsan:
	@$(MAKE) --no-print-directory BUILD=build/tsan OPT="-O1 -g" SAN="$(SAN_TSAN)" \
		TEST_FILTER="$(TSAN_TESTS)" test

bench: all
	@if [ -f bench/run.sh ]; then \
		bash bench/run.sh "$(BUILD)"; \
	else \
		echo "no benchmark yet"; \
	fi

clean:
	rm -rf build bench/out

-include $(DEPS)
