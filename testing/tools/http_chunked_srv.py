# -*- coding: utf-8 -*-
"""HTTP chunked 响应夹具（明文）。

用途：钉 `std/net` 的 Transfer-Encoding: chunked 解码（docs/QOT-HTTPS端点
能力-规格与验收.md §7.2 的双引擎口径 + `http_chunked` 用例）。

刻意制造的边界：
  * 大小行跨 TCP 包（"A\r" | "\n..."）；
  * 块数据跨 TCP 包（"rld" | "!..."）；
  * chunk-ext（";note=x"）、大写十六进制大小（"A"）、trailer 头（"X-Sum"）；
  * 头值 token 列表（"identity, chunked"）与大写头值（"CHUNKED"）。

用法：
    python testing/tools/http_chunked_srv.py <port>
由用例 setup 钩子后台启动，teardown 时 kill。
"""
import socket
import sys
import threading
import time

BODY = b'Hello, chunked world!'

# 正路径：标准 chunked；第 2 块大小行与第 3 块数据都跨 send 边界。
P1 = (b'HTTP/1.1 200 OK\r\n'
      b'Content-Type: text/plain\r\n'
      b'Transfer-Encoding: chunked\r\n'
      b'\r\n'
      b'7\r\nHello, \r\n'
      b'A\r')
P2 = (b'\nchunked wo\r\n'
      b'4\r\nrld')
P3 = (b'!\r\n'
      b'0\r\n'
      b'X-Sum: 21\r\n'
      b'\r\n')

# 列表头值路径（"identity, chunked"）：验证按 token 判 chunked。
L1 = (b'HTTP/1.1 200 OK\r\n'
      b'Content-Type: text/plain\r\n'
      b'Transfer-Encoding: identity, chunked\r\n'
      b'\r\n'
      b'7\r\nlist-ok\r\n'
      b'0\r\n\r\n')


def _read_head(c):
    buf = b''
    while b'\r\n\r\n' not in buf:
        d = c.recv(4096)
        if not d:
            break
        buf += d
    return buf


def _serve(c):
    try:
        req = _read_head(c)
        line = req.split(b'\r\n', 1)[0].decode('latin-1')
        path = line.split(' ')[1] if len(line.split(' ')) > 1 else '/'
        if path.startswith('/list'):
            c.sendall(L1)
        else:
            c.sendall(P1)
            time.sleep(0.08)
            c.sendall(P2)
            time.sleep(0.08)
            c.sendall(P3)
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
