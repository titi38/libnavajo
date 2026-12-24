##############################
# EXAMPLE 5                  #
# created by T.DESCOMBES     #
#                    2016    #
##############################

# Shared settings (OpenSSL and zlib detected by pkg-config).
include ../Makefile.common

EXAMPLE_OBJS := example.o

$(EXAMPLE_NAME): $(EXAMPLE_OBJS) | check-deps
	mkdir -p upload
	$(CXX) $(LDFLAGS) -o $@ $(EXAMPLE_OBJS) $(NAVAJO_LINK) $(NAVAJO_LIBS) $(NAVAJO_EXTRA_LIBS) $(LDLIBS) -pthread

clean:
	rm -f $(EXAMPLE_NAME) $(EXAMPLE_OBJS)

