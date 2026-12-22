# libNavajo 2.3.0-alpha.1 · HTTP/3 on localhost

This is a development build. VERSION is numeric (2.3.0), while the server banner and Doxygen identify the alpha. Do not publish the numeric Debian or RPM packages as stable releases.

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

Enabling this mode binds **both TCP and UDP to 127.0.0.1**. The client must use that IP. No Alt-Svc header is sent. For direct tests use curl --http3-only with a trusted certificate or --cacert and a certificate valid for 127.0.0.1. TCP still handles HTTP/1.1 and optional HTTP/2. If the UDP listener fails after startup the failure is logged and TCP can remain available. isHttp3Supported() indicates build capability only.

## Scope of this alpha

* One nonblocking UDP worker handles at most eight peers. A slow repository callback delays other QUIC requests. No performance claim is made.
* Each connection retains at most 16 request streams over its lifetime and closes after 15 seconds of inactivity. Reconnect for additional requests. Responses remain allocated until teardown, up to 16 MiB per peer. Request bodies are buffered up to 8 MiB aggregate per peer and the application's per-request cap. Metadata and transport overhead are additional.
* OpenSSL handles QUIC and TLS. nghttp3 handles HTTP/3 framing and QPACK. The shared HTTP adapter reuses repository dispatch. There is no raw TCP socket for an HTTP/3 request. The peer metadata represents localhost, not a verified per-client identity.
* No external bind, automatic browser discovery, client certificates, Bearer policy, device binding, IP allow list, WebSocket upgrade over QUIC, trailers or extended CONNECT. Unsupported policy configurations are rejected before startup. A stream error can retire the entire peer.
* The next milestones are explicit connection retirement, per-stream cleanup and cancellation, independently verified peer metadata and policy handling, browser interop and production load testing.
