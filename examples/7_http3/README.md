# 7 · HTTP/3 over QUIC — libNavajo 2.3.0-alpha.1

This local example shares one DynamicRepository between UDP (HTTP/3) and TCP
(HTTP/1.1 and optional HTTP/2). No external JavaScript, npm package, precompiler
or system-wide installation of libNavajo is needed.

## Build from the repository root

Use a C++11 compiler, make, pkg-config, OpenSSL >= 3.5 with QUIC server support,
zlib and libnghttp3 >= 1.8. For HTTP/2 also install libnghttp2. The integration
test needs Python 3 and curl with HTTP3 in its feature list.

```sh
cmake -S . -B build-23 -DLIBNAVAJO_HTTP3=ON -DLIBNAVAJO_HTTP2=ON
cmake --build build-23 -j
cd examples/7_http3
make
make test
./example
```

If you already built the library in another directory, pass its path to make,
for example `make test NAVAJO_BUILD_DIR=../../cmake-build`. The Makefile links
the shared library in the selected build's lib directory. Run the program from
this example directory. Stop it with Ctrl+C. Use `./example 9443` for another port.

## Test the negotiated protocol

In a second terminal, from examples/7_http3:

```sh
curl -V
curl --http3-only --cacert .tls/cert.pem -i https://127.0.0.1:8443/api/info
curl --http2 --cacert .tls/cert.pem -i https://127.0.0.1:8443/api/info
curl --http1.1 --cacert .tls/cert.pem -i https://127.0.0.1:8443/api/info
curl --http3-only --cacert .tls/cert.pem -H 'Content-Type: application/octet-stream' \
  --data-binary 'Bonjour libNavajo !' https://127.0.0.1:8443/api/echo
```

Read the HTTP status line. The JSON reports compiled capabilities and the
shared request counter. Only the client knows which transport it negotiated
in this example. POST /api/echo expects raw bytes, with a 1 MiB request cap.
Use application/octet-stream so the body is not interpreted as form data.

`make test` launches a separate process on a temporary local port, verifies
the certificate and protocol versions, checks Alt-Svc, compares a 256 KiB
binary echo, checks 405 and 404 responses and stops the server. If curl lacks HTTP/3, the test stops. You can still
[check the QUIC handshake with OpenSSL](../../HTTP3-ALPHA.md#if-curl-has-no-http3-support). It does not install certificates into any trust store.

## Browser demo

For optional discovery start `./example 8443 --advertise`, then open
https://127.0.0.1:8443/ and repeat GET or POST. Only this mode adds
`Alt-Svc: h3=":8443"; ma=30` to the index. It advertises the chosen port
even if UDP failed to bind. Check the console and run the direct curl check first.
The page reads nextHopProtocol for each fetch. A browser may keep TCP, especially
with the local self-signed certificate. The demo reports an unknown protocol
if timing information is unavailable. Use curl with --http3-only for a definitive test.

The test-only certificate expires after seven days. Run `make cert` to refresh it
near expiry. Keep .tls/server.pem private. Only .tls/cert.pem is public.
The example serves explicit routes, never the directory containing the key.
The alpha binds both transports to 127.0.0.1, with eight QUIC peers and at most
16 requests per QUIC connection. See ../../HTTP3-ALPHA.md for the other limits.
