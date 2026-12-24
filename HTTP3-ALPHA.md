# libNavajo 2.3.0-alpha.1 · HTTP/3 on localhost

![HTTP/3 over QUIC](img/http3.svg)

This is a development build. VERSION is numeric (2.3.0), while the server banner and Doxygen identify the alpha. Do not publish the numeric Debian or RPM packages as stable releases.

## See the same route over three protocols

[Example 7](https://github.com/titi38/libnavajo/tree/master/examples/7_http3)
serves a page, a JSON request counter and a binary echo endpoint.
The same C++ handlers process requests on TCP and UDP. The demo can advertise
HTTP/3 on its index page with `./example 8443 --advertise`.

From the repository root, with CMake 3.13+, a C++11 compiler, Make, pkg-config,
zlib, OpenSSL 3.5+ with QUIC server support, nghttp3 1.8+ and nghttp2 1.41+:

```sh
cmake -S . -B build-23 -DLIBNAVAJO_HTTP3=ON -DLIBNAVAJO_HTTP2=ON
cmake --build build-23 --parallel
cd examples/7_http3
make
./example 8443 --advertise
```

Open a second terminal in `examples/7_http3`. Use a curl build with both
`HTTP3` and `HTTP2` in the output of `curl -V`.

```sh
for protocol in --http1.1 --http2 --http3-only
do
  curl -q --noproxy '*' "$protocol" --cacert .tls/cert.pem -fsS \
    -w '  HTTP/%{http_version} %{http_code}\n' https://127.0.0.1:8443/api/info
done
```

With a fresh server and no other requests, the result looks like this:

```text
{"http3":true,"http2":true,"request":1}  HTTP/1.1 200
{"http3":true,"http2":true,"request":2}  HTTP/2 200
{"http3":true,"http2":true,"request":3}  HTTP/3 200
```

The suffix shows the negotiated protocol. The JSON flags describe the build.
`--http3-only` prevents a silent fallback to TCP. The browser demo at
`https://127.0.0.1:8443/` can also show the protocol used by each fetch.
Browsers may stay on HTTP/2 with a self-signed certificate.

## Build and test

Use OpenSSL 3.5 or later with native QUIC server support, nghttp3 >= 1.8, zlib and pkg-config. HTTP/2 additionally uses nghttp2. Both switches default to OFF. Recompile clients against the matching headers and library.

```sh
pkg-config --modversion openssl libnghttp3 libnghttp2
curl -V
cmake -S . -B build-23 -DLIBNAVAJO_HTTP3=ON -DLIBNAVAJO_HTTP2=ON
cmake --build build-23 -j
python3 tests/test_http3_loopback.py build-23
python3 tests/test_http2_loopback.py build-23
python3 tests/test_multipart_loopback.py build-23
bash tests/run-server-shutdown.sh build-23
cmake --build build-23 --target doc 2>&1 | tee build-23/doxygen.log
```

The HTTP/3 test requires curl with HTTP3, g++, Python 3 and the openssl command. It generates a temporary certificate, verifies it explicitly and starts a server on a free local port. For HTTP/3 builds without HTTP/2, add --without-h2 to the HTTP/3 test and omit the HTTP/2 test. The tests do not require a public hostname.

## Application setup

Configure a dedicated test instance before starting it. The PEM contains a certificate chain and its unencrypted private key.

```cpp
WebServer server;
server.setServerPort(8443);
server.setUseSSL(true, "server.pem");
if (WebServer::isHttp2Supported()) server.setHttp2Enabled();
server.setHttp3LoopbackEnabled();
// Register your repositories here and keep them alive through stopService().
server.startService();
// ... application work ...
server.stopService();
```

Enabling this mode binds **both TCP and UDP to 127.0.0.1**. The client must use that IP. The library leaves Alt-Svc advertisement to the application. For direct tests use curl --http3-only with a trusted certificate or --cacert and a certificate valid for 127.0.0.1. TCP still handles HTTP/1.1 and optional HTTP/2. If the UDP listener fails after startup the failure is logged and TCP can remain available. isHttp3Supported() indicates build capability only.

## Scope of this alpha

* One nonblocking UDP worker handles at most eight peers. A slow repository callback delays other QUIC requests. No performance claim is made.
* Each connection retains at most 16 request streams over its lifetime and closes after 15 seconds of inactivity. Reconnect for additional requests. Responses remain allocated until teardown, up to 16 MiB per peer. Request bodies are buffered up to 8 MiB aggregate per peer and the application's per-request cap. Metadata and transport overhead are additional.
* OpenSSL handles QUIC and TLS. nghttp3 handles HTTP/3 framing and QPACK. The shared HTTP adapter reuses repository dispatch. There is no raw TCP socket for an HTTP/3 request. The peer metadata represents localhost, not a verified per-client identity.
* No external bind, automatic browser discovery, client certificates, Bearer policy, device binding, IP allow list, WebSocket upgrade over QUIC, trailers or extended CONNECT. Unsupported policy configurations are rejected before startup. A stream error can retire the entire peer.
* The next milestones are explicit connection retirement, per-stream cleanup and cancellation, independently verified peer metadata and policy handling, browser interop and production load testing.

## If curl has no HTTP/3 support

Check the features printed by `curl -V`. A missing HTTP3 feature means the
client cannot start this test. With a QUIC-enabled OpenSSL CLI you can still
check the handshake while the example is running. From `examples/7_http3`:

```sh
openssl s_client -quic -connect 127.0.0.1:8443 -servername localhost \
  -alpn h3 -CAfile .tls/cert.pem -verify_return_error -verify_ip 127.0.0.1 </dev/null
```

Look for `Verification: OK`, `Protocol: QUICv1` and `ALPN protocol: h3`.
This verifies TLS and QUIC negotiation. To test the HTTP exchange, run
`make test` with an HTTP/3-capable curl. The test verifies a 256 KiB binary
round trip, status codes, the certificate and the Alt-Svc advertisement.
