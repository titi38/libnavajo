// SPDX-License-Identifier: LGPL-3.0-only
// Incremental multipart/form-data decoder (RFC 7578 and RFC 2046 section 5.1).
#include "MultipartReader.hh"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace navajo {
MultipartPart::~MultipartPart() {
    if (!path_.empty()) ::unlink(path_.c_str());
}

MultipartForm::Parts MultipartForm::parts(bool filesOnly) const {
    Parts result;
    for (const auto& entry : entries_)
        if (!filesOnly || entry->isFile()) result.push_back(entry.get());
    return result;
}

const MultipartPart* MultipartForm::find(const std::string& name, bool filesOnly) const {
    for (const auto& entry : entries_)
        if (entry->name() == name && (!filesOnly || entry->isFile())) return entry.get();
    return nullptr;
}

MultipartPart* MultipartForm::GetField(const std::string& name) {
    for (const auto& entry : entries_)
        if (entry->name() == name) return entry.get();
    return nullptr;
}

std::map<std::string, MultipartPart*> MultipartForm::GetFieldsMap() {
    std::map<std::string, MultipartPart*> result;
    for (const auto& entry : entries_) result.emplace(entry->name(), entry.get());
    return result;
}

namespace {
using Error = MultipartReader::Error;
using Parameters = std::map<std::string, std::string>;
const std::size_t maxParts = 256, maxMetadata = 256 * 1024, maxText = 1024 * 1024;
bool space(char c) { return c == ' ' || c == '\t'; }
std::string trim(const std::string& s) {
    const auto start = s.find_first_not_of(" \t");
    return start == std::string::npos ? "" : s.substr(start, s.find_last_not_of(" \t") - start + 1);
}
std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}
void checkValue(const std::string& value) {
    for (unsigned char c : value)
        if ((c < 32 && c != '\t') || c == 127) throw Error{400};
}

// A quoted parameter can contain semicolons and quoted pairs. Preserve UTF-8 bytes.
Parameters parameters(const std::string& s, const char* expected) {
    checkValue(s);
    auto pos = s.find(';');
    if (lower(trim(s.substr(0, pos))) != expected) throw Error{400};
    Parameters result;
    while (pos < s.size()) {
        if (s[pos++] != ';') throw Error{400};
        while (pos < s.size() && space(s[pos])) ++pos;
        if (pos == s.size()) break;
        const auto eq = s.find_first_of("=;", pos);
        if (eq == std::string::npos || s[eq] != '=') throw Error{400};
        const auto key = lower(trim(s.substr(pos, eq - pos)));
        pos = eq + 1;
        while (pos < s.size() && space(s[pos])) ++pos;
        std::string value;
        if (pos < s.size() && s[pos] == '"') {
            ++pos;
            while (pos < s.size() && s[pos] != '"') {
                if (s[pos] == '\\' && ++pos == s.size()) throw Error{400};
                value += s[pos++];
            }
            if (pos == s.size()) throw Error{400};
            ++pos;
            while (pos < s.size() && space(s[pos])) ++pos;
        } else {
            const auto end = s.find(';', pos);
            value = trim(s.substr(pos, end - pos));
            pos = end;
        }
        if (key.empty() || !result.emplace(key, value).second) throw Error{400};
    }
    return result;
}
}

MultipartReader::MultipartReader(const std::string& type, const std::string& directory, long limit)
    : directory_(directory), headerLimit_(limit > 0 ? std::min<std::size_t>(limit, maxMetadata) : maxMetadata) {
    auto params = parameters(type, "multipart/form-data");
    const auto& boundary = params["boundary"];
    if (boundary.empty() || boundary.size() > 70 || boundary.back() == ' ' ||
        boundary.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                                   "0123456789'()+_,-./:=? ") != std::string::npos) throw Error{400};
    // A synthetic CRLF lets the first delimiter use the same matcher as later ones.
    marker_ = "\r\n--" + boundary;
}

MultipartReader::~MultipartReader() {
    if (fd_ >= 0) ::close(fd_);
}

