# -*- coding: utf-8 -*-
"""keep-alive 夹具：同一 TCP 连接处理多个 HTTP/1.1 请求，并回报连接数/请求数。

用例连发 3 次 http_get → 期望 X-Connects=1、X-Requests=3。
响应带 Content-Length、不带 Connection: close → 客户端应把连接归还池。
"""
import socket
import sys
import threading

LOCK = threading.Lock()
CONNECTS = 0
REQUESTS = 0


def _read_head(c):
    buf = b''
    while b'\r\n\r\n' not in buf:
        d = c.recv(4096)
        if not d:
            return None
        buf += d
    return buf


def _serve(c, conn_no):
    global REQUESTS
    try:
        while True:
            req = _read_head(c)
            if req is None:
                break
            with LOCK:
                REQUESTS += 1
                req_no = REQUESTS
            line = req.split(b'\r\n', 1)[0].decode('latin-1')
            path = line.split(' ')[1] if len(line.split(' ')) > 1 else '/'
            if path.startswith('/stats'):
                body = ('connects=%d requests=%d' % (conn_no, req_no)).encode()
                head = ('HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n'
                        'X-Connects: %d\r\nX-Requests: %d\r\n'
                        'Content-Length: %d\r\n\r\n'
                        % (conn_no, req_no, len(body))).encode()
            else:
                body = b'ok'
                head = ('HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n'
                        'Content-Length: %d\r\n\r\n' % len(body)).encode()
            c.sendall(head + body)
    except OSError:
        pass
    finally:
        c.close()


def main():
    global CONNECTS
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
        with LOCK:
            CONNECTS += 1
            conn_no = CONNECTS
        threading.Thread(target=_serve, args=(c, conn_no), daemon=True).start()


if __name__ == '__main__':
    main()
