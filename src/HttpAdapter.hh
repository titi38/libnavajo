#pragma once
/** @file HttpAdapter.hh
 * Shared field validation, bounded stream storage and repository adapter
 * for HTTP/2 and HTTP/3. Each transport owns its own stream lifetimes.
 */
#include "HttpExchange.hh"
#include <map>
#include <utility>
namespace {
constexpr size_t maxStreams = 16;
constexpr size_t maxHeaders = 16 * 1024;
constexpr size_t maxHeaderFields = 96;
constexpr size_t maxRequestBuffers = 8 * 1024 * 1024;
constexpr size_t maxResponseBuffers = 16 * 1024 * 1024;
using Headers = std::vector<std::pair<std::string,std::string>>;

/** @brief Per-stream buffers; owned exclusively by the connection worker. */
struct Stream {
    Headers headers;
    std::vector<uint8_t> body;
    HttpExchangeResponse response;
    size_t headerBytes = 0, sendOffset = 0, bodyLimit = 0;
    bool ready = false, responded = false, tooLarge = false;
};
bool headerValue(const std::string& str) {
    for (unsigned char ch : str)
        if (ch == 127 || (ch < 32 && ch != '\t')) return false;
    return true;
}
bool headerName(const std::string& name) {
    if (name.empty()) return false;
    for (unsigned char ch : name)
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
              (ch && strchr("!#$%&'*+-.^_`|~", ch)))) return false;
    return true;
}
std::string lower(std::string s) {
    for (char& ch : s) if (ch >= 'A' && ch <= 'Z') ch += 'a'-'A';
    return s;
}
std::string canonical(std::string s) {
    bool upper = true;
    for (char& ch : s) {
        if (upper && ch >= 'a' && ch <= 'z') ch -= 'a'-'A';
        upper = ch == '-';
    }
    return s;
}
bool hopByHop(const std::string& name) {
    return name == "connection" || name == "proxy-connection" || name == "keep-alive" ||
           name == "transfer-encoding" || name == "upgrade" || name == "te" ||
           name == "trailer";
}
bool validPath(const std::string& path) {
    if (path.empty() || path.front() != '/' || path.size() > 8192) return false;
    for (size_t i = 0; i < path.size(); ++i) {
        unsigned char ch = path[i];
        if (ch <= 32 || ch >= 127 || ch == '#') return false;
        if (ch == '%') {
            if (i+2 >= path.size()) return false;
            auto digit = [](char c)->int {
                if (c >= '0' && c <= '9') return c-'0';
                if (c >= 'a' && c <= 'f') return c-'a'+10;
                if (c >= 'A' && c <= 'F') return c-'A'+10;
                return -1;
            };
            int a = digit(path[i+1]), b = digit(path[i+2]);
            if (a < 0 || b < 0 || a*16+b < 32 || a*16+b == 127) return false;
            i += 2;
        }
    }
    return true;
}

// The framing library validates HTTP messaging (including pseudo-header ordering
// and declared DATA length). Apply a narrower adapter contract as well: no
// CONNECT/upgrades, no ambiguous framing, no raw control characters.
int makeRequest(const Stream& s, std::string& request, bool& head) {
    if (s.tooLarge) return 413;
    std::string method, path, authority, scheme, host, cookies;
    std::map<std::string,std::string> fields;
    for (const auto& p : s.headers) {
        const auto& n = p.first; const auto& v = p.second;
        if (!headerValue(v)) return 400;
        if (n == ":method") method = v;
        else if (n == ":path") path = v;
        else if (n == ":authority") authority = v;
        else if (n == ":scheme") scheme = v;
        else if (!headerName(n)) return 400;
        else if (n == "cookie") { if (!cookies.empty()) cookies += "; "; cookies += v; }
        else if (n == "host") { if (!host.empty()) return 400; host = v; }
        else if (n == "te" && lower(v) == "trailers") continue;
        else if (hopByHop(n) || n.compare(0,14,"sec-websocket-") == 0) return 400;
        else if (!fields.emplace(n,v).second) return 400;
    }
    head = method == "HEAD";
    if (head) method = "GET";
    if (method != "GET" && method != "POST" && method != "PUT" && method != "PATCH" &&
        method != "DELETE" && method != "OPTIONS" && method != "UPDATE") return 501;
    if (scheme != "https" || !validPath(path) || (host.empty() && authority.empty()) ||
        (!host.empty() && !authority.empty() && host != authority)) return 400;
    auto contentLength = fields.find("content-length");
    if (contentLength != fields.end()) {
        size_t n = 0;
        if (contentLength->second.empty()) return 400;
        for (unsigned char ch : contentLength->second) {
            if (ch < '0' || ch > '9' || n > (maxRequestBuffers - (ch-'0'))/10) return 400;
            n = n*10 + ch-'0';
        }
        if (n != s.body.size()) return 400;
        fields.erase(contentLength);
    }
    request.reserve(s.headerBytes + 128);
    request = method + " " + path + " HTTP/1.0\r\nConnection: close\r\nHost: " +
              (host.empty() ? authority : host) + "\r\n";
    if (!cookies.empty()) request += "Cookie: " + cookies + "\r\n";
    for (const auto& p : fields) {
        // The legacy Basic scheme parser uses a case-sensitive prefix.
        std::string v = p.second;
        if (p.first == "authorization" && v.size() >= 6 && lower(v.substr(0,6)) == "basic ")
            v.replace(0,6,"Basic ");
        request += canonical(p.first) + ": " + v + "\r\n";
    }
    request += "Content-Length: " + std::to_string(s.body.size()) + "\r\n\r\n";
    return 0;
}

/** @brief Translate legacy response headers into HTTP fields and body offset. */
bool parseResponse(Stream& s, Headers& out, bool head) {
    const auto& r = s.response.wire;
    const size_t first = r.find("\r\n"), end = r.find("\r\n\r\n");
    if (first == std::string::npos || end == std::string::npos || first > end ||
        end > maxHeaders || first < 12 || r.compare(0,9,"HTTP/1.1 ") != 0 ||
        r[9] < '2' || r[9] > '5' || r[10] < '0' || r[10] > '9' || r[11] < '0' || r[11] > '9')
        return false;
    std::string status = r.substr(9,3);
    out.emplace_back(":status",status);
    for (size_t pos = first+2; pos < end;) {
        size_t next = r.find("\r\n",pos);
        if (next == std::string::npos || next > end) return false;
        size_t colon = r.find(':',pos);
        if (colon >= next) return false;
        std::string name = lower(r.substr(pos,colon-pos));
        size_t start = colon+1;
        while (start < next && (r[start]==' ' || r[start]=='\t')) ++start;
        std::string value = r.substr(start,next-start);
        if (!headerName(name) || !headerValue(value)) return false;
        if (name == "connection" && lower(value) != "close" && lower(value) != "keep-alive")
            return false; // Do not leak connection-nominated custom fields.
        if (!hopByHop(name) && name != "content-length") out.emplace_back(name,value);
        pos = next+2;
    }
    s.sendOffset = end+4;
    size_t size = s.response.size() - s.sendOffset;
    if (status == "204" || status == "304") s.sendOffset = s.response.size();
    else {
        out.emplace_back("content-length",std::to_string(size));
        if (head) s.sendOffset = s.response.size();
    }
    return out.size() <= maxHeaderFields;
}

}
