#!/usr/bin/env python3
"""Exercise all three HTTPS protocols using the same port and repository."""
from pathlib import Path
import socket
import subprocess as sp
import sys
import tempfile
import time

root = Path(__file__).resolve().parents[1]
lib = Path(sys.argv[1]).resolve() / 'lib'
if 'HTTP3' not in sp.check_output(['curl','-V'],text=True):
    sys.exit('curl must support HTTP3')
with tempfile.TemporaryDirectory() as d:
    tmp = Path(d)
    sp.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','1',
            '-subj','/CN=localhost','-addext','subjectAltName=IP:127.0.0.1',
            '-keyout',str(tmp/'key'),'-out',str(tmp/'cert')],check=True,stderr=sp.DEVNULL)
    (tmp/'server.pem').write_bytes((tmp/'cert').read_bytes()+(tmp/'key').read_bytes())
    sp.run(['g++','-std=c++11','-DLINUX','-pthread','-I'+str(root/'include'),
            str(root/'tests/http2_server.cc'),'-L'+str(lib),'-Wl,-rpath,'+str(lib),
            '-lnavajo','-lssl','-lcrypto','-lz','-o',str(tmp/'server')],check=True)
    with socket.socket() as tcp, socket.socket(type=socket.SOCK_DGRAM) as udp:
        tcp.bind(('127.0.0.1',0))
        port=tcp.getsockname()[1]
        udp.bind(('127.0.0.1',port))
    url=f'https://127.0.0.1:{port}'
    proc=sp.Popen([str(tmp/'server'),str(port),str(tmp/'server.pem'),'h3'])
    try:
        for i in range(100):
            try:
                with socket.create_connection(('127.0.0.1',port),.1): break
            except OSError:
                if proc.poll() is not None: raise RuntimeError('server exited')
                time.sleep(.025)
        def request(path,*args,proto='--http3-only',status='3 200'):
            raw=sp.check_output(['curl','-sS',proto,'--cacert',str(tmp/'cert'),'--max-time','5',
                '-w','\\n%{http_version} %{http_code}',*args,url+path])
            body,info=raw.rsplit(b'\n',1)
            assert info.decode()==status,(path,info)
            print(proto,path,info.decode(),len(body),flush=True)
            return body
        protocols = [('--http3-only','3'),('--http1.1','1.1')]
        if '--without-h2' not in sys.argv:
            protocols.append(('--http2','2'))
        for proto,version in protocols:
            assert request('/echo?id=42','-H','X-Example: test',proto=proto,status=version+' 200')==b'echo|42|0|test'
        assert request('/echo','-d','id=form')==b'echo|form|0|'
        assert request('/large')==b'a'*200000
        assert request('/large','--compressed')==b'a'*200000
        data=bytes(range(256))*1024
        (tmp/'data').write_bytes(data)
        assert request('/binary','-H','Content-Type: application/octet-stream','--data-binary','@'+str(tmp/'data'))==data
        assert request('/multipart','-F','file=@'+str(tmp/'data'))==data
        assert b'set-cookie: sample=ok' in request('/echo','-I').lower()
        request('/missing',status='3 404')
        raw=sp.check_output(['curl','-sS','--http3-only','--cacert',str(tmp/'cert'),'--max-time','5',
            '-w','|%{http_version}|%{num_connects}\\n',url+'/echo?id=1',url+'/echo?id=2'])
        assert raw.splitlines()==[b'echo|1|0||3|1',b'echo|2|0||3|0'],raw
        print('QUIC connection reuse OK')
    finally:
        proc.terminate()
        assert proc.wait(timeout=5)==0
