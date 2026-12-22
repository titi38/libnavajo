#!/usr/bin/env python3
"""Exercise the experimental HTTP/2 adapter on a local TLS server only.
Usage: python3 tests/test_http2_loopback.py BUILD_DIR
Requires g++, openssl and curl built with HTTP/2.
"""
import os
import socket
import subprocess as sp
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = Path(sys.argv[1]).resolve()
LIB = BUILD / 'lib'


def run(tmp, mode):
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        port = sock.getsockname()[1]
    proc = sp.Popen([str(tmp/'server'), str(port), str(tmp/'server.pem'), mode],
                   stdout=sp.DEVNULL)
    url = f'https://127.0.0.1:{port}'
    def curl(path, *args, protocol='--http2'):
        result = sp.run(['curl', protocol, '-ksS', '--max-time', '5', '-w', '\n%{http_version} %{http_code}',
                         *args, url+path], capture_output=True, check=True)
        content, info = result.stdout.rsplit(b'\n',1)
        return content, info.decode()
    try:
        for _ in range(50):
            try:
                with socket.create_connection(('127.0.0.1',port),.1): break
            except OSError:
                if proc.poll() is not None: raise RuntimeError('server exited')
                time.sleep(.1)
        if mode == 'disabled':
            assert curl('/echo?id=7') == (b'echo|7|0|','1.1 200')
            return
        if mode == 'auth':
            assert curl('/echo')[1] == '2 401'
            assert curl('/echo?id=auth','-u','user:pass') == (b'echo|auth|0|user','2 200')
            assert curl('/echo?id=auth','-u','user:pass') == (b'echo|auth|0|user','2 200')
            assert curl('/echo','-u','user:wrong')[1] == '2 401'
            separate = sp.check_output(['curl','--http2','-ksS','--max-time','5','-u','user:pass',
                       '-w','\\n%{http_version} %{http_code}\\n',url+'/echo?id=auth','--next',
                       '--http2','-ksS','--max-time','5','-w','\\n%{http_version} %{http_code}\\n',url+'/echo'])
            assert b'2 200' in separate and b'2 401' in separate, separate
            return
        assert curl('/echo?id=7','-H','X-Example: test') == (b'echo|7|0|test','2 200')
        assert curl('/echo?id=7','-H','X-Example: test',protocol='--http1.1') == (b'echo|7|0|test','1.1 200')
        assert curl('/echo?id=9','-H','Content-Type: application/octet-stream','--data-binary','abcdef') == (b'echo|9|6|','2 200')
        assert curl('/plaintext') == (b'Hello, World!','2 200')
        assert curl('/large') == (b'a'*200000,'2 200')
        binary=bytes(range(256))*1024
        (tmp/'binary').write_bytes(binary)
        assert curl('/binary','-H','Content-Type: application/octet-stream','--data-binary','@'+str(tmp/'binary')) == (binary,'2 200')
        for protocol, version in [('--http2','2'), ('--http1.1','1.1')]:
            assert curl('/multipart','-F','file=@'+str(tmp/'binary'),protocol=protocol) == (binary,version+' 200')
        assert curl('/custom?id=1') == (b'a'*200000+b'1','2 200')
        assert curl('/custom?id=2') == (b'a'*200000+b'2','2 200')
        assert curl('/nonexistent')[1] == '2 404'
        headers,_ = curl('/echo','-I')
        assert b'HTTP/2 200' in headers and b'set-cookie: sample=ok' in headers.lower()
        assert b'date:' in headers.lower() and b'date: date:' not in headers.lower()
        # The HTTP/1.1 and HTTP/2 paths share the response formatter.
        h1, status = curl('/echo', '-D', '-', protocol='--http1.1')
        assert status == '1.1 200' and b'date: date:' not in h1.lower()
        # Send more than the connection budget cumulatively. Each response
        # must release its upload accounting before the next request.
        upload = tmp/'upload'
        upload.write_bytes(bytes(range(256))*4096)
        cmd = ['curl','--http2','-ksS','--max-time','10','-H',
               'Content-Type: application/octet-stream','--data-binary','@'+str(upload),
               '-w','|%{http_version}|%{http_code}|%{num_connects}\\n']
        data = sp.check_output(cmd + [url+'/echo?id=bulk']*10).splitlines()
        assert len(data) == 10 and all(row.startswith(b'echo|bulk|1048576||2|200|') for row in data), data
        assert sum(int(row.rsplit(b'|',1)[1]) for row in data) == 1, data
        # A form stays in the adapter until parsing is complete.
        assert curl('/echo', '-d', 'id=form') == (b'echo|form|0|','2 200')
        assert curl('/large','--compressed') == (b'a'*200000,'2 200')
        # Curl multi uses a previously opened connection for subsequent URLs
        # where possible. Validate independent results on the same origin.
        output = sp.check_output(['curl','--http2','-ksS','--max-time','10','--parallel','--parallel-max','4',
                        '-w','\\n%{http_version} %{http_code} new_connections=%{num_connects}\\n',url+'/echo?id=1',url+'/echo?id=2',
                        url+'/echo?id=3',url+'/echo?id=4'])
        assert output.count(b'2 200') == 4, output
        print('parallel transfers:', output.decode().replace('\n',' '))
        for i in range(1,5): assert f'echo|{i}|0|'.encode() in output, output
    finally:
        proc.terminate(); assert proc.wait(timeout=5) == 0


with tempfile.TemporaryDirectory() as d:
    tmp = Path(d)
    sp.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=localhost',
            '-keyout',str(tmp/'key'),'-out',str(tmp/'cert')], check=True, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
    (tmp/'server.pem').write_bytes((tmp/'key').read_bytes()+(tmp/'cert').read_bytes())
    extra = ['-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie'] if os.environ.get('SANITIZE') == '1' else []
    sp.run(['g++','-std=c++11','-DLINUX','-pthread',*extra,'-I'+str(ROOT/'include'),str(ROOT/'tests/http2_server.cc'),
            '-L'+str(LIB),'-Wl,-rpath,'+str(LIB),'-lnavajo','-lssl','-lcrypto','-lz','-o',str(tmp/'server')],check=True)
    for mode in ('enabled','disabled','auth'):
        run(tmp,mode)
        print(mode+': OK')
