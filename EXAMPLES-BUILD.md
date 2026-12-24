# Build the libNavajo examples

Use the same build directory for the library and the examples. From the
repository root, build the shared library and precompiler first:

```sh
cmake -S . -B build-23
cmake --build build-23 --parallel
make -C examples/1_basic NAVAJO_BUILD_DIR=../../build-23
(cd examples/1_basic && ./example)
```

Open `http://localhost:8080/`. Run one demo at a time when using the default ports.
For a different build, pass an absolute path in `NAVAJO_BUILD_DIR`.
Examples 1–5 use pkg-config and the shared Makefile settings. Set
`NAVAJO_PRECOMPILER_EXEC` to override the precompiler location.

| Example | What to try |
| --- | --- |
| 1 · Basic | Serve static and dynamic pages in one process |
| 2 · Gauge | Update a gauge from C++ |
| 3 · WebSocket | Exchange messages over a persistent connection |
| 4 · Chat | Connect two browsers to the same chat |
| 5 · Multipart | Upload a file and inspect the resulting file list |
| 6 · Authorization | Compare 401, 403 and 200 with locally issued JWTs |
| 7 · HTTP/3 | Compare TCP and QUIC on the same HTTPS port |

[Example 6](https://github.com/titi38/libnavajo/tree/master/examples/6_authorization)
uses JsonCpp and OpenSSL. Install the Python requirements in a virtual environment
for the test client. The signing key is for local demonstrations only.

[Example 7](https://github.com/titi38/libnavajo/tree/master/examples/7_http3)
requires a [QUIC-enabled build](HTTP3-ALPHA.md). Run `make -C examples/7_http3 test`
with an HTTP/3-capable curl. Both HTTPS examples generate their own test keys.
Never commit the generated credentials.
