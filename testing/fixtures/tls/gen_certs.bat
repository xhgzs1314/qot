@echo off
rem ============================================================================
rem 生成 QOT TLS 测试夹具（仅测试用！私钥禁止用于任何生产环境）
rem 对应 POSIX 版 gen_certs.sh；产物与用途见该脚本头部说明。
rem ============================================================================
setlocal
cd /d "%~dp0"

openssl req -x509 -newkey rsa:2048 -nodes -keyout ca.key -out ca.crt ^
  -days 3650 -subj "/CN=QOT Test Root CA" ^
  -addext "basicConstraints=critical,CA:TRUE" ^
  -addext "keyUsage=critical,keyCertSign,cRLSign"
if errorlevel 1 goto fail

openssl req -newkey rsa:2048 -nodes -keyout server.key -out server.csr ^
  -subj "/CN=localhost"
if errorlevel 1 goto fail
openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial ^
  -out server.crt -days 3650 -extfile server.ext
if errorlevel 1 goto fail

openssl req -newkey rsa:2048 -nodes -keyout wronghost.key -out wronghost.csr ^
  -subj "/CN=wrong.example"
if errorlevel 1 goto fail
openssl x509 -req -in wronghost.csr -CA ca.crt -CAkey ca.key -CAcreateserial ^
  -out wronghost.crt -days 3650 -extfile wronghost.ext
if errorlevel 1 goto fail

del /q server.csr wronghost.csr ca.srl 2>nul
echo [OK] testing\fixtures\tls 证书已重新生成（仅测试用途）
exit /b 0

:fail
echo [FAIL] 证书生成失败（需要系统 openssl 命令行）
exit /b 1
