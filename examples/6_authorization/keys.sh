#!/bin/sh
# Local test credential only. Keep the key outside the web root.
set -eu
umask 077
mkdir -p .demo
if [ -s .demo/server.pem ] && [ -s .demo/cert.pem ] &&
   openssl x509 -in .demo/cert.pem -checkend 3600 -noout >/dev/null 2>&1 &&
   openssl x509 -in .demo/server.pem -outform PEM | cmp -s - .demo/cert.pem; then
    true
else
    # Generate a TLS certificate distinct from the JWT key.
    tmp=$(mktemp -d .demo/generate.XXXXXXXX)
    trap 'rm -rf "$tmp"' EXIT
    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 7 \
        -subj '/CN=localhost' -addext 'subjectAltName=IP:127.0.0.1,DNS:localhost' \
        -addext 'extendedKeyUsage=serverAuth' -keyout "$tmp/key" -out "$tmp/cert"
    cat "$tmp/cert" "$tmp/key" > "$tmp/server"
    mv "$tmp/server" .demo/server.pem
    mv "$tmp/cert" .demo/cert.pem
    echo "Generated a local test certificate in .demo/"
fi
if [ ! -s .demo/issuer.pem ]; then
    key=$(mktemp .demo/issuer.XXXXXXXX)
    openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out "$key" 2>/dev/null
    mv "$key" .demo/issuer.pem
fi
openssl pkey -in .demo/issuer.pem -pubout -out .demo/verify.pem
