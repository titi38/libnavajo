##############################
# EXAMPLE                    #
# created by T.DESCOMBES     #
#                    2015    #
##############################

# Shared settings (OpenSSL and zlib detected by pkg-config).
include ../Makefile.common

EXAMPLE_OBJS := PrecompiledRepository.o example.o

OUTPUTFILENAME := PrecompiledRepository.cc

# Do not leave an invalid generated file if the precompiler fails.
$(OUTPUTFILENAME): $(NAVAJO_PRECOMPILER_EXEC) $(shell find exampleRepository -type f)
	@echo Generate Cpp files from HTML repository
	@$(NAVAJO_PRECOMPILER_EXEC) exampleRepository > "$@.tmp" && mv "$@.tmp" "$@" || { rm -f "$@.tmp"; exit 1; }

PrecompiledRepository.o: $(OUTPUTFILENAME)

$(EXAMPLE_NAME): $(EXAMPLE_OBJS) | check-deps
	$(CXX) $(LDFLAGS) -o $@ $(EXAMPLE_OBJS) $(NAVAJO_LINK) $(NAVAJO_LIBS) $(NAVAJO_EXTRA_LIBS) $(LDLIBS) -pthread

clean:
	rm -f $(EXAMPLE_NAME) $(EXAMPLE_OBJS) $(OUTPUTFILENAME) $(OUTPUTFILENAME).tmp

