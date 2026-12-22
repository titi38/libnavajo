#ifndef LIBNAVAJO_HTTP_EXCHANGE_HH
#define LIBNAVAJO_HTTP_EXCHANGE_HH

/** @file HttpExchange.hh
 *  @brief Internal bounded transport adapter for one HTTP/2 stream.
 */
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
#include <cstddef>
#include "libnavajo/WebServer.hh"

/** @brief Storage for a captured response, including optional malloc-owned body.
 *
 * Headers and small inline responses remain in wire. The normal repository
 * path can transfer an independently allocated body instead of making a copy.
 * This storage belongs to the stream: cancellation, completion and connection
 * teardown all release the body automatically. It never retains a repository.
 * @internal
 */
struct HttpExchangeResponse {
    /** @brief Release an independently malloc-allocated buffer. */
    struct Free {
        /** @brief Free buffer p. */
        void operator()(unsigned char* p) const noexcept { std::free(p); }
    };
    std::string wire; ///< Serialized headers and any inline body.
    std::unique_ptr<unsigned char, Free> payload; ///< Optionally adopted malloc-owned body.
    size_t payloadLength = 0; ///< Number of adopted body bytes.

    /** @return Total captured bytes (headers plus body), for accounting. */
    size_t size() const { return wire.size() + payloadLength; }
    /** @brief Drop captured response and release allocated storage. */
    void clear() { std::string().swap(wire); payload.reset(); payloadLength = 0; }
    /** @brief Copy at most n bytes from logical wire offset into out.
     * @return Number of bytes copied. No pointer outlives the stream.
     */
    size_t copy(size_t offset, uint8_t* out, size_t n) const noexcept {
        if (offset >= size()) return 0;
        n = std::min(n,size()-offset);
        size_t first = offset < wire.size() ? std::min(n,wire.size()-offset) : 0;
        if (first) std::memcpy(out,wire.data()+offset,first);
        if (n > first) std::memcpy(out+first,payload.get()+(offset+first-wire.size()),n-first);
        return n;
    }
};

/** @brief Isolated, bounded exchange between nghttp2 and the legacy HTTP dispatcher.
 *
 * One completed, validated request is processed synchronously. No HTTP/1
 * bytes are written to the network. The request body may be moved directly
 * into HttpRequest; headers are synthesized only as a temporary compatibility
 * layer. The transport owner alone accesses this exchange and its stream.
 * @internal
 */
struct WebServer::HttpExchange {
    const std::string& headers; ///< Validated synthesized request headers.
    std::vector<uint8_t>& body; ///< Request body owned by the active stream.
    size_t readPos = 0; ///< Read cursor in headers.
    size_t bodyPos = 0; ///< Read cursor in body for multipart/form processing.
    HttpExchangeResponse& response; ///< Destination response storage for this stream.
    size_t responseLimit; ///< Remaining per-connection capture budget.
    bool failed = false; ///< Sticky capture failure; caller returns an error.

    /** @brief Bind one stream's temporary request/response buffers. */
    HttpExchange(const std::string& h, std::vector<uint8_t>& b,
                 HttpExchangeResponse& r, size_t limit)
        : headers(h), body(b), response(r), responseLimit(limit) {}

    /** @brief Read one complete CRLF-terminated header line, NUL-terminated.
     * @param out Destination with at least max+1 bytes.
     * @param max Maximum line bytes, not including the terminal NUL.
     * @return Bytes read, zero at end of headers, or -1 on invalid length.
     */
    int readLine(char* out, size_t max) {
        if (readPos == headers.size()) return 0;
        size_t end = headers.find('\n', readPos);
        if (end == std::string::npos || end - readPos + 1 > max) return -1;
        size_t n = end - readPos + 1;
        std::memcpy(out, headers.data() + readPos, n);
        out[n] = '\0';
        readPos += n;
        return static_cast<int>(n);
    }
    /** @brief Read up to max binary bytes, advancing the cursor. */
    int read(char* out, size_t max) {
        const size_t n = std::min(max, body.size() - bodyPos);
        if (n) std::memcpy(out, body.data() + bodyPos, n);
        bodyPos += n;
        return static_cast<int>(n);
    }
    /** @brief Transfer a complete unconsumed binary body without copying it.
     * @return False unless length and cursor match; the caller can then use read().
     */
    bool takeBody(std::vector<uint8_t>& out, size_t expected) noexcept {
        if (bodyPos || !out.empty() || body.size() != expected) return false;
        out.swap(body);
        return true;
    }
    /** @brief Append response bytes without exceeding the capture budget. */
    bool write(const void* data, size_t n) noexcept {
        if (failed || response.payload || n > responseLimit - response.size()) {
            failed = true; return false;
        }
        try { if (n) response.wire.append(static_cast<const char*>(data), n); }
        catch (...) { failed = true; return false; }
        return true;
    }
    /** @brief Adopt an independently malloc-owned response body after its header.
     * @return True only when ownership transfers to the stream; otherwise the
     * caller still owns bodyData and must free it through its normal path.
     */
    bool adopt(const void* h, size_t hn, unsigned char* bodyData, size_t n) noexcept {
        if (!bodyData || failed || response.size() || hn > responseLimit || n > responseLimit-hn) {
            failed = true; return false;
        }
        if (!write(h,hn)) return false;
        response.payload.reset(bodyData);
        response.payloadLength = n;
        return true;
    }
};
#endif
