PKG_CONFIG_PATH := /usr/local/freeswitch/lib/pkgconfig
PKGCONF := PKG_CONFIG_PATH=$(PKG_CONFIG_PATH) pkg-config
FS_CFLAGS := $(shell $(PKGCONF) --cflags freeswitch)
MODDIR := $(shell $(PKGCONF) --variable=modulesdir freeswitch)
CFLAGS += -fPIC -g -O2 -Wall $(FS_CFLAGS)
LDLIBS := -lhiredis -lpthread
SRCS := $(wildcard src/*.c)
HDRS := $(wildcard src/*.h)

mod_atcf.so: $(SRCS) $(HDRS)
	$(CC) -shared $(CFLAGS) -o $@ $(SRCS) $(LDLIBS)

install: mod_atcf.so
	cp mod_atcf.so $(MODDIR)/

clean:
	rm -f mod_atcf.so tests/unit/test_atcf_util

test-unit: tests/unit/test_atcf_util
	./tests/unit/test_atcf_util

tests/unit/test_atcf_util: tests/unit/test_atcf_util.c src/mm_atcf_util.c src/mm_atcf_util.h
	$(CC) -g -O2 -Wall -o $@ tests/unit/test_atcf_util.c src/mm_atcf_util.c

.PHONY: install clean test-unit
