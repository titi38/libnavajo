#!/usr/bin/env python3
"""Build example 5 on an ephemeral loopback port and check uploaded bytes.
Usage: python3 tests/test_multipart_loopback.py BUILD_DIR
"""
import concurrent.futures
import json
from pathlib import Path
import shutil
import socket
import subprocess as sp
import sys
import tempfile
import time

root = Path(__file__).resolve().parents[1]
lib = Path(sys.argv[1]).resolve() / 'lib'
example = root/'examples/5_multipart'
with tempfile.TemporaryDirectory() as d:
    tmp = Path(d)
    shutil.copytree(example/'html', tmp/'html')
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        port = sock.getsockname()[1]
    code = (example/'example.cc').read_text()
    (tmp/'server.cc').write_text(code.replace('  webServer->startService();',
        '  webServer->listenIpV4only(); webServer->addHostsAllowed(IpNetwork("127.0.0.1/32"));'
        f' webServer->setServerPort({port}); webServer->startService();'))
    sp.run(['g++','-std=c++11','-pthread','-DLINUX','-I'+str(root/'include'),str(tmp/'server.cc'),
            '-L'+str(lib),'-Wl,-rpath,'+str(lib),'-lnavajo','-lssl','-lcrypto','-lz',
            '-o',str(tmp/'server')],check=True)
    proc = sp.Popen([str(tmp/'server')],cwd=tmp,stdout=sp.DEVNULL)
    url = f'http://127.0.0.1:{port}/'
    def curl(*args):
        return sp.check_output(['curl','-fsS','--max-time','10',*args])
    def upload(n):
        name = f'upload-{n}.bin'
        data = (bytes(range(256)) * (n//256+1))[:n]
        path = tmp/name
        path.write_bytes(data)
        assert curl('-H','Expect:', '-F','description=test','-F','file=@'+str(path),url+'uploader') == b'OK'
        assert (tmp/'upload'/name).read_bytes() == data
        if n:
            assert curl(url+'upload/'+name) == data
        return 'upload/'+name
    try:
        for _ in range(100):
            try:
                with socket.create_connection(('127.0.0.1',port),.1): break
            except OSError:
                if proc.poll() is not None: raise RuntimeError('server exited')
                time.sleep(.025)
        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            names = list(pool.map(upload,[0,1,1024,20480,24576,32768,65537,262144,2097152]))
        assert sorted(json.loads(curl(url+'getListUploadedFiles.txt'))['data']) == sorted(names)
        print('OK: 9 multipart uploads, concurrent requests, byte equality and file list')
    finally:
        proc.terminate()
        assert proc.wait(timeout=5) == 0
