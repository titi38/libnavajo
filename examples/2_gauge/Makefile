##############################
# EXAMPLE 2                  #
# created by T.DESCOMBES     #
#                    2015    #
##############################

# Shared settings (OpenSSL and zlib detected by pkg-config).
include ../Makefile.common

EXAMPLE_OBJS := example.o

$(EXAMPLE_NAME): $(EXAMPLE_OBJS) | check-deps
	$(CXX) $(LDFLAGS) -o $@ $(EXAMPLE_OBJS) $(NAVAJO_LINK) $(NAVAJO_LIBS) $(NAVAJO_EXTRA_LIBS) $(LDLIBS) -pthread

clean:
	rm -f $(EXAMPLE_NAME) $(EXAMPLE_OBJS)

