# HTTP/2 with libNavajo 2.3.0-alpha.1

Enable HTTP/2 over TLS for existing repositories with nghttp2 1.41+ and OpenSSL 1.1.1+. The benchmark labels below refer to earlier HTTP/2 prototypes. For a side-by-side comparison with QUIC, see the [HTTP/3 guide](HTTP3-ALPHA.md).

## Build and activate

On Debian/Ubuntu install `libnghttp2-dev`, `pkg-config`, `libssl-dev`, `zlib1g-dev`, `cmake`, and a C++ compiler. A current, security-supported nghttp2 and OpenSSL build is recommended.

```sh
cmake -S . -B build-http2 -DLIBNAVAJO_HTTP2=ON
cmake --build build-http2 -j
python3 tests/test_http2_loopback.py build-http2
python3 tests/test_multipart_loopback.py build-http2
bash tests/run-server-shutdown.sh build-http2
```

HTTP/2 is a **double opt-in**. A build without `LIBNAVAJO_HTTP2=ON` does not require nghttp2. Build consumers using the new headers and matching library. For manual static linkage of the HTTP/2 build, include the nghttp2 dependency as well as existing dependencies.

Before `startService()`:

```cpp
server.setUseSSL(true, "server.pem");
if (WebServer::isHttp2Supported())
    server.setHttp2Enabled(true);
```

Without the runtime call, HTTPS retains HTTP/1.1. Enabling HTTP/2 on a library built without the dependency throws `std::logic_error`. An HTTP/2-enabled TLS context restricts TLS to 1.2+ and modern ECDHE AEAD TLS 1.2 ciphers. TLS 1.3 remains supported. ALPN negotiates `h2` or `http/1.1`; there is no cleartext `h2c` implementation.

The included test uses a short-lived generated certificate and loopback requests only. It checks HTTP/2 and HTTP/1.1 negotiation, fallback with the feature disabled, dynamic GET and POST, header case, cookies, HEAD, status codes, a response exceeding the default HTTP/2 flow-control window, compressed response, parallel requests and Basic authentication. Curl may open more than one connection depending on its scheduling/version; its reported new-connection count allows observing reuse.

## Architecture and deliberate constraints

- nghttp2 owns wire framing, stream state, HPACK, flow control, SETTINGS and resets. The existing worker owns the TLS connection and its nghttp2 session. No concurrent access to that session.
- To limit initial application changes, a validated request is adapted into one bounded in-memory exchange against the existing HTTP request implementation. The captured response is mapped to HTTP/2 headers and DATA without writing an HTTP/1 response onto the TLS socket. This is an interim architecture; a later revision should replace the conversion with a shared structured request/response dispatcher.
- Existing repositories, dynamic pages, parameters, cookies, request bodies, Basic authentication, gzip response handling and response status codes use the existing path. Header lookup becomes case-insensitive, the normal Date response field is corrected, and the Basic authentication cache restores the validated username on subsequent requests.
- Request/response handlers execute serially within one connection worker, although multiple HTTP/2 streams are supported and responses can be multiplexed by nghttp2. No claim is made that slow dynamic handlers execute concurrently or that HTTP/2 is faster in this initial implementation.
- Conservative limits for this alpha: 16 active streams per connection, 16 KiB decompressed header list per request, 96 fields, 8 MiB aggregate queued request body bytes (also subject to the existing per-request body limit), 16 MiB aggregate captured response bytes. Memory allocation overhead and temporary copies in the legacy handler are additional. A response exceeding the capture budget gets a 503. These are intentionally narrower than the normal HTTP/1.1 limits.
- Some legal repeated HTTP fields, request trailers, CONNECT and extended CONNECT are not supported. HEAD uses the GET representation without transmitting its body. WebSockets continue via HTTP/1.1, and no extended CONNECT capability is advertised.
- Configurations requiring bearer or client-certificate authentication do not advertise HTTP/2 in this build; they retain existing HTTP/1.1 behavior. This is deliberate until those paths have dedicated interoperability and policy tests. Basic authentication is evaluated per stream.
- Applications using the ordinary `HttpRequest`/`HttpResponse` interface are the target. Custom callbacks that write raw socket data directly must remain on HTTP/1.1.
- Stream bodies and responses are buffered; long-lived/large streaming responses and uploads are not the target of this build. No deployment on an internet-facing server is recommended before broader interoperability, load, sanitizers and resource-limit testing.

## Alpha 2: lower-copy transport

