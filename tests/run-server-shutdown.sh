#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
build=$(realpath "${1:-cmake-build}")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=localhost \
    -keyout "$tmp/key" -out "$tmp/cert" 2>/dev/null
cat "$tmp/key" "$tmp/cert" >"$tmp/server.pem"
port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])')
flags=(-std=c++11 -DLINUX -Iinclude -pthread -g)
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=(-fsanitize=address,undefined -no-pie -fno-omit-frame-pointer)
fi
"${CXX:-g++}" "${flags[@]}" tests/server_shutdown.cc -L"$build/lib" \
    -Wl,-rpath,"$build/lib" -lnavajo -lssl -lcrypto -lz -o "$tmp/test"
LD_LIBRARY_PATH="$build/lib:${LD_LIBRARY_PATH:-}" timeout 30 "$tmp/test" "$port" "$tmp/server.pem"
