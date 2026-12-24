#!/usr/bin/env python3
"""Compare two HTTP/2 builds using a generated certificate and loopback only.
Usage: python3 bench/http2/benchmark.py BUILD_A BUILD_B [ROUNDS]
Requires Linux /proc, g++, openssl and HTTP/2-enabled curl. No external URL.
Reports per-run wall time, server CPU, peak RSS and new TLS connections.
"""
import csv
import os
import socket
import statistics
import subprocess as sp
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
COUNT = 500
SIZE = 512 * 1024
TICKS = os.sysconf('SC_CLK_TCK')


def cpu(pid):
    # The comm field can contain spaces; parse from the final closing parenthesis.
    fields = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()
    return (int(fields[11]) + int(fields[12])) / TICKS


def hwm(pid):
    return int(next(l.split()[1] for l in Path(f'/proc/{pid}/status').read_text().splitlines() if l.startswith('VmHWM:')))


def compile_fixture(build, exe):
    lib = Path(build).resolve() / 'lib'
    sp.run(['g++','-std=c++11','-O3','-pthread','-DLINUX','-I'+str(ROOT/'include'),
            str(ROOT/'bench/http2/server.cc'),'-L'+str(lib),'-Wl,-rpath,'+str(lib),
            '-lnavajo','-lssl','-lcrypto','-lz','-o',str(exe)],check=True)


def run(exe, tmp, workload):
    with socket.socket() as sock:
        sock.bind(('127.0.0.1',0)); port = sock.getsockname()[1]
    proc = sp.Popen([str(exe), str(port),str(tmp/'server.pem')],stdout=sp.DEVNULL)
    try:
        for _ in range(100):
            try:
                with socket.create_connection(('127.0.0.1',port),.1): break
            except OSError:
                if proc.poll() is not None: raise RuntimeError('server exited')
                time.sleep(.025)
        else: raise RuntimeError('server did not start')
        url = f'https://127.0.0.1:{port}'
        sp.run(['curl','-ksS','--http2','--max-time','5','-o','/dev/null',url+'/plaintext'],check=True)
        cmd = ['curl','--http2','-ksS','--max-time','30','--parallel','--parallel-max','8',
               '-w','%{http_version},%{http_code},%{size_download},%{size_upload},%{time_total},%{num_connects}\\n']
        path = '/bulk' if workload == 'download' else '/upload'
        if workload == 'upload': cmd += ['-H','Content-Type: application/octet-stream','--data-binary','@'+str(tmp/'body')]
        for _ in range(COUNT): cmd += ['-o','/dev/null',url+path]
        before = cpu(proc.pid); start = time.perf_counter()
        rows = list(csv.reader(sp.check_output(cmd,text=True).splitlines()))
        elapsed = time.perf_counter()-start; used = cpu(proc.pid)-before
        assert len(rows)==COUNT and all(r[0]=='2' and r[1]=='200' for r in rows), rows[:5]
        assert all(int(r[2])==(SIZE if workload=='download' else len(str(SIZE))) for r in rows)
        if workload=='upload': assert all(int(r[3])==SIZE for r in rows)
        lat = sorted(float(r[4])*1000 for r in rows)
        return (elapsed,used,hwm(proc.pid),sum(int(r[5]) for r in rows),lat[int(.95*(COUNT-1))])
    finally:
        proc.terminate(); assert proc.wait(timeout=10)==0


with tempfile.TemporaryDirectory() as d:
    tmp=Path(d)
    sp.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=localhost',
            '-keyout',str(tmp/'key'),'-out',str(tmp/'cert')],check=True,stdout=sp.DEVNULL,stderr=sp.DEVNULL)
    (tmp/'server.pem').write_bytes((tmp/'key').read_bytes()+(tmp/'cert').read_bytes())
    (tmp/'body').write_bytes(b'a'*SIZE)
    executables=[tmp/'a',tmp/'b']
    for exe,build in zip(executables,sys.argv[1:3]): compile_fixture(build,exe)
    rounds=int(sys.argv[3]) if len(sys.argv)>3 else 3
    assert 1 <= rounds <= 10
    results={}
    print('build,workload,round,seconds,cpu_seconds,peak_RSS_KiB,new_connections,p95_ms',flush=True)
    for workload in ('download','upload'):
        for i in range(rounds):
            # Alternate execution order to reduce systematic warm-up bias.
            for k in ([0,1] if i%2==0 else [1,0]):
                r=run(executables[k],tmp,workload)
                results.setdefault((k,workload),[]).append(r)
                print(f'{chr(65+k)},{workload},{i+1},'+','.join(str(round(x,4)) for x in r),flush=True)
    print('Median per build/workload (same columns after round):')
    for (k,w),rs in results.items():
        print(chr(65+k),w,','.join(str(round(statistics.median(col),4)) for col in zip(*rs)))
