#!/usr/bin/env python3
"""Test the compiled demo on an unused port, with certificate validation."""
import json
from pathlib import Path
import socket
import subprocess as sp
import time

root = Path(__file__).resolve().parent
features = sp.check_output(['curl','-V'], text=True).split()
if 'HTTP3' not in features:
    raise SystemExit('curl -V must list HTTP3. No fallback allowed.')
with socket.socket() as tcp, socket.socket(type=socket.SOCK_DGRAM) as udp:
    tcp.bind(('127.0.0.1',0))
    port = tcp.getsockname()[1]
    udp.bind(('127.0.0.1',port))
base = f'https://127.0.0.1:{port}'
proc = sp.Popen(['./example', str(port), '--advertise'], cwd=root, stdout=sp.DEVNULL)
def call(version, path, *args, data=None, status=200):
    flag = {'3':'--http3-only','2':'--http2','1.1':'--http1.1'}[version]
    command = ['curl','-q',flag,'--noproxy','*','--cacert','.tls/cert.pem',
               '-sS','--max-time','6','-w','\\n%{http_version} %{http_code}',*args,base+path]
    response = sp.check_output(command, cwd=root,input=data)
    body, result = response.rsplit(b'\n',1)
    if result != f'{version} {status}'.encode():
        raise RuntimeError(f'{path}: expected HTTP/{version} {status}, got {result!r}')
    print(f'HTTP/{version} {status} {path} ({len(body)} bytes)')
    return body

try:
    for _ in range(100):
        if proc.poll() is not None:
            raise RuntimeError('Server exited at startup')
        try:
            with socket.create_connection(('127.0.0.1',port),.1): break
        except OSError:
            time.sleep(.025)
    else:
        raise RuntimeError('Server not ready')
    first = json.loads(call('3','/api/info'))
    if first['http3'] is not True: raise RuntimeError('Missing HTTP/3 capability')
    versions = ['1.1']
    if first['http2'] and 'HTTP2' in features: versions.append('2')
    elif first['http2']: print('HTTP/2 skipped: curl lacks HTTP2')
    for version in versions:
        info = json.loads(call(version,'/api/info'))
        if info['request'] <= first['request']: raise RuntimeError('Counter mismatch')
    headers = call('1.1','/','-D','-').split(b'\r\n\r\n',1)[0].lower()
    if f'alt-svc: h3=":{port}"; ma=30'.encode() not in headers:
        raise RuntimeError('Missing Alt-Svc')
    if call('3','/') != (root/'index.html').read_bytes(): raise RuntimeError('Page mismatch')
    data = bytes(range(256))*1024
    echo = call('3','/api/echo','-H','Content-Type: application/octet-stream',
                '--data-binary','@-',data=data)
    if echo != data: raise RuntimeError('Binary echo mismatch')
    call('3','/api/echo',status=405)
    call('3','/missing',status=404)
finally:
    if proc.poll() is None:
        proc.terminate()
        try: proc.wait(timeout=5)
        except sp.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise
    if proc.returncode: raise RuntimeError(f'Server exited with code {proc.returncode}')
print('PASS: HTTP/3, certificate, TCP fallback, Alt-Svc, binary echo and shutdown')
