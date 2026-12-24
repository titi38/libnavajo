NAVAJO_BUILD_DIR ?= ../../build-23
LIBDIR := $(abspath $(NAVAJO_BUILD_DIR)/lib)
PORT ?= 8446
CXX ?= g++
CXXFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter
JSON_CFLAGS ?= $(shell pkg-config --cflags jsoncpp)
JSON_LIBS ?= $(shell pkg-config --libs jsoncpp)
CPPFLAGS += -I../../include $(JSON_CFLAGS) $(shell pkg-config --cflags openssl zlib)
ifeq ($(shell uname -s),Linux)
CPPFLAGS += -DLINUX
endif
.PHONY: all keys run test clean check
.DELETE_ON_ERROR:
all: authorization-demo keys
check:
	@test -f "$(LIBDIR)/libnavajo.so" -o -f "$(LIBDIR)/libnavajo.dylib" || { echo "Check NAVAJO_BUILD_DIR=$(NAVAJO_BUILD_DIR)" >&2; exit 1; }
	@test -n "$(JSON_LIBS)" || { echo "Install libjsoncpp-dev" >&2; exit 1; }
authorization-demo: example.cc jwt_demo.hh | check
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++11 -pthread $< $(LDFLAGS) -L"$(LIBDIR)" -Wl,-rpath,"$(LIBDIR)" -lnavajo $(JSON_LIBS) $(shell pkg-config --libs openssl zlib) $(LDLIBS) -o $@
keys:
	@sh keys.sh
run: all
	./authorization-demo $(PORT)
test: all
	python3 test.py
clean:
	rm -f authorization-demo
