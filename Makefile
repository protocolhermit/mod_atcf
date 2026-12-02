PKG_CONFIG_PATH := /usr/local/freeswitch/lib/pkgconfig
PKGCONF := PKG_CONFIG_PATH=$(PKG_CONFIG_PATH) pkg-config
FS_CFLAGS := $(shell $(PKGCONF) --cflags freeswitch)
MODDIR := $(shell $(PKGCONF) --variable=modulesdir freeswitch)
CFLAGS += -fPIC -g -O2 -Wall $(FS_CFLAGS)
LDLIBS := -lhiredis -lpthread
LIBTOOL := libtool --quiet --tag=CC
SRCS := $(wildcard src/*.c)
HDRS := $(wildcard src/*.h)
OBJS := $(SRCS:.c=.lo)

mod_atcf.la: $(OBJS)
	$(LIBTOOL) --mode=link $(CC) $(CFLAGS) -o $@ $(OBJS) $(LDLIBS) -rpath $(MODDIR) -module -avoid-version -shared

src/%.lo: src/%.c $(HDRS)
	$(LIBTOOL) --mode=compile $(CC) $(CFLAGS) -c $< -o $@

install: mod_atcf.la
	$(LIBTOOL) --mode=install install -c mod_atcf.la $(MODDIR)/

clean:
	$(LIBTOOL) --mode=clean rm -f mod_atcf.la $(OBJS)
	rm -f tests/unit/test_atcf_util tests/unit/test_atcf_slots

test-unit: tests/unit/test_atcf_util tests/unit/test_atcf_slots
	./tests/unit/test_atcf_util
	./tests/unit/test_atcf_slots

tests/unit/test_atcf_slots: tests/unit/test_atcf_slots.c src/mm_atcf_slots.h
	$(CC) -g -O2 -Wall -o $@ tests/unit/test_atcf_slots.c

tests/unit/test_atcf_util: tests/unit/test_atcf_util.c src/mm_atcf_util.c src/mm_atcf_util.h
	$(CC) -g -O2 -Wall -o $@ tests/unit/test_atcf_util.c src/mm_atcf_util.c

.PHONY: install clean test-unit
