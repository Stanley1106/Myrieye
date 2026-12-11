CC ?= gcc
WARN := -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow -Werror
ifeq ($(SAN),1)
BUILD := build/san
OPT := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer
else
BUILD := build
OPT := -O2 -g
endif
CFLAGS += $(WARN) $(OPT) -MMD -MP -fPIC -D_GNU_SOURCE -Iinclude
LDFLAGS += $(OPT)
LIBS := -lpthread -lrt

LIB_SRC := $(wildcard lib/*.c)
LIB_OBJ := $(LIB_SRC:%.c=$(BUILD)/%.o)
LIB_SO := $(BUILD)/lib/libmyrieye.so

# Binaries: built only once their main.c exists.
SERVER_SRC := $(wildcard server/*.c)
AGENT_SRC := $(wildcard agent/*.c)
CONSOLE_SRC := $(wildcard console/*.c)
SERVER_OBJ := $(SERVER_SRC:%.c=$(BUILD)/%.o)
AGENT_OBJ := $(AGENT_SRC:%.c=$(BUILD)/%.o)
CONSOLE_OBJ := $(CONSOLE_SRC:%.c=$(BUILD)/%.o)

BINS :=
ifneq ($(wildcard server/main.c),)
BINS += $(BUILD)/bin/myrieyed
endif
ifneq ($(wildcard agent/main.c),)
BINS += $(BUILD)/bin/myrieye-agent
endif
ifneq ($(wildcard console/main.c),)
BINS += $(BUILD)/bin/myrieye-ctl
endif

# Tests link libmyrieye plus every non-main.o object of the binaries.
TEST_SRC := $(wildcard tests/test_*.c)
TEST_BIN := $(TEST_SRC:tests/%.c=$(BUILD)/tests/%)
SHARED_OBJ := $(filter-out %/main.o,$(SERVER_OBJ) $(AGENT_OBJ) $(CONSOLE_OBJ))
ifdef T
RUN_BIN := $(BUILD)/tests/$(T)
else
RUN_BIN := $(TEST_BIN)
endif

RPATH := -Wl,-rpath,'$$ORIGIN/../lib'

.PHONY: all test integration clean
.SECONDARY:
all: $(LIB_SO) $(BINS)

$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(LIB_SO): $(LIB_OBJ)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -shared $^ $(LIBS) -o $@

$(BUILD)/bin/myrieyed: $(SERVER_OBJ) $(LIB_SO)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $(SERVER_OBJ) -L$(BUILD)/lib -lmyrieye $(LIBS) $(RPATH) -o $@

$(BUILD)/bin/myrieye-agent: $(AGENT_OBJ) $(LIB_SO)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $(AGENT_OBJ) -L$(BUILD)/lib -lmyrieye $(LIBS) $(RPATH) -o $@

$(BUILD)/bin/myrieye-ctl: $(CONSOLE_OBJ) $(LIB_SO)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $(CONSOLE_OBJ) -L$(BUILD)/lib -lmyrieye $(LIBS) $(RPATH) -o $@

$(BUILD)/tests/%: $(BUILD)/tests/%.o $(SHARED_OBJ) $(LIB_SO)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $< $(SHARED_OBJ) -L$(BUILD)/lib -lmyrieye $(LIBS) $(RPATH) -o $@

$(BUILD)/tests/%.o: tests/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Itests -c $< -o $@

test: $(RUN_BIN)
	@set -e; for t in $(RUN_BIN); do echo "== $$t"; $$t || exit 1; done

integration: all $(BUILD)/tests/mkframe
	BUILD=$(BUILD) tests/integration.sh $(CASES)

clean:
	rm -rf build

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
