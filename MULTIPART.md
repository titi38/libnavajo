# Native multipart forms in libNavajo 2.4

The C++11 reader handles multipart/form-data in the common request path.
See [RFC 7578](https://www.rfc-editor.org/rfc/rfc7578) and
[RFC 2046 section 5.1](https://www.rfc-editor.org/rfc/rfc2046#section-5.1).
The new implementation uses LGPL-3.0-only. The former MPFDParser implementation
and its public headers are removed, with no change to their historical license.

## Public headers and license

Use `#include <libnavajo/libnavajo.hh>` for the server API or include
`<libnavajo/Multipart.hh>` directly for `navajo::MultipartForm` and
`navajo::MultipartPart`. CMake installs both public headers under
`<prefix>/include/libnavajo/`. The decoder in `src/MultipartReader.hh`
is private and is excluded from installation.

The public multipart header, private decoder header and implementation in
`src/Multipart.cc` carry the SPDX identifier `LGPL-3.0-only`. See the
[license text](https://github.com/titi38/libnavajo/blob/master/LICENSE).

## In a DynamicPage callback

```cpp
if (const auto* form = request->getMultipart()) {
    for (const auto* part : form->parts()) {
        if (part->isFile()) {
            // Read part->path() or copy to a destination chosen by the application.
            // part->filename() and part->contentType() come from the client.
        } else {
            // part->name() and part->text() preserve field order and raw bytes.
        }
    }
}
```

Use `request->getUploadedFile("file")` for the first upload under that name,
or `request->getUploadedFiles()` for all uploads in submission order. A missing
file returns nullptr. See examples/5_multipart for an application copy.
Never keep part pointers or rely on temporary paths after the callback returns.
Use a trusted upload directory and choose a destination independently of the
client filename. Temporary files are created with mkstemp and unlinked on
request cleanup, including interrupted requests.

## Reading uploads

For a single upload, open the server-generated path during the callback.
For a multi-file form, the following example counts all uploaded bytes,
including several files submitted under the same name.

```cpp
// Include <fstream> in the application.
if (const auto* upload = request->getUploadedFile("file")) {
    std::ifstream input(upload->path(), std::ios::binary);
    if (!input) return false;
    // Process the file here while the request owns the temporary path.
}

std::size_t total = 0;
for (const auto* upload : request->getUploadedFiles())
    total += upload->size();
return fromString(std::to_string(total), response);
```

## Behavior and limits

- A part with a filename parameter, including an empty filename, goes to disk.
  Parts without that parameter are treated as byte strings. No charset
  conversion, nested multipart parsing or Content-Transfer-Encoding decoding.
- Limits per request are 256 parts, 256 KiB combined part headers and
  1 MiB combined text. The default per-part header and delimiter padding limit
  is 20 KiB. The existing setMutipartMaxCollectedDataLength spelling is retained.
  Nonpositive values select the 256 KiB upper bound.
- The configured HTTP body limit still applies. HTTP/1.1 uses incremental
  reads. The HTTP/2 and HTTP/3 adapters still buffer bodies before dispatch.
- Missing closing delimiters and malformed form data yield 400, exceeded
  parser limits yield 413, and temporary file I/O failures yield 500.
  The connection can close before a client has sent its entire body.

## Migration and ABI

Rebuild all consumers. Some source-level read access remains via
getMPFDparser(), GetField(), GetFieldsMap() and the read methods in
include/libnavajo/Multipart.hh. The legacy map keeps the first entry for a
name. Use parts() for duplicates. Remove direct MPFDParser includes and
migrate custom parser construction, memory storage and mutation calls.
The old MPFD symbols are gone. Release 2.4 uses SONAME `libnavajo.so.3`.
Keep the ABI 2 runtime installed until all applications and plugins using it
are rebuilt and restarted. Never point a .so.2 symlink at .so.3. Avoid mixing
objects from the two C++ ABIs within the same process.

Use a separate prefix for the new headers, development symlink and static archive.
A clean build prevents cached library paths from selecting old headers or binaries.

```sh
cmake -S . -B build-abi3
cmake --build build-abi3 --parallel
cmake --install build-abi3 --prefix "$PWD/build-abi3/stage"
sh tests/check-shared-abi.sh "$PWD/build-abi3/stage"
```

On Linux the test checks ELF SONAME and NEEDED entries and runs an installed
client. Pass a second prefix containing the old include/MPFDParser and lib/
to test both clients against a shared runtime directory.

For maintainers, bump the first component of ABI_VERSION and reset the other
two on an incompatible change. Increment the second for compatible API additions
or the third for implementation updates, resetting the third on minor changes.
Review binary compatibility independently of release and package versions.

## Local performance measurement

A local Linux microbenchmark fed eight 8 MiB files in 8 KiB chunks per run
to each parser, alternating the execution order over ten runs per parser.
Each run included temporary file creation, writes, size checks and cleanup.
The median for 64 MiB was 112.77 ms with MPFDParser and 32.06 ms with the
native reader. The test excluded sockets, TLS and application handling.
The filesystem and cache affect these timings. Measure end-to-end throughput
on the target system before extrapolating.

## Tests

```sh
tests/run-multipart-native.sh
cmake -S . -B build-multipart
cmake --build build-multipart --parallel
python3 tests/test_multipart_loopback.py build-multipart
```

For the optional protocols enable LIBNAVAJO_HTTP2 and LIBNAVAJO_HTTP3 and run
the corresponding tests/test_http2_loopback.py and tests/test_http3_loopback.py
with the same build directory and a curl supporting those protocols.