- Completed binary request bodies move from the stream into the legacy request payload; urlencoded and multipart use their existing parser paths.
- Responses from the exact built-in DynamicRepository and LocalRepository types can transfer their malloc-owned buffers into the stream. Independently allocated gzip/gunzip output can also transfer. Custom repositories still use the conservative copy path; their release callback runs exactly as before. No repository pointer is retained by the connection or stream.
- Small outgoing nghttp2 frames are grouped into a fixed 16 KiB TLS write batch. Large DATA frames use the nghttp2 buffer directly. Frame order, stream limits and response capture budget are retained.
- The stream frees transferred buffers on completion, cancellation or connection teardown. This is not end-to-end zero-copy: nghttp2 still copies DATA into frame storage and OpenSSL encrypts it.
- Application callbacks on a single connection are still serial. This version does not introduce new application threads or change their scheduling contract.

### Reproducible benchmark

```sh
python3 bench/http2/benchmark.py /path/to/alpha1-build /path/to/alpha2-build 5
```

Five alternating local runs per workload, 500 transfers of 512 KiB per run, eight parallel transfers, one TLS connection per run, GCC `-O3`, OpenSSL 3.5.10 and nghttp2 1.64.0. The comparison below is indicative of this synthetic loopback workload only; it is not a ZNeTS production result.

| Workload / median | Alpha 1 | Alpha 2 |
|---|---:|---:|
| Download wall time | 140.0 ms | 116.7 ms |
| Download server CPU | 130 ms | 110 ms |
| Download p95 | 3.001 ms | 2.216 ms |
| Upload wall time | 160.2 ms | 153.2 ms |
| Upload server CPU | 110 ms | 100 ms |
| Upload p95 | 2.732 ms | 2.547 ms |
| Download peak RSS | 12,208 KiB | 11,672 KiB |
| Upload peak RSS | 13,204 KiB | 13,344 KiB |

Wall time includes local curl overhead. Server CPU is sampled from `/proc` and has coarse clock-tick granularity, and the absolute loopback times are short. Repeat on the deployment hardware before interpreting small differences. The functional loopback tests also verify binary round-trip and custom repository ownership.

## Alpha 3

The HTTP/2 receiver now tracks queued DATA bytes incrementally and skips the dispatch scan until a request finishes. When DATA arrives, Content-Length can guide an initial reservation of up to 512 KiB per stream. The receive windows are 512 KiB per stream and 2 MiB per connection. The 8 MiB aggregate body limit still applies. The outgoing DATA provider leaves nine bytes for the HTTP/2 frame header within a 16 KiB TLS record.

Multipart parsing consumes each network read in bounded slices. The default 20 KiB collector is independent of total file size. Example 5 uses one file named `file` per POST, publishes completed copies by rename and refreshes the list on completion. Its Dropzone limit of 63 MiB leaves room for multipart overhead on the default HTTP/1.1 server. HTTP/2 still buffers requests before dispatch and has the smaller aggregate limit described above. Keep this unauthenticated demo local.

WebSockets use HTTP/1.1. The socket I/O timeout is expressed in milliseconds and no longer disconnects a client between complete messages. The chat preserves abnormal close codes. Request debug traces now report the presence of parameters and cookies without their values. The shared HTTP and WebSocket Date formatters emit a single Date prefix.

### Alpha 2 versus Alpha 3

Run `python3 bench/http2/benchmark.py /path/to/alpha2-build /path/to/alpha3-build 9` on Linux. Medians of nine alternating loopback runs per build and direction, GCC -O3, 500 transfers of 512 KiB with eight parallel transfers on one TLS connection. Both builds used the same compiler flags without DEBUG_TRACES.

| Metric | Alpha 2 | Alpha 3 |
|---|---:|---:|
| Download wall time | 97.3 ms | 69.7 ms |
| Upload wall time | 189.4 ms | 145.9 ms |
| Download p95 | 2.273 ms | 1.128 ms |
| Upload p95 | 4.250 ms | 2.196 ms |
| Download peak RSS | 11,660 KiB | 11,676 KiB |
| Upload peak RSS | 13,216 KiB | 11,752 KiB |

These runs measure the binary transport fixture, excluding multipart processing, SQL and browser rendering. Loopback wall times varied between runs. Compare within this series only.

## Next steps

1. Extract a structured protocol-independent request and response layer from the current dispatcher, removing the intermediate textual header conversion and remaining avoidable copies.
2. Add independent scheduling for slow dynamic callbacks across streams, with cancellation and per-connection backpressure. Keep the nghttp2 session and TLS I/O confined to its owner.
3. Evaluate the current HTTP/1.1 versus HTTP/2 on identical loopback/LAN workloads and real ZNeTS dashboard requests: request throughput, p50/p95/p99, CPU, RSS, connections, concurrent stream count and error rate. Separate JSON/SQL execution time from transport overhead.
4. Extend auth, stream and interoperability tests; test browser/WebSocket behavior and assess packaging/ABI before a numbered release.
