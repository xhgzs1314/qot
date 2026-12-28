# -*- coding: utf-8 -*-
"""TLS 握手超时夹具：只 accept、绝不回应。

用途：验证 `tls_connect` 的 `timeout_ms` 真的生效（服务端接受 TCP 但不发
TLS 记录 → 客户端必须在预算内以 `handshake: timeout` 收场，不许挂起）。

用法：
    python testing/tools/tls_blackhole_srv.py <port>
由测试框架的 setup 钩子在后台启动，teardown 时 kill。
"""
import socket
import sys
import time


def main():
    port = int(sys.argv[1])
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('127.0.0.1', port))
    s.listen(16)
    held = []
    while True:
        try:
            c, _ = s.accept()
            held.append(c)  # 收下连接，永不应答
        except OSError:
            break
        time.sleep(0.02)


if __name__ == '__main__':
    main()
