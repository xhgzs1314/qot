#!/bin/sh
# ============================================================================
# 生成 QOT TLS 测试夹具（仅测试用！私钥禁止用于任何生产环境）
# ----------------------------------------------------------------------------
# 产物：
#   ca.crt / ca.key              测试根 CA（自签，basicConstraints CA:TRUE）
#   server.crt / server.key      服务端证书，SAN = DNS:localhost, IP:127.0.0.1
#   wronghost.crt / wronghost.key 负路径夹具，SAN = DNS:wrong.example
# 用例只把 ca.crt 传给 tls_connect；server.* 给 openssl s_server 起本地服务。
# ============================================================================
set -e
cd "$(dirname "$0")"

openssl req -x509 -newkey rsa:2048 -nodes -keyout ca.key -out ca.crt \
    -days 3650 -subj "/CN=QOT Test Root CA" \
    -addext "basicConstraints=critical,CA:TRUE" \
    -addext "keyUsage=critical,keyCertSign,cRLSign"

openssl req -newkey rsa:2048 -nodes -keyout server.key -out server.csr \
    -subj "/CN=localhost"
openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial \
    -out server.crt -days 3650 -extfile server.ext

openssl req -newkey rsa:2048 -nodes -keyout wronghost.key -out wronghost.csr \
    -subj "/CN=wrong.example"
openssl x509 -req -in wronghost.csr -CA ca.crt -CAkey ca.key -CAcreateserial \
    -out wronghost.crt -days 3650 -extfile wronghost.ext

rm -f server.csr wronghost.csr ca.srl
echo "[OK] testing/fixtures/tls 证书已重新生成（仅测试用途）"
