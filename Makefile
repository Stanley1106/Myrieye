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
LIBS := -lpthread -lrt -lssl -lcrypto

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

CLANG_FORMAT ?= clang-format-14
FMT_SRC := $(wildcard include/myrieye/*.h lib/*.c server/*.[ch] agent/*.[ch] console/*.[ch] \
	tests/*.[ch])

PREFIX ?= /usr/local
UNIT_DIR := $(PREFIX)/lib/systemd/system

.PHONY: all test integration install uninstall format format-check clang-format-version clean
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

integration: all $(BUILD)/tests/mkframe $(BUILD)/tests/upload_peer
	BUILD=$(BUILD) tests/integration.sh $(CASES)

# Other clang-format versions format differently, so only 14 is accepted.
clang-format-version:
	@$(CLANG_FORMAT) --version 2>/dev/null | grep -q 'version 14\.' || { \
		echo "error: need clang-format 14 as '$(CLANG_FORMAT)' (sudo apt install clang-format-14)" >&2; \
		exit 1; }

format: clang-format-version
	$(CLANG_FORMAT) -i $(FMT_SRC)

format-check: clang-format-version
	$(CLANG_FORMAT) --dry-run --Werror $(FMT_SRC)

install: all
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/lib $(DESTDIR)$(UNIT_DIR) \
		$(DESTDIR)/etc/myrieye
	install -m 0755 $(BINS) $(DESTDIR)$(PREFIX)/bin/
	install -m 0755 $(LIB_SO) $(DESTDIR)$(PREFIX)/lib/
	sed 's|/usr/local/bin/|$(PREFIX)/bin/|' packaging/myrieye-agent.service \
		>$(DESTDIR)$(UNIT_DIR)/myrieye-agent.service
	chmod 0644 $(DESTDIR)$(UNIT_DIR)/myrieye-agent.service
	install -m 0600 packaging/agent.env.example $(DESTDIR)/etc/myrieye/agent.env.example

uninstall:
	rm -f $(addprefix $(DESTDIR)$(PREFIX)/bin/,$(notdir $(BINS)))
	rm -f $(DESTDIR)$(PREFIX)/lib/libmyrieye.so $(DESTDIR)$(UNIT_DIR)/myrieye-agent.service
	rm -f $(DESTDIR)/etc/myrieye/agent.env.example

clean:
	rm -rf build

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)

.PHONY: security-test
security-test: all $(BUILD)/tests/mkframe
	BUILD=$(BUILD) python3 tests/security.py
