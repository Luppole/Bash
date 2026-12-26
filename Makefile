CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic

shell: main.c
	$(CC) $(CFLAGS) -o $@ $<

.PHONY: test clean
test: shell
	sh tests/run.sh ./shell

clean:
	rm -f shell
