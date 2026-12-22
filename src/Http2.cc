/** @file Http2.cc
 *  @brief Experimental HTTP/2 server frontend for libNavajo.
 *
 * nghttp2 owns frame parsing, HPACK, stream state and flow control. The
 * connection worker owns TLS and the nghttp2 session. Application requests
 * use the existing dispatcher through a bounded in-memory exchange.
 */
#include "libnavajo/WebServer.hh"
#include <stdexcept>

bool WebServer::isHttp2Supported() {
#ifdef LIBNAVAJO_HAVE_HTTP2
    return true;
#else
    return false;
#endif
}

void WebServer::setHttp2Enabled(bool enabled) {
    if (enabled && !isHttp2Supported())
        throw std::logic_error("HTTP/2 requires a build with LIBNAVAJO_HTTP2=ON");
    http2Enabled = enabled;
}

#ifndef LIBNAVAJO_HAVE_HTTP2
void WebServer::configureHttp2() {}
bool WebServer::acceptHttp2(ClientSockData*) { return false; }
#else

#include "HttpAdapter.hh"
#include <nghttp2/nghttp2.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace {
// HTTP/1.1 remains a fallback when the client does not offer h2. TLS <1.2 is
// deliberately not used on an HTTP/2-enabled context.
int selectAlpn(SSL*, const unsigned char** out, unsigned char* outlen,
               const unsigned char* in, unsigned int inlen, void*) {
    static const unsigned char h2[] = {'h','2'};
    static const unsigned char h1[] = {'h','t','t','p','/','1','.','1'};
    bool found1 = false, found2 = false;
    for (unsigned i = 0; i < inlen;) {
        unsigned len = in[i++];
        if (!len || len > inlen-i) return SSL_TLSEXT_ERR_ALERT_FATAL;
        if (len == sizeof h2 && !memcmp(in+i,h2,len)) found2 = true;
        if (len == sizeof h1 && !memcmp(in+i,h1,len)) found1 = true;
        i += len;
    }
    if (found2) { *out = h2; *outlen = sizeof h2; return SSL_TLSEXT_ERR_OK; }
    if (found1) { *out = h1; *outlen = sizeof h1; return SSL_TLSEXT_ERR_OK; }
    return SSL_TLSEXT_ERR_NOACK;
}

/** @brief Owns active streams and calculates their aggregate memory budgets. */
struct Connection {
    explicit Connection(WebServer& s): server(s) {}
    WebServer& server;
    std::map<int32_t, Stream> streams;
    size_t queuedBytes = 0; ///< Received request bytes still owned by active streams.
    bool hasReady = false; ///< Skip dispatch scans on intermediate DATA frames.

    /** @brief Drop a queued body on rejection or cancellation. */
    void releaseBody(Stream& s) noexcept {
        queuedBytes -= s.body.size();
        std::vector<uint8_t>().swap(s.body);
    }
    size_t responseBytes() const {
        size_t n = 0;
        for (const auto& p : streams) n += p.second.response.size();
        return n;
    }
};

/** @brief Allocate one stream on the first request HEADERS frame. */
int beginHeaders(nghttp2_session*, const nghttp2_frame* frame, void* ud) noexcept {
    if (frame->hd.type != NGHTTP2_HEADERS || frame->headers.cat != NGHTTP2_HCAT_REQUEST)
        return 0;
    try {
        auto& c = *static_cast<Connection*>(ud);
        if (c.streams.size() >= maxStreams) return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
        auto result = c.streams.emplace(frame->hd.stream_id, Stream{});
        if (!result.second) return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
        result.first->second.headers.reserve(12);
        result.first->second.bodyLimit = std::min(maxRequestBuffers, c.server.getMaxRequestBodySize());
        return 0;
    } catch (...) { return NGHTTP2_ERR_CALLBACK_FAILURE; }
}

