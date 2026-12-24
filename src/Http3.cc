/** @file Http3.cc
 * Experimental loopback QUIC listener. A single worker owns OpenSSL and
 * nghttp3, including all stream handles and repository dispatch.
 */
#include "libnavajo/WebServer.hh"
#include <stdexcept>
bool WebServer::isHttp3Supported() {
#ifdef LIBNAVAJO_HAVE_HTTP3
    return true;
#else
    return false;
#endif
}
void WebServer::setHttp3LoopbackEnabled(bool enabled) {
    if (enabled && !isHttp3Supported()) throw std::logic_error("Build with LIBNAVAJO_HTTP3=ON");
    if (isRunning()) throw std::logic_error("Configure HTTP/3 before starting");
    http3Loopback = enabled;
}
#ifndef LIBNAVAJO_HAVE_HTTP3
void WebServer::runHttp3Loopback() noexcept {}
#else
#include "HttpAdapter.hh"
#include <openssl/quic.h>
#include <nghttp3/nghttp3.h>
#include <chrono>
#include <list>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>

namespace {
using Clock = std::chrono::steady_clock;
struct FreeSSL { void operator()(SSL* s) const { SSL_free(s); } };
using Handle = std::unique_ptr<SSL,FreeSSL>;
/// One QUIC stream, retained until the connection is retired.
struct Channel {
    Handle io;
    bool eof = false;
};
/// Per-connection state, including all response storage borrowed by nghttp3.
struct Peer {
    Handle conn;
    std::map<int64_t,Channel> channels;
    std::map<int64_t,Stream> streams;
    std::unique_ptr<nghttp3_conn,decltype(&nghttp3_conn_del)> h{nullptr,nghttp3_conn_del};
    size_t input = 0, output = 0; ///< Buffered input and retained response bytes.
    Clock::time_point last = Clock::now();
    explicit Peer(Handle s): conn(std::move(s)) {}
};
int alpn(SSL*,const unsigned char** out,unsigned char* len,
         const unsigned char* in,unsigned size,void*) {
    static const unsigned char protocol[] = {2,'h','3'};
    unsigned char* selected = nullptr;
    if (SSL_select_next_proto(&selected,len,protocol,sizeof(protocol),in,size)
        != OPENSSL_NPN_NEGOTIATED) return SSL_TLSEXT_ERR_ALERT_FATAL;
    *out = selected;
    return SSL_TLSEXT_ERR_OK;
}
int field(nghttp3_conn*,int64_t id,int32_t,nghttp3_rcbuf* name,nghttp3_rcbuf* value,
          uint8_t,void* data,void*) noexcept {
    try {
        auto& p = *static_cast<Peer*>(data);
        auto& s = p.streams.at(id);
        const auto n = nghttp3_rcbuf_get_buf(name), v = nghttp3_rcbuf_get_buf(value);
        if (s.headers.size() >= maxHeaderFields || n.len > maxHeaders || v.len > maxHeaders ||
            n.len+v.len+32 > maxHeaders-s.headerBytes) return NGHTTP3_ERR_CALLBACK_FAILURE;
        s.headerBytes += n.len+v.len+32;
        s.headers.emplace_back(std::string((const char*)n.base,n.len),std::string((const char*)v.base,v.len));
        return 0;
    } catch (...) { return NGHTTP3_ERR_CALLBACK_FAILURE; }
}
int receive(nghttp3_conn*,int64_t id,const uint8_t* bytes,size_t len,void* data,void*) noexcept {
    try {
        auto& p = *static_cast<Peer*>(data);
        auto& s = p.streams.at(id);
        if (s.tooLarge) return 0;
        if (len > s.bodyLimit-s.body.size() || len > maxRequestBuffers-p.input) {
            s.tooLarge = true;
            p.input -= s.body.size();
            std::vector<uint8_t>().swap(s.body);
        } else {
            s.body.insert(s.body.end(),bytes,bytes+len);
            p.input += len;
        }
        return 0;
    } catch (...) { return NGHTTP3_ERR_CALLBACK_FAILURE; }
}
int complete(nghttp3_conn*,int64_t id,void* data,void*) noexcept {
    auto& streams = static_cast<Peer*>(data)->streams;
    auto it = streams.find(id);
    if (it == streams.end()) return NGHTTP3_ERR_CALLBACK_FAILURE;
    it->second.ready = true;
    return 0;
}
int noTrailers(nghttp3_conn*,int64_t,void*,void*) { return NGHTTP3_ERR_CALLBACK_FAILURE; }
nghttp3_ssize provide(nghttp3_conn*,int64_t id,nghttp3_vec* vec,size_t count,
                      uint32_t* flags,void* data,void*) noexcept {
    auto& streams = static_cast<Peer*>(data)->streams;
    auto it = streams.find(id);
    if (!count || it == streams.end()) return NGHTTP3_ERR_CALLBACK_FAILURE;
    auto& s = it->second;
    auto& r = s.response;
    if (s.sendOffset < r.wire.size()) {
        vec[0].base = reinterpret_cast<uint8_t*>(&r.wire[s.sendOffset]);
        vec[0].len = r.wire.size()-s.sendOffset;
    } else {
        vec[0].base = r.payload.get();
        vec[0].len = r.payloadLength;
    }
    *flags = NGHTTP3_DATA_FLAG_EOF;
    return 1;
}
/// Bind the server control stream and the two QPACK streams.
bool begin(Peer& p) {
    nghttp3_callbacks callbacks{};
    callbacks.recv_header = field;
    callbacks.recv_data = receive;
    callbacks.end_stream = complete;
    callbacks.begin_trailers = noTrailers;
    nghttp3_settings settings;
    nghttp3_settings_default(&settings);
    settings.max_field_section_size = maxHeaders;
    nghttp3_conn* h = nullptr;
    if (nghttp3_conn_server_new(&h,&callbacks,&settings,nullptr,&p)) return false;
    p.h.reset(h);
    nghttp3_conn_set_max_client_streams_bidi(h,maxStreams);
    int64_t ids[3];
    for (auto& id : ids) {
        Handle stream(SSL_new_stream(p.conn.get(),SSL_STREAM_FLAG_UNI|SSL_STREAM_FLAG_NO_BLOCK));
        if (!stream) return false;
        id = SSL_get_stream_id(stream.get());
        p.channels[id].io = std::move(stream);
    }
    return !nghttp3_conn_bind_control_stream(h,ids[0]) &&
           !nghttp3_conn_bind_qpack_streams(h,ids[1],ids[2]);
}
bool retry(SSL* s,int result) {
    int err = SSL_get_error(s,result);
    return err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE;
}
/// Advance the handshake and feed available stream bytes without blocking.
bool readPeer(Peer& p,size_t limit) {
    SSL* c = p.conn.get();
    if (!SSL_handle_events(c) || SSL_get_shutdown(c)) return false;
    if (!p.h) {
        int result = SSL_do_handshake(c);
        if (result != 1) return retry(c,result);
        const unsigned char* protocol = nullptr;
        unsigned length = 0;
        SSL_get0_alpn_selected(c,&protocol,&length);
        if (length != 2 || memcmp(protocol,"h3",2) || !begin(p)) return false;
    }
    while (SSL* raw = SSL_accept_stream(c,SSL_ACCEPT_STREAM_NO_BLOCK)) {
        Handle stream(raw);
        const int64_t id = SSL_get_stream_id(raw);
        if (p.channels.size() >= maxStreams+6) return false;
        if ((id & 3) == 0) {
            if (p.streams.size() >= maxStreams) return false;
            p.streams[id].bodyLimit = std::min(limit,maxRequestBuffers);
        }
        p.channels[id].io = std::move(stream);
    }
    for (auto& entry : p.channels) {
        const auto id = entry.first;
        if ((id & 1) || entry.second.eof) continue;
        SSL* stream = entry.second.io.get();
        for (int i=0;i<32;++i) {
            uint8_t buffer[16384];
            size_t n = 0;
            ERR_clear_error();
            int rc = SSL_read_ex(stream,buffer,sizeof(buffer),&n);
            if (!rc) {
                int err = SSL_get_error(stream,rc);
                if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) break;
                if (err != SSL_ERROR_ZERO_RETURN) return false;
                entry.second.eof = true;
            }
            p.last = Clock::now();
            if (nghttp3_conn_read_stream(p.h.get(),id,buffer,n,entry.second.eof) < 0) return false;
            if (entry.second.eof || !n) break;
        }
    }
    return true;
}
bool submit(Peer& p,int64_t id,Stream& s,Headers& fields) {
    std::vector<nghttp3_nv> nv;
    for (auto& f : fields)
        nv.push_back({(const uint8_t*)f.first.data(),(const uint8_t*)f.second.data(),
                      f.first.size(),f.second.size(),NGHTTP3_NV_FLAG_NEVER_INDEX});
    nghttp3_data_reader reader{provide};
    return !nghttp3_conn_submit_response(p.h.get(),id,nv.data(),nv.size(),
        s.sendOffset == s.response.size() ? nullptr : &reader);
}
// OpenSSL copies accepted bytes. Keep application buffers until peer teardown,
// with a bounded lifetime and response budget, without guessing QUIC ACKs.
bool flush(Peer& p) {
    for (int i=0;i<128;++i) {
        nghttp3_vec v[8];
        int64_t id = -1;
        int fin = 0;
        auto n = nghttp3_conn_writev_stream(p.h.get(),&id,&fin,v,8);
        if (n < 0) return false;
        if (id < 0) break;
        SSL* stream = p.channels.at(id).io.get();
        size_t used = 0;
        for (int j=0;j<n;++j) {
            if (!v[j].len) continue;
            size_t written = 0;
            ERR_clear_error();
            const int rc = SSL_write_ex(stream,v[j].base,v[j].len,&written);
            if (!rc) {
                if (!retry(stream,rc)) return false;
                fin = 0;
                break;
            }
            used += written;
            if (written < v[j].len) { fin = 0; break; }
        }
        if (fin && !SSL_stream_conclude(stream,0)) return false;
        if (nghttp3_conn_add_write_offset(p.h.get(),id,used)) return false;
        if (!used && !fin) break;
        p.last = Clock::now();
    }
    return SSL_handle_events(p.conn.get()) == 1;
}
}

