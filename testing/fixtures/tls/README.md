# TLS 测试夹具

**仅用于测试。这里所有私钥一律禁止出现在任何生产环境或发布产物里。**

## 文件

| 文件 | 用途 |
|---|---|
| `ca.crt` / `ca.key` | 测试根 CA（自签，`basicConstraints CA:TRUE`）。用例把 `ca.crt` 传给 `tls_connect` 的 `ca_file` |
| `server.crt` / `server.key` | 本地服务端证书，SAN = `DNS:localhost, IP:127.0.0.1`；供 `openssl s_server` 起夹具 |
| `wronghost.crt` / `wronghost.key` | 负路径夹具，SAN = `DNS:wrong.example`（主机名不匹配） |
| `server.ext` / `wronghost.ext` | 签发时用的扩展配置（SAN/用途） |
| `gen_certs.sh` / `gen_certs.bat` | 重新生成全部证书的脚本（POSIX / Windows） |

## 重新生成

```sh
sh testing/fixtures/tls/gen_certs.sh      # POSIX
testing\fixtures\tls\gen_certs.bat        # Windows
```

需要系统 `openssl` 命令行（OpenSSL 3.x 已验证）。

## 起本地 TLS 服务（用例的 setup 钩子同款）

```sh
openssl s_server -accept 47443 \
  -cert testing/fixtures/tls/server.crt \
  -key  testing/fixtures/tls/server.key \
  -www -quiet
```

`-www` 让服务端对任意 `GET` 回 `HTTP/1.0 200 ok`，用例据此判定状态码与体积。

## 与验收的关系

- `testing/cases/native/tls_client.qot` 依赖本目录的 `ca.crt` 与 `server.*`；
- 测试机**没有** `openssl` 时服务起不来 → 用例以确定性失败收场（`tls_last_error` 可见），
  **不允许**静默算通过，门禁侧按 SKIP 登记；
- 真实公网 HTTPS 端点（如 `https://example.com/`）走系统信任库，不由本夹具覆盖，
  按 `docs/QOT-HTTPS端点能力-规格与验收.md` §7.4 的验收清单人工记录。
