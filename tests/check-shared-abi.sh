#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-only
# Linux/ELF smoke test. Optionally supply the previous installation prefix.
set -eu
export LC_ALL=C
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
prefix=$(cd "${1:?usage: check-shared-abi.sh PREFIX [OLD_PREFIX]}" && pwd)
version=$(cat "$root/ABI_VERSION")
soname=libnavajo.so.${version%%.*}
lib=$prefix/lib
test -f "$lib/libnavajo.so.$version"
test "$(readlink "$lib/$soname")" = "libnavajo.so.$version"
test "$(readlink "$lib/libnavajo.so")" = "$soname"
readelf -d "$lib/libnavajo.so" | grep -F '(SONAME)' | grep -F "[$soname]"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/new.cc" <<'CPP'
#include <libnavajo/Multipart.hh>
int main() {
    navajo::MultipartForm form;
    return form.find("missing") != nullptr;
}
CPP
"${CXX:-c++}" -std=c++11 -I"$prefix/include" "$tmp/new.cc" -L"$lib" -lnavajo -o "$tmp/new"
readelf -d "$tmp/new" | grep -F '(NEEDED)' | grep -F "[$soname]"
LD_LIBRARY_PATH="$lib" "$tmp/new"
echo "OK: installed headers and ABI ${version%%.*} client"

if [ "$#" -gt 1 ]; then
    old=$(cd "$2" && pwd)
    cat > "$tmp/old.cc" <<'CPP'
#include <MPFDParser/Parser.h>
int main() {
    MPFD::Parser parser;
    return !parser.GetFieldsMap().empty();
}
CPP
    "${CXX:-c++}" -std=c++11 -I"$old/include" "$tmp/old.cc" -L"$old/lib" -lnavajo -o "$tmp/old"
    readelf -d "$tmp/old" | grep -F '(NEEDED)' | grep -F '[libnavajo.so.2]'
    mkdir "$tmp/runtime"
    cp -L "$old/lib/libnavajo.so.2" "$tmp/runtime/libnavajo.so.2"
    cp -L "$lib/$soname" "$tmp/runtime/$soname"
    for client in old new; do
        LD_LIBRARY_PATH="$tmp/runtime" "$tmp/$client"
    done
    echo "OK: both clients ran with both runtimes in one directory"
fi
