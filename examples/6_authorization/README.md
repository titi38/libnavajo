# Example 6 — Bearer authorization over HTTPS

Apply the matching 2.3.0-alpha.1 Bearer patch and rebuild the shared library.
This example uses HTTP/1.1 over TLS. The server uses the IPv4 listener with
a 127.0.0.1/32 access list. Run it on a development machine only.

From the repository root, with the usual libNavajo build dependencies installed:

```sh
sudo apt install openssl pkg-config libjsoncpp-dev python3-venv
cmake -S . -B build-23
cmake --build build-23 -j"$(nproc)"
cd examples/6_authorization
python3 -m venv .venv
. .venv/bin/activate
python3 -m pip install -r requirements.txt
make test
make run
```

Override NAVAJO_BUILD_DIR if needed,
for example `make NAVAJO_BUILD_DIR=../../build test`. The test starts its own
server on a temporary port, checks access and expiration, then stops the server.
The standalone executable is named authorization-demo to leave any old example
binary intact. Stop it with Ctrl+C. For another port use `make run PORT=9446`
and add `--port 9446` to the client commands.

From another terminal in this directory:

```sh
.venv/bin/python client.py none profile    # 401, missing token
.venv/bin/python client.py reader profile  # 200, profile:read
.venv/bin/python client.py reader admin    # 403, insufficient_scope
.venv/bin/python client.py admin admin     # 200, admin:read
```

## How authorization works

The Python client doubles as a local issuer. It signs two-minute RS256 JWTs
with .demo/issuer.pem and verifies the HTTPS certificate using .demo/cert.pem.
Anyone with the signing key can issue either role. Never distribute that key.
The server loads the public verification key and a separate TLS identity.
Run `make keys` to refresh the seven-day test certificate, then restart the
server. The .demo directory is ignored and survives `make clean`.

The C++ server registers three callbacks in example.cc. In jwt_demo.hh,
decode_auth_bearer_token checks the signature, issuer, audience and claim types.
get_expiration supplies the UTC expiry time in seconds since the Unix epoch.
scopes_check matches a complete scope against the requested resource.
The admin role includes both scopes. Each decision applies to one request,
even with HTTP keep-alive. The library serializes the callbacks and verifies
the token again on each request, which costs CPU.

The verifier accepts only this demo's restricted JWT format. For deployed
applications use a maintained JOSE library and a separate trusted issuer.
