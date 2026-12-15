#!/usr/bin/env python3
"""Integration checks against a freshly built libnavajo on loopback.
Usage: python3 tests/test_security_limits_network.py build-security
Requires g++, openssl, Python websocket-client, and a CMake build with
stock size defaults. No installed copy of libnavajo is used.
"""
import http.client
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import websocket

ROOT = Path(__file__).resolve().parents[1]
BUILD = Path(sys.argv[1] if len(sys.argv) > 1 else 'build-security').resolve()
LIB = BUILD / 'lib'


def run(executable, cert, tls):
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        port = sock.getsockname()[1]
    command = [str(executable), str(port)] + ([str(cert)] if tls else [])
    with subprocess.Popen(command, stdout=subprocess.DEVNULL) as process:
        try:
            def conn():
                if tls:
                    return http.client.HTTPSConnection('127.0.0.1', port, timeout=3,
                        context=ssl._create_unverified_context())
                return http.client.HTTPConnection('127.0.0.1', port, timeout=3)

            def req(method, path, body=None, expect=200, expected=None):
                c = conn()
                try:
                    c.request(method, path, body=body, headers={'Connection': 'close',
                        'Content-Type': 'application/octet-stream'})
                    r = c.getresponse()
                    data = r.read()
                    assert r.status == expect, (r.status, data)
                    assert expected is None or data == expected, (data, expected)
                finally:
                    c.close()

            for _ in range(50):
                try:
                    req('GET', '/p')
                    break
                except OSError:
                    if process.poll() is not None:
                        raise RuntimeError('Test server exited unexpectedly')
                    time.sleep(.1)
            else:
                raise RuntimeError('Test server not ready')
            req('POST', '/p', b'a\x00b', 200, b'3')
            req('POST', '/p', b'abcd', 413)
            req('GET', '/limit')
            req('POST', '/p', b'abcde', 200, b'5')
            req('POST', '/p', b'abcdef', 413)
            url = ('wss' if tls else 'ws') + f'://127.0.0.1:{port}'

            def ws(path):
                return websocket.create_connection(url + path, timeout=3,
                    sslopt={'cert_reqs': ssl.CERT_NONE} if tls else {})

            w = ws('/ws')
            try:
                w.send('abc')
                assert w.recv() == 'abc'
                w.send('abcd')
                try:
                    assert w.recv() == '', 'Oversized message accepted'
                except websocket.WebSocketConnectionClosedException:
                    pass
            finally:
                w.close()
            w = ws('/ws2')
            try:
                w.send('abcde')
                assert w.recv() == 'abcde'
            finally:
                w.close()
            req('GET', '/p')
            assert process.poll() is None
            print(('HTTPS/WSS' if tls else 'HTTP/WS') + ': OK')
        finally:
            if process.poll() is None:
                process.kill()
            process.wait()


with tempfile.TemporaryDirectory(prefix='libnavajo-network-test-') as tmp:
    tmp = Path(tmp)
    exe = tmp / 'server'
    subprocess.run(['g++', '-std=c++11', '-DLINUX', '-I' + str(ROOT / 'include'),
        str(ROOT / 'tests/security_limits_server.cc'), '-L' + str(LIB),
        '-Wl,-rpath,' + str(LIB), '-lnavajo', '-lssl', '-lcrypto', '-lz', '-pthread',
        '-o', str(exe)], check=True)
    key, cert, pem = tmp / 'key.pem', tmp / 'cert.pem', tmp / 'server.pem'
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
        '-days', '1', '-subj', '/CN=localhost', '-keyout', str(key), '-out', str(cert)],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    pem.write_bytes(key.read_bytes() + cert.read_bytes())
    run(exe, pem, False)
    run(exe, pem, True)
