# -*- coding: utf-8 -*-
"""HTTP gzip 响应夹具（明文）：/gz 用 Content-Length，/chunk 用 chunked。"""
import gzip
import socket
import sys
import threading

PLAIN = b'Hello gzip HTTP world!'
GZ = gzip.compress(PLAIN)
HEAD = (b'HTTP/1.1 200 OK\r\n'
        b'Content-Type: text/plain\r\n'
        b'Content-Encoding: gzip\r\n')


def _chunk(b):
    return ('%X\r\n' % len(b)).encode() + b + b'\r\n'


RESP_CL = HEAD + b'Content-Length: ' + str(len(GZ)).encode() + b'\r\n\r\n' + GZ
RESP_CH = HEAD + b'Transfer-Encoding: chunked\r\n\r\n' + _chunk(GZ) + b'0\r\n\r\n'


def _serve(c):
    try:
        buf = b''
        while b'\r\n\r\n' not in buf:
            d = c.recv(4096)
            if not d:
                break
            buf += d
        line = buf.split(b'\r\n', 1)[0].decode('latin-1')
        path = line.split(' ')[1] if len(line.split(' ')) > 1 else '/'
        c.sendall(RESP_CH if path.startswith('/chunk') else RESP_CL)
        try:
            c.shutdown(socket.SHUT_WR)
        except OSError:
            pass
    except OSError:
        pass
    finally:
        c.close()


def main():
    port = int(sys.argv[1])
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('127.0.0.1', port))
    s.listen(16)
    while True:
        try:
            c, _ = s.accept()
        except OSError:
            break
        threading.Thread(target=_serve, args=(c,), daemon=True).start()


if __name__ == '__main__':
    main()
