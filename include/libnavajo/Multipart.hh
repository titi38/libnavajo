// SPDX-License-Identifier: LGPL-3.0-only
/** @file Multipart.hh
 * @brief Public read access to multipart fields and request-scoped uploads.
 * @copyright Distributed under the GNU Lesser General Public License, version 3 only.
 */
#pragma once
#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace navajo {
class MultipartReader;

/// One form entry. The request owns the entry and its temporary file.
class MultipartPart {
    friend class MultipartReader;
    std::string key_, filename_, mime_, path_, value_;
    std::size_t size_ = 0;
    bool file_ = false;
    MultipartPart() = default;
public:
    ~MultipartPart();
    MultipartPart(const MultipartPart&) = delete;
    MultipartPart& operator=(const MultipartPart&) = delete;

    /// Form field name supplied in Content-Disposition.
    const std::string& name() const { return key_; }
    /// True when the part carries a filename parameter, even an empty one.
    bool isFile() const { return file_; }
    /// Untrusted client metadata. Never use directly as a filesystem path.
    const std::string& filename() const { return filename_; }
    /// Client-provided MIME type, or an empty string if omitted.
    const std::string& contentType() const { return mime_; }
    /// Valid until the request handler returns. Empty for text fields.
    const std::string& path() const { return path_; }
    /// Raw field bytes, including any embedded NUL. Empty for uploads.
    const std::string& text() const { return value_; }
    /// Number of payload bytes, excluding multipart framing.
    std::size_t size() const { return size_; }

    // Source compatibility for applications reading disk-backed uploads.
    enum { TextType = 1, FileType = 2 };
    int GetType() const { return file_ ? FileType : TextType; }
    std::string GetFileName() const { return filename_; }
    std::string GetTempFileName() const { return path_; }
    std::string GetFileMimeType() const { return mime_; }
    std::string GetTextTypeContent() const { return value_; }
    std::size_t GetFileContentSize() const { return size_; }
};

/// Parsed multipart/form-data in wire order, including repeated field names.
class MultipartForm {
    friend class MultipartReader;
    std::vector<std::unique_ptr<MultipartPart>> entries_;
public:
    /// Borrowed pointers in submission order, valid during this request.
    typedef std::vector<const MultipartPart*> Parts;
    /// All fields in submission order, optionally restricted to uploads.
    Parts parts(bool filesOnly = false) const;
    /// First entry with this name, optionally restricted to uploads.
    const MultipartPart* find(const std::string& name, bool filesOnly = false) const;

    /// Legacy read access. For repeated names use parts() instead.
    MultipartPart* GetField(const std::string& name);
    /// Legacy index containing the first occurrence of each name.
    std::map<std::string, MultipartPart*> GetFieldsMap();
};
} // namespace navajo

// Transitional names for consumers of HttpRequest::getMPFDparser().
namespace MPFD {
using Field = navajo::MultipartPart;
using Parser = navajo::MultipartForm;
}
