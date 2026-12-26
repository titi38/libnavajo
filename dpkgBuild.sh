#!/bin/sh
# Local binary packages for native Debian/Ubuntu builds. No system installation.
set -eu
cd "$(dirname "$0")"
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
arch=$(dpkg --print-architecture)
triplet=$(dpkg-architecture -qDEB_HOST_MULTIARCH)
build=$work/build
cmake -S . -B "$build" "$@"
cmake --build "$build" --parallel "${JOBS:-4}"
if command -v doxygen >/dev/null 2>&1; then
    cmake --build "$build" --target doc
fi
cmake --install "$build" --prefix "$work/stage"
abi=$(cat ABI_VERSION)
major=${abi%%.*}
runtime=libnavajo$major
soname=libnavajo.so.$major
version="$(sed 's/-/~/' "$build/libnavajo-release.txt")-$(cat PACKAGE_RELEASE)"
dpkg --validate-version "$version"
sh tests/check-shared-abi.sh "$work/stage"

# Only the versioned runtime can coexist with the old all-in-one package.
# The development files, linker symlink and precompiler have unversioned paths.
cd "$work"
libdir=usr/lib/$triplet
rt=debian/$runtime
dev=debian/libnavajo-dev
mkdir -p "$rt/$libdir" "$dev/$libdir" "$rt/DEBIAN" "$dev/DEBIAN"
mv "stage/lib/libnavajo.so.$abi" "stage/lib/$soname" "$rt/$libdir/"
mv stage/lib/libnavajo.so stage/lib/libnavajo.a "$dev/$libdir/"
mv stage/include stage/bin "$dev/usr/"

cat >debian/control <<EOF_SOURCE
Source: libnavajo
Section: libs
Priority: optional
Maintainer: Thierry DESCOMBES <thierry.descombes@gmail.com>

Package: $runtime
Architecture: any
Description: libNavajo runtime

Package: libnavajo-dev
Architecture: any
Description: libNavajo development files
EOF_SOURCE

# Resolve dependencies using the build host's package database. Fail closed
# when the host cannot identify a linked library.
dependencies() {
    output=$(dpkg-shlibdeps -O "$1") || return 1
    deps=$(printf '%s\n' "$output" | sed -n 's/^shlibs:Depends=//p')
    test -n "$deps" || return 1
    printf '%s' "$deps"
}
runtime_deps=$(dependencies "$rt/$libdir/libnavajo.so.$abi")
tool_deps=$(dependencies "$dev/usr/bin/navajoPrecompiler")
dev_deps="libssl-dev, zlib1g-dev"
if grep -q '^LIBNAVAJO_HTTP2:BOOL=ON$' "$build/CMakeCache.txt"; then
    dev_deps="$dev_deps, libnghttp2-dev"
fi
if grep -q '^LIBNAVAJO_HTTP3:BOOL=ON$' "$build/CMakeCache.txt"; then
    dev_deps="$dev_deps, libnghttp3-dev"
fi
cat >"$rt/DEBIAN/control" <<EOF_RT
Package: $runtime
Section: libs
Priority: optional
Maintainer: Thierry DESCOMBES <thierry.descombes@gmail.com>
Architecture: $arch
Depends: $runtime_deps
Version: $version
Description: Embedded C++ HTTP server - shared library (ABI $major)
EOF_RT
printf 'libnavajo %s %s (>= %s)\n' "$major" "$runtime" "$version" > "$rt/DEBIAN/shlibs"
echo 'activate-noawait ldconfig' > "$rt/DEBIAN/triggers"
cat >"$dev/DEBIAN/control" <<EOF_DEV
Package: libnavajo-dev
Section: libdevel
Priority: optional
Maintainer: Thierry DESCOMBES <thierry.descombes@gmail.com>
Architecture: $arch
Depends: $runtime (= $version), $dev_deps, $tool_deps
Conflicts: libnavajo
Version: $version
Description: Embedded C++ HTTP server - headers, static library and precompiler
EOF_DEV
for package in "$runtime" libnavajo-dev; do
    dir=debian/$package
    install -Dm644 "$root/LICENSE" "$dir/usr/share/doc/$package/copyright"
    dpkg-deb --root-owner-group --build "$dir" "$root/${package}_${version}_${arch}.deb"
done
