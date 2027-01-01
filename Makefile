CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -D_GNU_SOURCE

PREFIX ?= /usr/local

SOURCES = $(wildcard src/*.c)
OBJECTS = $(SOURCES:src/%.c=build/%.o)

shell: $(OBJECTS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

build/%.o: src/%.c $(wildcard src/*.h)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

.PHONY: test lint format install uninstall clean
test: shell
	sh tests/run.sh ./shell
	python3 tests/terminal.py ./shell

lint:
	clang-format --dry-run -Werror src/*.c src/*.h
	cppcheck --quiet --enable=warning,performance,portability --std=c11 $(CPPFLAGS) \
		--error-exitcode=1 src
	shellcheck --severity=warning tests/run.sh

format:
	clang-format -i src/*.c src/*.h

install: shell
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 shell $(DESTDIR)$(PREFIX)/bin/shell

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/shell

clean:
	rm -rf build shell
