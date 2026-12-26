// SPDX-License-Identifier: LGPL-3.0-only
#pragma once
#include "libnavajo/Multipart.hh"

namespace navajo {
// Request-local incremental decoder. Only the completed form is exposed to pages.
class MultipartReader {
public:
    MultipartReader(const std::string& contentType, const std::string& directory, long headerLimit);
    ~MultipartReader();
    MultipartReader(const MultipartReader&) = delete;
    MultipartReader& operator=(const MultipartReader&) = delete;
    void feed(const char* data, std::size_t bytes);
    MultipartForm* finish();
    struct Error { int status; };
private:
    enum class Phase { preamble, headers, body, done };
    Phase phase_ = Phase::preamble;
    MultipartForm form_;
    std::string directory_, marker_, pending_ = "\r\n";
    std::size_t headerLimit_, metadata_ = 0, textBytes_ = 0;
    int fd_ = -1;
    void process(bool eof);
    void openPart(const std::string& headers);
    void writePart(const char* data, std::size_t bytes);
    void closePart();
};
}
