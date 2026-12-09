CC = cc
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic

../fuzzel-fit: fuzzel.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

.PHONY: clean
clean:
	rm -f ../fuzzel-fit