void MultipartReader::openPart(const std::string& headers) {
    if (form_.entries_.size() >= maxParts || headers.size() > maxMetadata - metadata_)
        throw Error{413};
    metadata_ += headers.size();
    std::unique_ptr<MultipartPart> part(new MultipartPart);
    bool disposition = false;
    for (std::size_t pos = 0; pos < headers.size();) {
        const auto end = headers.find("\r\n", pos);
        const auto line = headers.substr(pos, end - pos);
        checkValue(line);
        const auto colon = line.find(':');
        if (colon == 0 || colon == std::string::npos) throw Error{400};
        const auto key = lower(line.substr(0, colon));
        const auto value = trim(line.substr(colon + 1));
        if (key == "content-disposition") {
            if (disposition) throw Error{400};
            disposition = true;
            auto params = parameters(value, "form-data");
            if (!params.count("name")) throw Error{400};
            part->key_ = params["name"];
            part->file_ = params.count("filename") != 0;
            if (part->file_) part->filename_ = params["filename"];
        } else if (key == "content-type") part->mime_ = value;
        if (end == std::string::npos) break;
        pos = end + 2;
    }
    if (!disposition) throw Error{400};
    if (part->file_) {
        // Never use client-provided filenames for disk access.
        if (directory_.empty() || directory_.find('\0') != std::string::npos) throw Error{500};
        std::string path = directory_ + "/navajo-XXXXXX";
        fd_ = ::mkstemp(&path[0]);
        if (fd_ < 0) throw Error{500};
        part->path_.swap(path);
        if (::fcntl(fd_, F_SETFD, FD_CLOEXEC) < 0) throw Error{500};
    }
    form_.entries_.push_back(std::move(part));
}

void MultipartReader::writePart(const char* data, std::size_t n) {
    if (phase_ == Phase::preamble || !n) return;
    auto& part = *form_.entries_.back();
    part.size_ += n;
    if (fd_ < 0) {
        if (n > maxText - textBytes_) throw Error{413};
        textBytes_ += n;
        part.value_.append(data, n);
        return;
    }
    while (n) {
        const auto written = ::write(fd_, data, n);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) throw Error{500};
        data += written;
        n -= written;
    }
}

void MultipartReader::closePart() {
    const int fd = fd_;
    fd_ = -1;
    if (fd >= 0 && ::close(fd) != 0) throw Error{500};
}

void MultipartReader::feed(const char* data, std::size_t bytes) {
    while (bytes && phase_ != Phase::done) {
        const auto n = std::min<std::size_t>(bytes, 16384);
        pending_.append(data, n);
        process(false);
        data += n;
        bytes -= n;
    }
}

MultipartForm* MultipartReader::finish() {
    process(true);
    if (phase_ != Phase::done) throw Error{400};
    return &form_;
}

// A boundary is a complete delimiter line, not merely a matching byte sequence.
// Keep an incomplete candidate across reads. On a false match resume searching
// inside the candidate so binary payloads are never truncated or rewritten.
void MultipartReader::process(bool eof) {
    std::size_t cursor = 0;
    while (phase_ != Phase::done) {
        if (phase_ == Phase::headers) {
            const auto end = pending_.find("\r\n\r\n", cursor);
            if (end == std::string::npos) {
                if (pending_.size() - cursor > headerLimit_ + 3) throw Error{413};
                break;
            }
            if (end - cursor > headerLimit_) throw Error{413};
            openPart(pending_.substr(cursor, end - cursor));
            cursor = end + 4;
            phase_ = Phase::body;
        }
        const auto start = pending_.find(marker_, cursor);
        if (start == std::string::npos) {
            const auto remaining = pending_.size() - cursor;
            const auto safe = remaining - std::min(remaining, marker_.size() - 1);
            writePart(pending_.data() + cursor, safe);
            cursor += safe;
            break;
        }
        writePart(pending_.data() + cursor, start - cursor);
        cursor = start;
        auto next = start + marker_.size();
        if (pending_.size() - next < 2) break;
        const bool last = pending_.compare(next, 2, "--") == 0;
        if (last) next += 2;
        const auto beforePadding = next;
        while (next < pending_.size() && space(pending_[next])) ++next;
        if (next - beforePadding > headerLimit_) throw Error{413};
        const bool atEnd = eof && last && next == pending_.size();
        if (!atEnd && pending_.size() - next < 2) break;
        if (!atEnd && pending_.compare(next, 2, "\r\n") != 0) {
            writePart(pending_.data() + cursor, 1);
            ++cursor;
            continue;
        }
        if (phase_ == Phase::preamble && last) throw Error{400};
        closePart();
        if (last) {
            phase_ = Phase::done;
            pending_.clear(); // ignore the optional MIME epilogue
            return;
        }
        cursor = next + 2;
        phase_ = Phase::headers;
    }
    pending_.erase(0, cursor);
}
} // namespace navajo