void WebServer::runHttp3Loopback() noexcept {
    try {
        std::unique_ptr<SSL_CTX,decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(OSSL_QUIC_server_method()),SSL_CTX_free);
        if (!ctx || !SSL_CTX_use_certificate(ctx.get(),SSL_CTX_get0_certificate(sslCtx)) ||
            !SSL_CTX_use_PrivateKey(ctx.get(),SSL_CTX_get0_privatekey(sslCtx)) ||
            !SSL_CTX_check_private_key(ctx.get())) throw std::runtime_error("certificate");
        STACK_OF(X509)* chain = nullptr;
        SSL_CTX_get0_chain_certs(sslCtx,&chain);
        if (chain && !SSL_CTX_set1_chain(ctx.get(),chain)) throw std::runtime_error("chain");
        SSL_CTX_set_alpn_select_cb(ctx.get(),alpn,nullptr);
        struct Socket { int fd = socket(AF_INET,SOCK_DGRAM,0); ~Socket(){ if(fd>=0) close(fd); } } udp;
        Handle listener(SSL_new_listener(ctx.get(),0));
        if (!listener) throw std::runtime_error("listener");
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_port=htons(tcpPort);
        addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        if (udp.fd<0 || fcntl(udp.fd,F_SETFL,O_NONBLOCK)<0 ||
            bind(udp.fd,(sockaddr*)&addr,sizeof(addr))<0) throw std::runtime_error("UDP bind");
        BIO* bio = BIO_new_dgram(udp.fd,BIO_NOCLOSE);
        if (!bio) throw std::runtime_error("datagram BIO");
        SSL_set_bio(listener.get(),bio,bio);
        if (!SSL_set_blocking_mode(listener.get(),0) || !SSL_listen(listener.get()))
            throw std::runtime_error("SSL_listen");
        std::list<Peer> peers;
        while (!exiting) {
            ERR_clear_error();
            if (!SSL_handle_events(listener.get())) throw std::runtime_error("listener events");
            for (int attempts=0;attempts<8 && peers.size()<8;++attempts) {
                Handle c(SSL_accept_connection(listener.get(),SSL_ACCEPT_CONNECTION_NO_BLOCK));
                if (!c) break;
                if (!SSL_set_blocking_mode(c.get(),0) ||
                    !SSL_set_default_stream_mode(c.get(),SSL_DEFAULT_STREAM_MODE_NONE) ||
                    !SSL_set_incoming_stream_policy(c.get(),SSL_INCOMING_STREAM_POLICY_ACCEPT,0)) continue;
                peers.emplace_back(std::move(c));
            }
            for (auto it=peers.begin();it!=peers.end();) {
                auto& p=*it;
                ERR_clear_error();
                bool ok = Clock::now()-p.last < std::chrono::seconds(15) && readPeer(p,getMaxRequestBodySize());
                if (ok && p.h) {
                    for (auto& item : p.streams) {
                        auto& s = item.second;
                        if (!s.ready || s.responded) continue;
                        s.responded = true;
                        Headers fields;
                        std::string request;
                        bool head = false;
                        int status = makeRequest(s,request,head);
                        p.input -= s.body.size();
                        if (!status) {
                            ClientSockData client{};
                            client.socketId = -1;
                            client.ip.ipversion = 4;
                            client.ip.ip.v4 = htonl(INADDR_LOOPBACK);
                            HttpExchange exchange(request,s.body,s.response,maxResponseBuffers-p.output);
                            accept_request(&client,true,&exchange);
                            if (exchange.failed) status = 503;
                            else if (!parseResponse(s,fields,head)) status = 500;
                        }
                        Headers().swap(s.headers);
                        std::vector<uint8_t>().swap(s.body);
                        if (status) {
                            s.response.clear();
                            s.sendOffset = 0;
                            fields = {{":status",std::to_string(status)},{"content-length","0"}};
                        }
                        p.output += s.response.size();
                        if (!submit(p,item.first,s,fields)) { ok=false; break; }
                    }
                    if (ok) ok=flush(p);
                }
                if (!ok) it=peers.erase(it);
                else ++it;
            }
            pollfd fd{udp.fd,POLLIN,0};
            poll(&fd,1,peers.empty()?20:2);
        }
    } catch (const std::exception& e) {
        NVJ_LOG->append(NVJ_ERROR,std::string("HTTP/3 loopback stopped: ")+e.what());
    } catch (...) { NVJ_LOG->append(NVJ_ERROR,"HTTP/3 loopback stopped"); }
}
#endif
