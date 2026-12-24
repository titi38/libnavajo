"""Issue a short-lived demo JWT and use it only on the local HTTPS server."""
import argparse
import http.client
from pathlib import Path
import ssl
import time

import jwt

KEYS = Path(__file__).resolve().parent / ".demo"
SCOPES = {"reader": "profile:read", "admin": "profile:read admin:read"}


def issue(role, ttl=120):
    now = int(time.time())
    claims = dict(iss="navajo-demo", aud="example-6", sub=role,
                  iat=now, exp=now + ttl, scope=SCOPES[role])
    return jwt.encode(claims, (KEYS / "issuer.pem").read_bytes(), algorithm="RS256")


def connect(port):
    context = ssl.create_default_context(cafile=str(KEYS / "cert.pem"))
    return http.client.HTTPSConnection("127.0.0.1", port, context=context, timeout=5)


def request(conn, resource, token=None):
    headers = {"Authorization": "Bearer " + token} if token else {}
    conn.request("GET", "/api/" + resource, headers=headers)
    reply = conn.getresponse()
    return reply.status, reply.getheader("WWW-Authenticate"), reply.read().decode()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("role", choices=["none", *SCOPES])
    parser.add_argument("resource", choices=["profile", "admin"])
    parser.add_argument("--port", type=int, default=8446)
    args = parser.parse_args()
    connection = connect(args.port)
    try:
        status, challenge, body = request(connection, args.resource,
                                          None if args.role == "none" else issue(args.role))
        print("HTTP", status)
        if challenge:
            print("WWW-Authenticate:", challenge)
        if body:
            print(body)
    finally:
        connection.close()
