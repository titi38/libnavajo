#!/bin/sh
# Local test credential only. Keep the key outside the web root.
set -eu
umask 077
mkdir -p .tls
if [ -s .tls/server.pem ] && [ -s .tls/cert.pem ] &&
   openssl x509 -in .tls/cert.pem -checkend 3600 -noout >/dev/null 2>&1 &&
   openssl x509 -in .tls/server.pem -outform PEM | cmp -s - .tls/cert.pem; then
    exit 0
fi
tmp=$(mktemp -d .tls/generate.XXXXXXXX)
trap 'rm -rf "$tmp"' EXIT
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 7 \
    -subj '/CN=localhost' -addext 'subjectAltName=IP:127.0.0.1,DNS:localhost' \
    -addext 'extendedKeyUsage=serverAuth' -keyout "$tmp/key" -out "$tmp/cert"
cat "$tmp/cert" "$tmp/key" > "$tmp/server"
mv "$tmp/server" .tls/server.pem
mv "$tmp/cert" .tls/cert.pem
echo "Generated a local test certificate in .tls/"