/** @brief Collect validated HTTP fields within count and size limits. */
int onHeader(nghttp2_session*, const nghttp2_frame* frame,
             const uint8_t* name, size_t namelen, const uint8_t* value,
             size_t valuelen, uint8_t, void* ud) noexcept {
    try {
        auto& streams = static_cast<Connection*>(ud)->streams;
        auto it = streams.find(frame->hd.stream_id);
        if (it == streams.end()) return 0;
        Stream& s = it->second;
        // Request trailers are not supported by the legacy HTTP interface.
        if (frame->headers.cat != NGHTTP2_HCAT_REQUEST)
            return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
        if (s.headers.size() >= maxHeaderFields || namelen > maxHeaders ||
            valuelen > maxHeaders || namelen + valuelen + 32 > maxHeaders - s.headerBytes)
            return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
        s.headerBytes += namelen + valuelen + 32;
        s.headers.emplace_back(std::string(reinterpret_cast<const char*>(name), namelen),
                               std::string(reinterpret_cast<const char*>(value), valuelen));
        return 0;
    } catch (...) { return NGHTTP2_ERR_CALLBACK_FAILURE; }
}

/** @brief Collect request DATA under per-request and aggregate bounds. */
int onData(nghttp2_session*, uint8_t, int32_t id, const uint8_t* data,
           size_t len, void* ud) noexcept {
    try {
        auto& c = *static_cast<Connection*>(ud);
        auto it = c.streams.find(id);
        if (it == c.streams.end()) return 0;
        Stream& s = it->second;
        if (s.tooLarge) return 0;
        if (len > s.bodyLimit - s.body.size() || len > maxRequestBuffers - c.queuedBytes) {
            s.tooLarge = true;
            c.releaseBody(s);
            return 0;
        }
        // Reserve only on actual DATA, never on HEADERS alone. Bound the
        // hint to one share of the connection budget per stream. The final
        // length is still validated independently in makeRequest().
        if (len && s.body.empty()) {
            const size_t cap = std::min(s.bodyLimit, maxRequestBuffers / maxStreams);
            for (const auto& field : s.headers) {
                if (field.first != "content-length") continue;
                size_t hint = 0;
                for (unsigned char ch : field.second) {
                    if (ch < '0' || ch > '9') { hint = 0; break; }
                    hint = std::min(cap, hint * 10 + (ch - '0'));
                }
                if (hint > len) s.body.reserve(hint);
                break;
            }
        }
        s.body.insert(s.body.end(), data, data+len);
        c.queuedBytes += len;
        return 0;
    } catch (...) { return NGHTTP2_ERR_CALLBACK_FAILURE; }
}

/** @brief Mark complete requests ready for dispatch, outside callbacks. */
int onFrame(nghttp2_session*, const nghttp2_frame* f, void* ud) noexcept {
    auto& streams = static_cast<Connection*>(ud)->streams;
    if ((f->hd.type == NGHTTP2_DATA || f->hd.type == NGHTTP2_HEADERS) &&
        (f->hd.flags & NGHTTP2_FLAG_END_STREAM)) {
        auto it = streams.find(f->hd.stream_id);
        if (it != streams.end()) {
            it->second.ready = true;
            static_cast<Connection*>(ud)->hasReady = true;
        }
    }
    return 0;
}

/** @brief Release stream storage on normal completion, reset or cancellation. */
int onClose(nghttp2_session*, int32_t id, uint32_t, void* ud) noexcept {
    auto& c = *static_cast<Connection*>(ud);
    auto it = c.streams.find(id);
    if (it != c.streams.end()) {
        c.releaseBody(it->second);
        c.streams.erase(it);
    }
    return 0;
}

nghttp2_nv nv(std::pair<std::string,std::string>& p) {
    nghttp2_nv n{};
    n.name = reinterpret_cast<uint8_t*>(const_cast<char*>(p.first.data())); n.namelen = p.first.size();
    n.value = reinterpret_cast<uint8_t*>(const_cast<char*>(p.second.data())); n.valuelen = p.second.size();
    n.flags = (p.first == "set-cookie" || p.first == "www-authenticate") ?
        NGHTTP2_NV_FLAG_NO_INDEX : NGHTTP2_NV_FLAG_NONE;
    return n;
}

