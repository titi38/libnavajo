# Build the examples

Extract from the libNavajo source root. This replaces the six example Makefiles and adds their shared settings. Back up any local Makefile edits first.

Build libNavajo and navajoPrecompiler before compiling the examples. The default chooses cmake-build, build-http2 or the legacy in-source layout. You can override NAVAJO_BUILD_DIR or NAVAJO_PRECOMPILER_EXEC on the make command line.

```sh
cd examples/1_basic
make clean
make NAVAJO_BUILD_DIR=../../cmake-build
```

OpenSSL and zlib are found using pkg-config; example 6 also requires libjwt development files. The generated repository is installed only after successful precompilation.
