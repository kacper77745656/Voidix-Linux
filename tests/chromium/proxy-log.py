#!/usr/bin/env python3
"""A proxy that lets nothing through and writes down every host Chromium tries to reach (tests/chromium/run.sh).
Usage: proxy-log.py PORT LOGFILE"""
import socketserver, sys, time

PORT, LOG = int(sys.argv[1]), sys.argv[2]
START = time.time()

class H(socketserver.StreamRequestHandler):
    def handle(self):
        line = self.rfile.readline(4096).decode('latin-1').strip()
        if not line:
            return
        parts = line.split()
        target = parts[1] if len(parts) > 1 else line
        if parts[0] != 'CONNECT':                     # plain http: the host part of the address
            target = target.split('://', 1)[-1].split('/', 1)[0]
        with open(LOG, 'a') as f:
            f.write('%5.1f %s\n' % (time.time() - START, target))
        self.wfile.write(b'HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')

class S(socketserver.ThreadingMixIn, socketserver.TCPServer):
    allow_reuse_address = True
    daemon_threads = True

S(('127.0.0.1', PORT), H).serve_forever()
