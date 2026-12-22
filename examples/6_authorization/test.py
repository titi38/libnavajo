"""Exercise the HTTPS demo with local keys and an ephemeral port."""
import json
import socket
import subprocess
import time

from client import connect, issue, request


def check(resource, token, expected, error=None):
    status, challenge, body = request(conn, resource, token)
    print(resource, status, challenge or body)
    if status != expected:
        raise RuntimeError(f"Expected {expected}, received {status}")
    if status == 200:
        if json.loads(body) != {"resource": resource, "access": "granted"}:
            raise RuntimeError("Unexpected response body")
    elif not challenge or not challenge.startswith("Bearer ") or (error and error not in challenge):
        raise RuntimeError("Unexpected Bearer challenge")


with socket.socket() as sock:
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
conn = connect(port)
server = subprocess.Popen(["./authorization-demo", str(port)])
try:
    for attempt in range(100):
        if server.poll() is not None:
            raise RuntimeError("Demo exited during startup")
        try:
            conn.connect()
            break
        except ConnectionRefusedError:
            time.sleep(0.05)
    else:
        raise TimeoutError("Demo did not start")

    check("profile", None, 401)
    reader = issue("reader")
    check("profile", reader, 200)
    check("admin", reader, 403, "insufficient_scope")
    admin = issue("admin")
    check("admin", admin, 200)
    check("profile", admin, 200)
    check("profile", None, 401)
    short = issue("reader", ttl=3)
    check("profile", short, 200)
    conn.close()
    time.sleep(3.1)
    check("profile", short, 401, "invalid_token")
finally:
    conn.close()
    server.terminate()
    try:
        server.wait(timeout=5)
    except subprocess.TimeoutExpired:
        server.kill()
        server.wait()
        raise
