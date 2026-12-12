# -*- coding: utf-8 -*-
"""最小 HTTP/2 (h2c prior knowledge) 服务：对任何 HEADERS 回 200 + DATA。

用途：钉 std/http2.qot 的帧层与 HPACK 解码（无需 TLS/ALPN）。
"""
import socket
import struct
import sys
import threading

PREF = b'PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n'
BODY = b'Hello HTTP/2!'


def frame(typ, flags, sid, payload):
    return struct.pack('>I', len(payload))[1:] + bytes(
        [typ, flags]) + struct.pack('>I', sid)[:4].ljust(4, b'\0') + payload


def _exact(c, n):
    buf = b''
    while len(buf) < n:
        d = c.recv(n - len(buf))
        if not d:
            return None
        buf += d
    return buf


def _serve(c):
    try:
        if _exact(c, len(PREF)) != PREF:
            return
        replied = False
        while True:
            head = _exact(c, 9)
            if head is None:
                break
            ln = int.from_bytes(head[:3], 'big')
            typ, flags = head[3], head[4]
            sid = int.from_bytes(head[5:9], 'big') & 0x7fffffff
            payload = _exact(c, ln) if ln else b''
            if payload is None:
                break
            if typ == 4 and not (flags & 1):
                c.sendall(frame(4, 1, 0, b''))
            elif typ == 1 and sid == 1 and not replied:
                replied = True
                c.sendall(frame(1, 0x4, 1, b'\x88'))  # :status 200 (indexed)
                c.sendall(frame(0, 0x1, 1, BODY))
            elif typ == 6 and not (flags & 1):
                c.sendall(frame(6, 1, 0, payload))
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
