# Build against the matching 2.3.0-alpha.1 tree, without an installed copy.
NAVAJO_BUILD_DIR ?= ../../build-23
LIBDIR := $(abspath $(NAVAJO_BUILD_DIR)/lib)
PORT ?= 8443
CXX ?= g++
CXXFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS += -I../../include $(shell pkg-config --cflags openssl zlib)
ifeq ($(shell uname -s),Linux)
CPPFLAGS += -DLINUX
endif
LIB := $(firstword $(wildcard $(LIBDIR)/libnavajo.so $(LIBDIR)/libnavajo.dylib))
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
.PHONY: all cert run test check clean
all: example cert

check:
	@test -n "$(LIB)" || { echo "Build libNavajo with HTTP/3 first. Check NAVAJO_BUILD_DIR=$(NAVAJO_BUILD_DIR)" >&2; exit 1; }
	@pkg-config --exists openssl zlib || { echo "Missing OpenSSL or zlib development files" >&2; exit 1; }

# Relink when switching build directories, even if the other library is older.
example: example.cc $(LIB) check
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++11 -pthread $< $(LDFLAGS) -L"$(LIBDIR)" -Wl,-rpath,"$(LIBDIR)" -lnavajo $(shell pkg-config --libs openssl zlib) $(LDLIBS) -o $@

cert:
	@sh certificate.sh

run: all
	./example $(PORT)

test: all
	python3 test.py

clean:
	rm -f example
