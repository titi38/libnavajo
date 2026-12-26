#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-only
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/uploads"
# Supply CXXFLAGS to run the same checks with sanitizers.
"${CXX:-c++}" -std=c++11 -Wall -Wextra ${CXXFLAGS:--O2} -Iinclude -Isrc \
    tests/multipart_native.cc src/Multipart.cc -o "$work/check"
"$work/check" "$work/uploads"
# Includes cleanup after parse errors and destruction during an incomplete form.
rmdir "$work/uploads"