/** @brief nghttp2 DATA provider; copy body bytes into the current frame. */
ssize_t readResponse(nghttp2_session*, int32_t, uint8_t* buf, size_t n,
                     uint32_t* flags, nghttp2_data_source* source, void*) noexcept {
    auto& s = *static_cast<Stream*>(source->ptr);
    // Keep an unpadded DATA frame and its 9-byte header in one 16 KiB
    // TLS plaintext record, avoiding a second write for a tiny tail.
    n = s.response.copy(s.sendOffset,buf,std::min<size_t>(n,16384 - 9));
    s.sendOffset += n;
    if (s.sendOffset == s.response.size()) *flags |= NGHTTP2_DATA_FLAG_EOF;
    return static_cast<ssize_t>(n);
}

/** @brief Submit one response, with a DATA provider only for non-empty bodies. */
int submit(nghttp2_session* session, int32_t id, Stream& s, Headers& fields) {
    std::vector<nghttp2_nv> h;
    for (auto& f : fields) h.push_back(nv(f));
    nghttp2_data_provider provider{};
    provider.source.ptr = &s;
    provider.read_callback = readResponse;
    return nghttp2_submit_response(session,id,h.data(),h.size(),
               s.sendOffset == s.response.size() ? nullptr : &provider);
}

/** @brief Write a complete byte range to the connection's TLS session. */
bool writeTls(SSL* ssl, const uint8_t* data, size_t len) {
    while (len) {
        size_t written = 0;
        if (SSL_write_ex(ssl,data,len,&written) != 1 || !written) return false;
        data += written; len -= written;
    }
    return true;
}

/** @brief Flush queued frames without a TLS write for every small frame.
 *
 * nghttp2's memory-send view is invalidated by its next call. Copy only small
 * frames into a fixed-size batch, write large DATA directly, and preserve the
 * original frame order. Flush before returning to the blocking read loop.
 */
bool sendPending(nghttp2_session* session, SSL* ssl) {
    std::array<uint8_t,16384> batch;
    size_t used = 0;
    auto flush = [&]() {
        if (!used) return true;
        if (!writeTls(ssl,batch.data(),used)) return false;
        used = 0;
        return true;
    };
    for (;;) {
        const uint8_t* data = nullptr;
        const ssize_t len = nghttp2_session_mem_send(session,&data);
        if (len < 0) return false;
        if (!len) return flush();
        const size_t size = static_cast<size_t>(len);
        if (size > 4096) {
            if (!flush() || !writeTls(ssl,data,size)) return false;
        } else {
            if (size > batch.size()-used && !flush()) return false;
            std::memcpy(batch.data()+used,data,size);
            used += size;
        }
    }
}
} // namespace

/** @brief Configure the experimental ALPN/TLS policy before accepting clients. */
void WebServer::configureHttp2() {
    // These configurations retain their existing handshake/auth paths. The
    // experimental adapter must never change existing certificate or bearer policy.
    if (!http2Enabled) return;
    if (authPeerSsl || authBearerEnabled) {
        NVJ_LOG->append(NVJ_INFO,"HTTP/2 alpha: retaining HTTP/1.1 for X509/Bearer authentication");
        return;
    }
    if (SSL_CTX_set_min_proto_version(sslCtx,TLS1_2_VERSION) != 1 ||
        SSL_CTX_set_cipher_list(sslCtx,"ECDHE+AESGCM:ECDHE+CHACHA20") != 1) {
        NVJ_LOG->append(NVJ_ERROR,"HTTP/2: cannot configure compatible TLS; retaining HTTP/1.1");
        return;
    }
    SSL_CTX_set_options(sslCtx,SSL_OP_NO_RENEGOTIATION | SSL_OP_NO_COMPRESSION);
    SSL_CTX_set_alpn_select_cb(sslCtx,selectAlpn,nullptr);
}

