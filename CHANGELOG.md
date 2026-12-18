## [2.0.1] - Unreleased

- Join the HTTP pool and listener before returning from stopService on a control thread.
- Coordinate concurrent wait/stop, interrupt blocked clients, drain the accept queue and close endpoints before TLS cleanup.
- Block termination signals and use sigwait in examples. Run tests/run-server-shutdown.sh against the build directory.
- Rebuild consumers including ZNeTS to replace the old inline lifecycle methods. Keep repositories and endpoints alive through stopService. Call wait and stopService outside callbacks and signal handlers.

## [2.0.0] - Unreleased

- Validate HTTP Content-Length and bound incoming request bodies (64 MiB by default).
- Correct binary TLS body reads and bound incoming WebSocket messages including fragments (16 MiB by default).
- Add per-server and per-endpoint size limit setters and getters; zero permits only empty data bodies/messages.
- ABI change: SONAME 2; rebuild applications against the new headers and library.

## [1.8.0] - 2026-05-11

### Added
- WebSocket RFC6455 compliance (v13)
- Fragmentation support
- Upload size limits

### Fixed
- WebSocket handshake (Sec-WebSocket-Accept)
- Memory leaks and double free issues
- Logger thread-safety issues
- HTTP header parsing bugs

### Improved
- Multipart handling (nginx-based parser)
- LocalRepository security and limits
- Logging robustness
- General C++ modernization