/** @brief Run the negotiated H2 connection on its existing worker. */
bool WebServer::acceptHttp2(ClientSockData* client) {
    if (!client->ssl) return false;
    const unsigned char* negotiated = nullptr;
    unsigned int length = 0;
    SSL_get0_alpn_selected(client->ssl,&negotiated,&length);
    if (length != 2 || memcmp(negotiated,"h2",2) != 0) return false;
    // From here onward, never fall back to the HTTP/1 parser on this socket.
    try {
        Connection c(*this);
        nghttp2_session_callbacks* rawCallbacks = nullptr;
        if (nghttp2_session_callbacks_new(&rawCallbacks)) return true;
        std::unique_ptr<nghttp2_session_callbacks,decltype(&nghttp2_session_callbacks_del)>
            callbacks(rawCallbacks,nghttp2_session_callbacks_del);
        nghttp2_session_callbacks_set_on_begin_headers_callback(callbacks.get(),beginHeaders);
        nghttp2_session_callbacks_set_on_header_callback(callbacks.get(),onHeader);
        nghttp2_session_callbacks_set_on_data_chunk_recv_callback(callbacks.get(),onData);
        nghttp2_session_callbacks_set_on_frame_recv_callback(callbacks.get(),onFrame);
        nghttp2_session_callbacks_set_on_stream_close_callback(callbacks.get(),onClose);
        nghttp2_session* rawSession = nullptr;
        if (nghttp2_session_server_new(&rawSession,callbacks.get(),&c)) return true;
        std::unique_ptr<nghttp2_session,decltype(&nghttp2_session_del)> session(rawSession,nghttp2_session_del);
        const nghttp2_settings_entry settings[] = {
            {NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS,maxStreams},
            {NGHTTP2_SETTINGS_MAX_HEADER_LIST_SIZE,maxHeaders},
            {NGHTTP2_SETTINGS_INITIAL_WINDOW_SIZE,512 * 1024}
        };
        if (nghttp2_submit_settings(session.get(),NGHTTP2_FLAG_NONE,settings,3) ||
            nghttp2_session_set_local_window_size(session.get(),NGHTTP2_FLAG_NONE,0,2 * 1024 * 1024) ||
            !sendPending(session.get(),client->ssl)) return true;
        std::array<uint8_t,16384> incoming;
        while (!exiting && (nghttp2_session_want_read(session.get()) || nghttp2_session_want_write(session.get()))) {
            size_t n = 0;
            if (SSL_read_ex(client->ssl,incoming.data(),incoming.size(),&n) != 1 || !n) break;
            if (nghttp2_session_mem_recv(session.get(),incoming.data(),n) != static_cast<ssize_t>(n)) break;
            if (!c.hasReady) {
                // WINDOW_UPDATE, SETTINGS and PING may still need a write.
                if (!sendPending(session.get(),client->ssl)) break;
                continue;
            }
            c.hasReady = false;
            for (auto& item : c.streams) {
                auto& s = item.second;
                if (!s.ready || s.responded) continue;
                s.responded = true;
                std::string request;
                bool head = false;
                int status = makeRequest(s,request,head);
                // Detach only after makeRequest has verified Content-Length.
                // The handler may take ownership without affecting accounting.
                std::vector<uint8_t> body;
                body.swap(s.body);
                c.queuedBytes -= body.size();
                Headers response;
                response.reserve(12);
                if (!status) {
                    const size_t available = maxResponseBuffers - c.responseBytes();
                    HttpExchange exchange(request,body,s.response,available);
                    accept_request(client,true,&exchange);
                    if (exchange.failed) status = 503;
                    else if (!parseResponse(s,response,head)) status = 500;
                }
                Headers().swap(s.headers);
                if (status) {
                    s.response.clear();
                    s.sendOffset = 0;
                    response = {{":status",std::to_string(status)}, {"content-length","0"}};
                }
                if (submit(session.get(),item.first,s,response)) {
                    nghttp2_submit_rst_stream(session.get(),NGHTTP2_FLAG_NONE,item.first,NGHTTP2_INTERNAL_ERROR);
                }
            }
            if (!sendPending(session.get(),client->ssl)) break;
        }
    } catch (const std::exception&) {
        NVJ_LOG->append(NVJ_WARNING,"HTTP/2: connection terminated after processing error");
    } catch (...) {
        NVJ_LOG->append(NVJ_WARNING,"HTTP/2: connection terminated");
    }
    return true;
}
#endif
