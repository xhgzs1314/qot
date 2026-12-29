// ============================================================================
// qot_tls.h —— QOT 运行时 TLS 客户端端点（qotc 本体 · P1）
// ----------------------------------------------------------------------------
// 规格：docs/QOT-HTTPS端点能力-规格与验收.md
//
// 设计边界：
//   * 不自研密码学。Windows 走 SChannel（secur32/crypt32，系统 DLL、零分发负担）；
//     POSIX 走系统 OpenSSL（-lssl -lcrypto，跟随发行版安全更新与系统 CA）；
//   * 平台差异全部收敛在本文件；向上只暴露 QrtTls 与 qrt_tls_*；
//   * 最低 TLS 1.2；默认校验证书链 + 主机名；verify=false 只允许测试路径；
//   * 失败 fail-closed：任何 TLS 失败都返回失败，绝不回退明文。
//
// 头部纪律（与 qot_aot_runtime.h 同源，qotrt_lib.cpp 会 `#define static extern "C"`）：
//   * 函数一律 static 文件作用域（宏翻转后变外部链接；禁止函数内 static）；
//   * 跨 TU 单实例状态走 QOT_RT_SPLIT extern 约定（错误缓冲）；
//   * 平面 C：无模板、无重载、无匿名命名空间（C 链接不能修饰它们）；
//   * 本文件依赖的 `qrt_net_sock_t` 由调用方（运行时头的网络节）先定义。
//
// 依赖顺序：必须在 <winsock2.h>/<windows.h> 之后展开（运行时头已保证）。
// ============================================================================
#ifndef QOT_TLS_H_INCLUDED
#define QOT_TLS_H_INCLUDED

#if defined(_WIN32)
// windows.h 的包含次序纪律：winsock2.h 必须已先于 windows.h 生效（运行时头
// 的网络节已包含）。WIN32_LEAN_AND_MEAN/NOMINMAX 只在本编译单元内生效。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// sspi.h 要求先声明安全包的使用侧（客户端 = SECURITY_WIN32）。
#ifndef SECURITY_WIN32
#define SECURITY_WIN32 1
#endif
#include <windows.h>
#include <wincrypt.h>
#include <sspi.h>
#include <schannel.h>
#else
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>
#include <cerrno>
#endif

// ================================================================ 单实例状态
// `tls_last_error` 的错误缓冲：所有 TU 必须指向同一份（§5.3 单实例约定）。
// 定义点：qotc/src/cgen_out.cpp 的 kRtStateDefs（AOT split 主 TU）与
// ot-asset/c/aot/qotrt_lib.cpp 的「全局量定义补全区」（qotrt.lib）。
#ifdef QOT_RT_SPLIT
extern char qotrt_tls_err[256];
#else
static char qotrt_tls_err[256];
#endif

// ================================================================ 句柄
// 一个 QrtSock 至多挂一个 QrtTls；fd 由 QrtSock 拥有，本结构只管 TLS 状态。
struct QrtTls
{
    qrt_net_sock_t fd;
    bool verify;         // 本次连接是否启用校验（默认 true）
    bool eof;            // 对端已关序（close_notify 或 TCP EOF）
    bool failed;         // 传输层已失败（后续调用直接失败，不再重试）
    int32_t timeout_ms;  // 0 = 沿用底层阻塞语义
    // 解密后、尚未被应用读走的明文
    char *plain;
    int32_t plen;
    int32_t ppos;
    int32_t pcap;
    // 密文记录缓冲（握手与应用数据共用）
    char *rec;
    int32_t rlen;
    int32_t rcap;
    // 诊断文本（握手成功时固化，供 tls_peer_subject / tls_cipher）
    char subj[256];
    char cipher[128];
    char alpn[16];       // 协商出的应用层协议（"h2" / "http/1.1" / ""）
#if defined(_WIN32)
    CredHandle cred;
    CtxtHandle ctx;
    bool have_cred;
    bool have_ctx;
    unsigned long ss_header;  // SECPKG_ATTR_STREAM_SIZES
    unsigned long ss_trailer;
    unsigned long ss_max;
#else
    SSL *ssl;
    SSL_CTX *ssl_ctx;
#endif
};

// ================================================================ ALPN 偏好
//
// 0 = {h2, http/1.1}（默认，保持旧行为；HTTP/2 客户端用）
// 1 = 仅 http/1.1（std/net 用：它只会讲 HTTP/1.1，声明 h2 会让服务器选中
//     h2，随后收到 "GET / HTTP/1.1" 直接拒绝 —— TLS 学堂没问题、应用层全灭）
// 2 = 仅 h2
//
// 线格式是「长度前缀协议名列表」：<len><name>...
static int qrt_tls_alpn_blob(int mode, unsigned char *out, int cap)
{
    // 禁止函数内 static：qotrt_lib.cpp 会把 static 翻成 extern "C"。
    const char kH2[] = "h2";
    const char kH1[] = "http/1.1";
    int n = 0;
    // mode 0/2 → 声明 h2；mode 0/1 → 声明 http/1.1。
    if (mode != 1)
    {
        if (n + 3 > cap)
            return -1;
        out[n++] = 2;
        out[n++] = static_cast<unsigned char>(kH2[0]);
        out[n++] = static_cast<unsigned char>(kH2[1]);
    }
    if (mode != 2)
    {
        if (n + 9 > cap)
            return -1;
        out[n++] = 8;
        std::memcpy(out + n, kH1, 8);
        n += 8;
    }
    return n;
}

// ================================================================ 基础工具

// 单调毫秒（只用差值；32 位回绕经 int32 差值比较安全）
#if defined(_WIN32)
static uint32_t qrt_tls_now_ms()
{
    return static_cast<uint32_t>(GetTickCount());
}
#else
static uint32_t qrt_tls_now_ms()
{
    struct timespec ts;
#if defined(CLOCK_MONOTONIC)
    clock_gettime(CLOCK_MONOTONIC, &ts);
#else
    clock_gettime(CLOCK_REALTIME, &ts);
#endif
    return static_cast<uint32_t>(static_cast<uint64_t>(ts.tv_sec) * 1000ull +
                                 static_cast<uint64_t>(ts.tv_nsec / 1000000));
}
#endif

static int32_t qrt_tls_ms_since(uint32_t t0)
{
    return static_cast<int32_t>(qrt_tls_now_ms() - t0);
}

// 错误文本：统一 `stage: detail`（规格 §4.2.7）。绝不写入私钥/证书内容。
static void qrt_tls_seterr2(const char *stage, const char *detail)
{
    std::snprintf(qotrt_tls_err, sizeof(qotrt_tls_err), "%s: %s",
                  stage ? stage : "tls", detail ? detail : "");
}

static void qrt_tls_seterr_code(const char *stage, const char *what, long code)
{
    char detail[160];
    std::snprintf(detail, sizeof(detail), "%s (code %ld)", what ? what : "", code);
    qrt_tls_seterr2(stage, detail);
}

// 套接字错误码抽象
#if defined(_WIN32)
static int qrt_tls_sock_err()
{
    return static_cast<int>(WSAGetLastError());
}
static bool qrt_tls_sock_err_timeout(int e)
{
    return e == WSAETIMEDOUT || e == WSAEWOULDBLOCK;
}
static bool qrt_tls_sock_err_intr(int e)
{
    return e == WSAEINTR;
}
#else
static int qrt_tls_sock_err()
{
    return errno;
}
static bool qrt_tls_sock_err_timeout(int e)
{
    return e == EAGAIN || e == EWOULDBLOCK || e == ETIMEDOUT;
}
static bool qrt_tls_sock_err_intr(int e)
{
    return e == EINTR;
}
#endif

static bool qrt_tls_set_sock_timeout(qrt_net_sock_t fd, int32_t ms)
{
    if (fd == QRT_NET_SOCK_INVALID)
        return false;
    if (ms < 0)
        ms = 0;
#if defined(_WIN32)
    DWORD tv = static_cast<DWORD>(ms); // 0 = 还原阻塞
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char *>(&tv), sizeof(tv)) != 0)
        return false;
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO,
                   reinterpret_cast<const char *>(&tv), sizeof(tv)) != 0)
        return false;
#else
    struct timeval tv;
    tv.tv_sec = static_cast<long>(ms / 1000);
    tv.tv_usec = static_cast<long>((ms % 1000) * 1000);
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0)
        return false;
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0)
        return false;
#endif
    return true;
}

// ---- 明文缓冲 / 记录缓冲 ----
static bool qrt_tls_alloc_buffers(QrtTls *t)
{
    t->pcap = 32768; // 单条记录明文上限 16KB，留一倍余量
    t->plain = static_cast<char *>(qotrt_xalloc(static_cast<size_t>(t->pcap)));
    t->plen = 0;
    t->ppos = 0;
    t->rcap = 65536; // 单条记录密文上限 ~18KB；握手证书链可跨记录，留足
    t->rec = static_cast<char *>(qotrt_xalloc(static_cast<size_t>(t->rcap)));
    t->rlen = 0;
    return t->plain != nullptr && t->rec != nullptr;
}

// 从记录缓冲里取出 SECBUFFER_EXTRA（未被消费的密文），前移复位。
// 注意：SChannel 的 InitializeSecurityContext 在 EXTRA 上**不保证** pvBuffer
// 指向输入缓冲（实测 pvBuffer=NULL）；官方样例的口径是「剩余 = 输入尾部
// cbBuffer 字节」。所以指针不可信时按尾长切片，两者等价。
static int32_t qrt_tls_take_extra(QrtTls *t, void *extra_p, unsigned long extra_len)
{
    char *extra = static_cast<char *>(extra_p);
    int32_t elen = static_cast<int32_t>(extra_len);
    if (elen <= 0 || elen > t->rlen)
        return 0;
    if (!(extra >= t->rec && extra + elen <= t->rec + t->rlen))
        extra = t->rec + (t->rlen - elen);
    std::memmove(t->rec, extra, static_cast<size_t>(elen));
    return elen;
}

// ================================================================ 裸 TCP 收发
// 语义：>0 收到字节；0 = 对端关序；-1 = 失败（错误已写入 qotrt_tls_err）。
static int qrt_tls_raw_recv(QrtTls *t, char *buf, int cap, const char *stage)
{
    if (cap <= 0)
        return -1;
    for (;;)
    {
#if defined(_WIN32)
        int n = ::recv(t->fd, buf, cap, 0);
#else
        int n = static_cast<int>(::recv(t->fd, buf, static_cast<size_t>(cap), 0));
#endif
        if (n > 0)
            return n;
        if (n == 0)
            return 0;
        int err = qrt_tls_sock_err();
        if (qrt_tls_sock_err_intr(err))
            continue;
        if (qrt_tls_sock_err_timeout(err))
            qrt_tls_seterr2(stage, "timeout");
        else
            qrt_tls_seterr_code(stage, "receive failed", static_cast<long>(err));
        return -1;
    }
}

static bool qrt_tls_raw_send_all(QrtTls *t, const char *buf, int len, const char *stage)
{
    int off = 0;
    while (off < len)
    {
#if defined(_WIN32)
        int n = ::send(t->fd, buf + off, len - off, 0);
#else
        int n = static_cast<int>(::send(t->fd, buf + off,
                                        static_cast<size_t>(len - off), 0));
#endif
        if (n > 0)
        {
            off += n;
            continue;
        }
        int err = qrt_tls_sock_err();
        if (qrt_tls_sock_err_intr(err))
            continue;
        if (qrt_tls_sock_err_timeout(err))
            qrt_tls_seterr2(stage, "timeout");
        else
            qrt_tls_seterr_code(stage, "send failed", static_cast<long>(err));
        return false;
    }
    return true;
}

// ================================================================ 平台无关小工具
// 严格 IPv4 点分（v0 = AF_INET；IPv6 面不在 P1）。
static bool qrt_tls_parse_ipv4(const char *s, unsigned char out[4])
{
    if (s == nullptr || s[0] == 0)
        return false;
    int part = 0;
    int val = 0;
    int digits = 0;
    const char *p = s;
    for (;; p++)
    {
        if (*p >= '0' && *p <= '9')
        {
            val = val * 10 + (*p - '0');
            if (val > 255 || ++digits > 3)
                return false;
        }
        else if (*p == '.' || *p == 0)
        {
            if (digits == 0)
                return false;
            if (part >= 4)
                return false;
            out[part++] = static_cast<unsigned char>(val);
            val = 0;
            digits = 0;
            if (*p == 0)
                break;
        }
        else
        {
            return false;
        }
    }
    return part == 4;
}

static bool qrt_tls_is_ipv4(const char *s)
{
    unsigned char ip[4];
    return qrt_tls_parse_ipv4(s, ip);
}

static char qrt_tls_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

static bool qrt_tls_ascii_eq_ci(const char *a, const char *b)
{
    if (a == nullptr || b == nullptr)
        return false;
    while (*a && *b)
    {
        if (qrt_tls_lower(*a) != qrt_tls_lower(*b))
            return false;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

// RFC 6125 简化：仅左端一个 `*.` 通配标签；大小写不敏感。
static bool qrt_tls_dns_match(const char *pattern, const char *host)
{
    if (pattern == nullptr || host == nullptr || pattern[0] == 0 || host[0] == 0)
        return false;
    if (pattern[0] == '*' && pattern[1] == '.')
    {
        const char *rest = pattern + 1; // ".example.com"
        size_t hl = std::strlen(host);
        size_t rl = std::strlen(rest);
        if (hl <= rl)
            return false;
        const char *tail = host + (hl - rl);
        if (!qrt_tls_ascii_eq_ci(tail, rest))
            return false;
        for (const char *p = host; p < tail; p++)
            if (*p == '.')
                return false; // 通配符只覆盖一个标签
        return true;
    }
    return qrt_tls_ascii_eq_ci(pattern, host);
}

// ================================================================ Windows 后端
#if defined(_WIN32)

static void qrt_tls_u2w(const char *src, wchar_t *dst, int cap)
{
    if (cap <= 0)
        return;
    dst[0] = 0;
    if (src == nullptr || src[0] == 0)
        return;
    if (MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap) <= 0)
        dst[0] = 0;
}

static void qrt_tls_w2u(const wchar_t *src, char *dst, int cap)
{
    if (cap <= 0)
        return;
    dst[0] = 0;
    if (src == nullptr)
        return;
    if (WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, cap, nullptr, nullptr) <= 0)
        dst[0] = 0;
}

// SECURITY_STATUS → 可读原因
static const char *qrt_tls_win_status_text(SECURITY_STATUS ss)
{
    switch (ss)
    {
    case SEC_E_OK:
        return "ok";
    case SEC_E_INSUFFICIENT_MEMORY:
        return "insufficient memory";
    case SEC_E_INTERNAL_ERROR:
        return "internal error";
    case SEC_E_INVALID_HANDLE:
        return "invalid handle";
    case SEC_E_INVALID_TOKEN:
        return "invalid token";
    case SEC_E_UNSUPPORTED_FUNCTION:
        return "unsupported function";
    case SEC_E_TARGET_UNKNOWN:
        return "target unknown";
    case SEC_E_NO_CREDENTIALS:
        return "no credentials";
    case SEC_E_MESSAGE_ALTERED:
        return "message altered";
    case SEC_E_INCOMPLETE_MESSAGE:
        return "incomplete message";
    case SEC_E_INCOMPLETE_CREDENTIALS:
        return "incomplete credentials";
    case SEC_E_BUFFER_TOO_SMALL:
        return "buffer too small";
    case SEC_E_WRONG_PRINCIPAL:
        return "wrong principal";
    case SEC_E_ILLEGAL_MESSAGE:
        return "illegal message";
    case SEC_E_ALGORITHM_MISMATCH:
        return "algorithm mismatch";
    case SEC_E_UNTRUSTED_ROOT:
        return "untrusted root";
    case SEC_E_CERT_EXPIRED:
        return "certificate expired";
    case SEC_E_CERT_UNKNOWN:
        return "certificate unknown";
    case SEC_E_NO_AUTHENTICATING_AUTHORITY:
        return "no authenticating authority";
    default:
        return nullptr;
    }
}

static void qrt_tls_win_seterr_ss(const char *stage, const char *what,
                                  SECURITY_STATUS ss)
{
    char detail[192];
    const char *txt = qrt_tls_win_status_text(ss);
    if (txt != nullptr)
        std::snprintf(detail, sizeof(detail), "%s: %s", what, txt);
    else
        std::snprintf(detail, sizeof(detail), "%s: status 0x%08lx", what,
                      static_cast<unsigned long>(ss));
    qrt_tls_seterr2(stage, detail);
}

// 证书链/策略错误码 → 可读原因
static const char *qrt_tls_win_cert_error_text(DWORD e)
{
    switch (e)
    {
    case 0:
        return nullptr;
    case CERT_E_UNTRUSTEDROOT:
        return "untrusted root";
    case CERT_E_CHAINING:
        return "unable to build certificate chain";
    case CERT_E_EXPIRED:
        return "certificate expired";
    case CERT_E_VALIDITYPERIODNESTING:
        return "certificate validity nesting error";
    case CERT_E_WRONG_USAGE:
        return "certificate wrong usage";
    case CERT_E_CN_NO_MATCH:
        return "hostname mismatch";
    case CERT_E_PURPOSE:
        return "certificate purpose mismatch";
    case CERT_E_REVOKED:
        return "certificate revoked";
    case TRUST_E_CERT_SIGNATURE:
        return "certificate signature invalid";
    default:
        return nullptr;
    }
}

// ---- PEM CA 文件 → 临时内存证书存储（仅 ca_file 显式指定时使用）----
static HCERTSTORE qrt_tls_win_load_ca(const char *path)
{
    std::FILE *f = std::fopen(path, "rb");
    if (f == nullptr)
        return nullptr;
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0)
    {
        std::fclose(f);
        return nullptr;
    }
    char *buf = static_cast<char *>(std::malloc(static_cast<size_t>(sz) + 1));
    if (buf == nullptr)
    {
        std::fclose(f);
        return nullptr;
    }
    size_t got = std::fread(buf, 1, static_cast<size_t>(sz), f);
    std::fclose(f);
    buf[got] = 0;

    HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0,
                                     CERT_STORE_CREATE_NEW_FLAG, nullptr);
    if (store == nullptr)
    {
        std::free(buf);
        return nullptr;
    }
    int added = 0;
    const char *kBegin = "-----BEGIN CERTIFICATE-----";
    const char *kEnd = "-----END CERTIFICATE-----";
    const char *p = buf;
    while (p != nullptr && *p != 0)
    {
        const char *b = std::strstr(p, kBegin);
        if (b == nullptr)
            break;
        const char *e = std::strstr(b, kEnd);
        if (e == nullptr)
            break;
        e += std::strlen(kEnd);
        DWORD cbDer = 0;
        if (CryptStringToBinaryA(b, static_cast<DWORD>(e - b),
                                 CRYPT_STRING_BASE64HEADER, nullptr, &cbDer, nullptr,
                                 nullptr) &&
            cbDer > 0)
        {
            BYTE *der = static_cast<BYTE *>(std::malloc(static_cast<size_t>(cbDer)));
            if (der != nullptr)
            {
                if (CryptStringToBinaryA(b, static_cast<DWORD>(e - b),
                                         CRYPT_STRING_BASE64HEADER, der, &cbDer, nullptr,
                                         nullptr))
                {
                    PCCERT_CONTEXT c = CertCreateCertificateContext(
                        X509_ASN_ENCODING, der, cbDer);
                    if (c != nullptr)
                    {
                        CertAddCertificateContextToStore(store, c,
                                                         CERT_STORE_ADD_ALWAYS, nullptr);
                        CertFreeCertificateContext(c);
                        added++;
                    }
                }
                std::free(der);
            }
        }
        p = e;
    }
    std::free(buf);
    if (added == 0)
    {
        CertCloseStore(store, 0);
        return nullptr;
    }
    return store;
}

// ---- 主机名匹配（SAN dNSName / iPAddress；无 SAN 时回落 CN）----
static bool qrt_tls_win_cert_match_name(PCCERT_CONTEXT cert, const char *name,
                                        bool *has_san_dns)
{
    if (has_san_dns != nullptr)
        *has_san_dns = false;
    if (cert == nullptr || cert->pCertInfo == nullptr || name == nullptr ||
        name[0] == 0)
        return false;

    unsigned char ip[4];
    const bool want_ip = qrt_tls_parse_ipv4(name, ip);

    PCERT_EXTENSION ext = CertFindExtension(
        szOID_SUBJECT_ALT_NAME2, cert->pCertInfo->cExtension,
        cert->pCertInfo->rgExtension);
    if (ext != nullptr)
    {
        CERT_ALT_NAME_INFO *san = nullptr;
        DWORD cbSan = 0;
        if (CryptDecodeObjectEx(X509_ASN_ENCODING, szOID_SUBJECT_ALT_NAME2,
                                ext->Value.pbData, ext->Value.cbData,
                                CRYPT_DECODE_ALLOC_FLAG, nullptr,
                                static_cast<void **>(static_cast<void *>(&san)),
                                &cbSan) &&
            san != nullptr)
        {
            bool matched = false;
            bool saw_dns = false;
            for (DWORD i = 0; i < san->cAltEntry && !matched; i++)
            {
                const CERT_ALT_NAME_ENTRY &e = san->rgAltEntry[i];
                if (e.dwAltNameChoice == CERT_ALT_NAME_DNS_NAME)
                {
                    saw_dns = true;
                    if (want_ip || e.pwszDNSName == nullptr)
                        continue;
                    char dns[512];
                    qrt_tls_w2u(e.pwszDNSName, dns, static_cast<int>(sizeof(dns)));
                    if (qrt_tls_dns_match(dns, name))
                        matched = true;
                }
                else if (e.dwAltNameChoice == CERT_ALT_NAME_IP_ADDRESS)
                {
                    if (!want_ip || e.IPAddress.pbData == nullptr ||
                        e.IPAddress.cbData != 4)
                        continue;
                    if (std::memcmp(e.IPAddress.pbData, ip, 4) == 0)
                        matched = true;
                }
            }
            LocalFree(san);
            if (saw_dns && has_san_dns != nullptr)
                *has_san_dns = true;
            if (matched)
                return true;
            if (saw_dns)
                return false; // 有 dNSName SAN：按 RFC 6125 不再看 CN
        }
    }
    if (want_ip)
        return false; // IP 只认 iPAddress SAN

    // 兼容老式证书：CN 回落（仅当没有 dNSName SAN）
    wchar_t wcn[256];
    wcn[0] = 0;
    if (CertGetNameStringW(cert, CERT_NAME_ATTR_TYPE, 0,
                           const_cast<char *>(szOID_COMMON_NAME), wcn,
                           DWORD(sizeof(wcn) / sizeof(wcn[0]))) > 1)
    {
        char cn[512];
        qrt_tls_w2u(wcn, cn, static_cast<int>(sizeof(cn)));
        return qrt_tls_dns_match(cn, name);
    }
    return false;
}

// ---- 链的终止根是否就是 ca_file 里显式信任的那张 CA ----
// Windows 的信任判定只认系统根存储；ca_file（私有 CA／测试 CA）本身不进系统
// 存储，链会以 CERT_E_UNTRUSTEDROOT 收场。这里按「配置即信任」的口径处理：
// 只有当链的终止根与 ca_file 中某张证书完全同一（issuer+serial）时，才把
// UNTRUSTEDROOT 这一项豁免——其余错误（过期/用途/签名/主机名）照旧致命。
static bool qrt_tls_win_root_pinned(PCCERT_CHAIN_CONTEXT chain, HCERTSTORE trusted)
{
    if (chain == nullptr || chain->cChain < 1 || trusted == nullptr)
        return false;
    const CERT_SIMPLE_CHAIN *sc = chain->rgpChain[0];
    if (sc == nullptr || sc->cElement < 1)
        return false;
    PCCERT_CHAIN_ELEMENT root_el = sc->rgpElement[sc->cElement - 1];
    if (root_el == nullptr || root_el->pCertContext == nullptr)
        return false;
    PCCERT_CONTEXT c = nullptr;
    bool found = false;
    for (;;)
    {
        c = CertEnumCertificatesInStore(trusted, c);
        if (c == nullptr)
            break; // 枚举结束（上下文已由 API 释放）
        if (CertCompareCertificate(X509_ASN_ENCODING, root_el->pCertContext->pCertInfo,
                                   c->pCertInfo))
        {
            found = true;
            CertFreeCertificateContext(c);
            break;
        }
    }
    return found;
}

// ---- 校验：链 + 主机名（verify=true 的唯一入口）----
static bool qrt_tls_win_verify(PCCERT_CONTEXT cert, const char *name,
                               const char *ca_file)
{
    HCERTSTORE extra = nullptr;
    if (ca_file != nullptr && ca_file[0] != 0)
    {
        extra = qrt_tls_win_load_ca(ca_file);
        if (extra == nullptr)
        {
            qrt_tls_seterr2("verify", "cannot load ca_file as PEM certificates");
            return false;
        }
    }

    CERT_CHAIN_PARA para;
    std::memset(&para, 0, sizeof(para));
    para.cbSize = static_cast<DWORD>(sizeof(para));
    LPSTR oid = const_cast<LPSTR>(szOID_PKIX_KP_SERVER_AUTH);
    para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    para.RequestedUsage.Usage.cUsageIdentifier = 1;
    para.RequestedUsage.Usage.rgpszUsageIdentifier = &oid;

    PCCERT_CHAIN_CONTEXT chain = nullptr;
    BOOL got = CertGetCertificateChain(nullptr, cert, nullptr, extra, &para, 0,
                                       nullptr, &chain);
    if (!got || chain == nullptr)
    {
        if (extra != nullptr)
            CertCloseStore(extra, 0);
        qrt_tls_seterr2("verify", "cannot build certificate chain");
        return false;
    }

    CERT_CHAIN_POLICY_PARA pp;
    std::memset(&pp, 0, sizeof(pp));
    pp.cbSize = static_cast<DWORD>(sizeof(pp));
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA sslp;
    std::memset(&sslp, 0, sizeof(sslp));
    sslp.cbSize = static_cast<DWORD>(sizeof(sslp));
    sslp.dwAuthType = AUTHTYPE_SERVER;
    sslp.fdwChecks = 0;
    sslp.pwszServerName = nullptr; // 主机名由本文件统一按 SAN 校验（跨平台同口径）
    pp.pvExtraPolicyPara = &sslp;

    CERT_CHAIN_POLICY_STATUS ps;
    std::memset(&ps, 0, sizeof(ps));
    ps.cbSize = static_cast<DWORD>(sizeof(ps));
    BOOL evaluated = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain,
                                                      &pp, &ps);
    DWORD chain_err = evaluated ? ps.dwError : static_cast<DWORD>(GetLastError());
    if (!evaluated && chain_err == 0)
        chain_err = static_cast<DWORD>(E_FAIL);
    // 私有 CA：只豁免「根不在系统信任库」这一项（见上面的口径说明）。
    if (chain_err == static_cast<DWORD>(CERT_E_UNTRUSTEDROOT) && extra != nullptr &&
        qrt_tls_win_root_pinned(chain, extra))
        chain_err = 0;

    CertFreeCertificateChain(chain);
    if (extra != nullptr)
        CertCloseStore(extra, 0);

    if (chain_err != 0)
    {
        const char *txt = qrt_tls_win_cert_error_text(chain_err);
        if (txt != nullptr)
            qrt_tls_seterr2("verify", txt);
        else
            qrt_tls_seterr_code("verify", "certificate chain not trusted",
                                static_cast<long>(chain_err));
        return false;
    }

    bool has_san = false;
    if (!qrt_tls_win_cert_match_name(cert, name, &has_san))
    {
        qrt_tls_seterr2("verify", "hostname mismatch");
        return false;
    }
    return true;
}

// ---- 诊断：对端主体 / 协商套件 ----
static void qrt_tls_win_fill_subject(PCCERT_CONTEXT cert, char *out, int cap)
{
    if (out == nullptr || cap <= 0)
        return;
    out[0] = 0;
    if (cert == nullptr)
        return;
    wchar_t wbuf[512];
    wbuf[0] = 0;
    if (CertGetNameStringW(cert, CERT_NAME_RDN_TYPE, 0, nullptr, wbuf,
                           DWORD(sizeof(wbuf) / sizeof(wbuf[0]))) > 1)
        qrt_tls_w2u(wbuf, out, cap);
}

static const char *qrt_tls_win_proto_name(DWORD p)
{
    switch (p)
    {
    case 0x00000301:
        return "TLS1.0";
    case 0x00000302:
        return "TLS1.1";
    case 0x00000303:
        return "TLS1.2";
    case 0x00000304:
        return "TLS1.3";
    case 0x00000A00:
        return "TLS1.0";
    case 0x00000A01:
        return "TLS1.1";
    case 0x00000A02:
        return "TLS1.2";
    case 0x00000A03:
        return "TLS1.3";
    case 0x00000800: // SP_PROT_TLS1_2_CLIENT
    case 0x00000400: // SP_PROT_TLS1_2_SERVER
    case 0x00000C00: // SP_PROT_TLS1_2
        return "TLS1.2";
    case 0x00002000: // SP_PROT_TLS1_3_CLIENT
    case 0x00001000: // SP_PROT_TLS1_3_SERVER
    case 0x00003000: // SP_PROT_TLS1_3
        return "TLS1.3";
    default:
        return nullptr;
    }
}

static void qrt_tls_win_fill_cipher(QrtTls *t)
{
    t->cipher[0] = 0;
    // 首选 CIPHER_INFO：直接给出套件名（如 TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384）
    SecPkgContext_CipherInfo ci;
    std::memset(&ci, 0, sizeof(ci));
    ci.dwVersion = SECPKGCONTEXT_CIPHERINFO_V1;
    if (QueryContextAttributesW(&t->ctx, SECPKG_ATTR_CIPHER_INFO, &ci) == SEC_E_OK)
    {
        char suite[96];
        qrt_tls_w2u(ci.szCipherSuite, suite, static_cast<int>(sizeof(suite)));
        const char *proto = qrt_tls_win_proto_name(ci.dwProtocol);
        std::snprintf(t->cipher, sizeof(t->cipher), "%s %s", proto ? proto : "TLS",
                      suite[0] ? suite : "unknown");
        return;
    }
    SecPkgContext_ConnectionInfoEx info_ex;
    std::memset(&info_ex, 0, sizeof(info_ex));
    info_ex.dwVersion = SECPKGCONTEXT_CONNECTION_INFO_EX_V1;
    if (QueryContextAttributesW(&t->ctx, SECPKG_ATTR_CONNECTION_INFO_EX, &info_ex) ==
        SEC_E_OK)
    {
        char cipher[96];
        char exch[64];
        char hash[64];
        qrt_tls_w2u(info_ex.szCipher, cipher, static_cast<int>(sizeof(cipher)));
        qrt_tls_w2u(info_ex.szExchange, exch, static_cast<int>(sizeof(exch)));
        qrt_tls_w2u(info_ex.szHash, hash, static_cast<int>(sizeof(hash)));
        const char *proto = qrt_tls_win_proto_name(info_ex.dwProtocol);
        std::snprintf(t->cipher, sizeof(t->cipher), "%s %s-%s-%s",
                      proto ? proto : "TLS",
                      exch[0] ? exch : "?",
                      cipher[0] ? cipher : "?",
                      hash[0] ? hash : "?");
        return;
    }
    SecPkgContext_ConnectionInfo info;
    std::memset(&info, 0, sizeof(info));
    if (QueryContextAttributesW(&t->ctx, SECPKG_ATTR_CONNECTION_INFO, &info) ==
        SEC_E_OK)
    {
        const char *proto = qrt_tls_win_proto_name(info.dwProtocol);
        std::snprintf(t->cipher, sizeof(t->cipher), "%s cipher=0x%04lx strength=%lu",
                      proto ? proto : "TLS",
                      static_cast<unsigned long>(info.aiCipher),
                      static_cast<unsigned long>(info.dwCipherStrength));
    }
}

// ---- 握手 ----
// alpn：0={h2,http/1.1} 1=仅 http/1.1 2=仅 h2（见 qrt_tls_alpn_blob）
static bool qrt_tls_win_handshake(QrtTls *t, const char *name, bool verify,
                                  const char *ca_file, int alpn)
{
    SCHANNEL_CRED sc;
    std::memset(&sc, 0, sizeof(sc));
    sc.dwVersion = SCHANNEL_CRED_VERSION;
    sc.grbitEnabledProtocols = static_cast<DWORD>(SP_PROT_TLS1_2_CLIENT) |
                               static_cast<DWORD>(SP_PROT_TLS1_3_CLIENT);
    sc.dwFlags = SCH_USE_STRONG_CRYPTO;

    TimeStamp expiry;
    std::memset(&expiry, 0, sizeof(expiry));
    wchar_t wpkg[128];
    qrt_tls_u2w("Microsoft Unified Security Protocol Provider", wpkg,
                static_cast<int>(sizeof(wpkg) / sizeof(wpkg[0])));
    SECURITY_STATUS hs = AcquireCredentialsHandleW(
        nullptr, wpkg, SECPKG_CRED_OUTBOUND, nullptr, &sc,
        nullptr, nullptr, &t->cred, &expiry);
    if (hs != SEC_E_OK)
    {
        // 老系统不认 TLS 1.3 位：退回「仅 TLS 1.2」（仍是规格允许的最低版本）。
        sc.grbitEnabledProtocols = static_cast<DWORD>(SP_PROT_TLS1_2_CLIENT);
        hs = AcquireCredentialsHandleW(nullptr, wpkg,
                                       SECPKG_CRED_OUTBOUND, nullptr, &sc, nullptr,
                                       nullptr, &t->cred, &expiry);
        if (hs != SEC_E_OK)
        {
            qrt_tls_win_seterr_ss("handshake", "AcquireCredentialsHandle", hs);
            return false;
        }
    }
    t->have_cred = true;

    // SNI：主机名才发；IP 不发（规格 §4.1）。
    wchar_t wname[512];
    wname[0] = 0;
    wchar_t *ptarget = nullptr;
    if (name != nullptr && name[0] != 0 && !qrt_tls_is_ipv4(name))
    {
        qrt_tls_u2w(name, wname, static_cast<int>(sizeof(wname) / sizeof(wname[0])));
        if (wname[0] != 0)
            ptarget = wname;
    }

    const DWORD req = static_cast<DWORD>(ISC_REQ_SEQUENCE_DETECT) |
                      static_cast<DWORD>(ISC_REQ_REPLAY_DETECT) |
                      static_cast<DWORD>(ISC_REQ_CONFIDENTIALITY) |
                      static_cast<DWORD>(ISC_REQ_EXTENDED_ERROR) |
                      static_cast<DWORD>(ISC_REQ_STREAM) |
                      static_cast<DWORD>(ISC_REQ_ALLOCATE_MEMORY) |
                      static_cast<DWORD>(ISC_REQ_MANUAL_CRED_VALIDATION);

    // ALPN：按 tls_connect 的偏好声明。手工布局 SEC_APPLICATION_PROTOCOLS
    // （避免 ANYSIZE_ARRAY 结构在不同 SDK 下的对齐差异）。
    //   [0..3]  ProtocolListsSize（本实现沿用旧口径：7 + 协议名列表字节数）
    //   [4..7]  ProtocolExt = 2（ALPN）
    //   [8..9]  ProtocolListSize = 协议名列表字节数
    //   [10..]  <len><name>...
    unsigned char alpn_payload[40];
    std::memset(alpn_payload, 0, sizeof(alpn_payload));
    const int alpn_blob = qrt_tls_alpn_blob(alpn, alpn_payload + 10,
                                           static_cast<int>(sizeof(alpn_payload) - 10));
    if (alpn_blob <= 0)
    {
        qrt_tls_seterr2("handshake", "invalid ALPN preference");
        return false;
    }
    alpn_payload[0] = static_cast<unsigned char>(7 + alpn_blob); // ProtocolListsSize
    alpn_payload[4] = 2;                                          // ALPN 扩展
    alpn_payload[8] = static_cast<unsigned char>(alpn_blob);      // ProtocolListSize
    // cbBuffer 沿用旧实现的口径（sizeof(SecApplicationProtocols)+blob：
    // h2+http/1.1 时正是 11+12=23，与实测可用的旧值逐字节一致）。
    const unsigned long alpn_payload_len =
        static_cast<unsigned long>(11 + alpn_blob);

    DWORD out_flags = 0;
    bool first = true;
    bool done = false;
    uint32_t t0 = qrt_tls_now_ms();

    for (int round = 0; round < 256 && !done; round++)
    {
        SecBuffer out_buf;
        SecBufferDesc out_desc;
        out_buf.BufferType = SECBUFFER_TOKEN;
        out_buf.cbBuffer = 0;
        out_buf.pvBuffer = nullptr;
        out_desc.ulVersion = SECBUFFER_VERSION;
        out_desc.cBuffers = 1;
        out_desc.pBuffers = &out_buf;

        SecBuffer in_bufs[3];
        SecBufferDesc in_desc;
        in_bufs[0].BufferType = SECBUFFER_EMPTY;
        in_bufs[0].cbBuffer = 0;
        in_bufs[0].pvBuffer = nullptr;
        in_bufs[1].BufferType = SECBUFFER_EMPTY;
        in_bufs[1].cbBuffer = 0;
        in_bufs[1].pvBuffer = nullptr;

        const bool have_in = !first;
        if (have_in)
        {
            in_bufs[0].BufferType = SECBUFFER_TOKEN;
            in_bufs[0].cbBuffer = static_cast<unsigned long>(t->rlen);
            in_bufs[0].pvBuffer = t->rec;
            in_desc.ulVersion = SECBUFFER_VERSION;
            in_desc.cBuffers = 2;
            in_desc.pBuffers = in_bufs;
            hs = InitializeSecurityContextW(
                &t->cred, &t->ctx, ptarget, req, 0, 0, &in_desc, 0,
                nullptr, &out_desc, &out_flags, nullptr);
            t->have_ctx = true;
        }
        else
        {
            // 首次调用带 ALPN 列表（后续轮次输入改为握手 token）
            in_bufs[0].BufferType = SECBUFFER_APPLICATION_PROTOCOLS;
            in_bufs[0].cbBuffer = alpn_payload_len;
            in_bufs[0].pvBuffer = alpn_payload;
            in_desc.ulVersion = SECBUFFER_VERSION;
            in_desc.cBuffers = 1;
            in_desc.pBuffers = in_bufs;
            hs = InitializeSecurityContextW(
                &t->cred, nullptr, ptarget, req, 0, 0, &in_desc, 0,
                &t->ctx, &out_desc, &out_flags, nullptr);
            first = false;
            t->have_ctx = true;
        }

        // 送出本轮的握手 token（含 close_notify 之外的 Finished）
        if (out_buf.pvBuffer != nullptr)
        {
            bool sent = true;
            if (out_buf.cbBuffer > 0)
                sent = qrt_tls_raw_send_all(t, static_cast<const char *>(out_buf.pvBuffer),
                                            static_cast<int>(out_buf.cbBuffer),
                                            "handshake");
            FreeContextBuffer(out_buf.pvBuffer);
            out_buf.pvBuffer = nullptr;
            if (!sent)
                return false;
        }

        // 消费输入缓冲：EXTRA = 未被吃掉的后续记录
        if (have_in)
        {
            char *extra = nullptr;
            unsigned long elen = 0;
            for (int i = 0; i < 2; i++)
            {
                if (in_bufs[i].BufferType == SECBUFFER_EXTRA)
                {
                    extra = static_cast<char *>(in_bufs[i].pvBuffer);
                    elen = in_bufs[i].cbBuffer;
                }
            }
            if (hs != SEC_E_INCOMPLETE_MESSAGE)
                t->rlen = qrt_tls_take_extra(t, extra, elen);
        }

        if (hs == SEC_E_OK)
        {
            done = true;
            SecPkgContext_ApplicationProtocol ap;
            std::memset(&ap, 0, sizeof(ap));
            if (QueryContextAttributesW(&t->ctx, SECPKG_ATTR_APPLICATION_PROTOCOL,
                                        &ap) == SEC_E_OK &&
                ap.ProtoNegoStatus == SecApplicationProtocolNegotiationStatus_Success &&
                ap.ProtocolIdSize > 0 && ap.ProtocolIdSize < sizeof(t->alpn))
            {
                std::memcpy(t->alpn, ap.ProtocolId, ap.ProtocolIdSize);
                t->alpn[ap.ProtocolIdSize] = 0;
            }
            break;
        }
        if (hs == SEC_I_INCOMPLETE_CREDENTIALS)
        {
            qrt_tls_seterr2("handshake", "server requested a client certificate (mTLS not supported)");
            return false;
        }
        if (hs != SEC_E_INCOMPLETE_MESSAGE && hs != SEC_I_CONTINUE_NEEDED &&
            hs != SEC_I_RENEGOTIATE)
        {
            qrt_tls_win_seterr_ss("handshake", "InitializeSecurityContext", hs);
            return false;
        }

        // 需要更多握手密文
        if (t->timeout_ms > 0 && qrt_tls_ms_since(t0) >= t->timeout_ms)
        {
            qrt_tls_seterr2("handshake", "timeout");
            return false;
        }
        if (t->rlen >= t->rcap)
        {
            qrt_tls_seterr2("handshake", "handshake record too large");
            return false;
        }
        int n = qrt_tls_raw_recv(t, t->rec + t->rlen, t->rcap - t->rlen, "handshake");
        if (n < 0)
            return false;
        if (n == 0)
        {
            qrt_tls_seterr2("handshake", "connection closed by peer");
            return false;
        }
        t->rlen += n;
    }
    if (!done)
    {
        qrt_tls_seterr2("handshake", "handshake did not converge");
        return false;
    }

    // ---- 记录层参数 ----
    SecPkgContext_StreamSizes sizes;
    std::memset(&sizes, 0, sizeof(sizes));
    hs = QueryContextAttributesW(&t->ctx, SECPKG_ATTR_STREAM_SIZES, &sizes);
    if (hs != SEC_E_OK)
    {
        qrt_tls_win_seterr_ss("handshake", "QueryContextAttributes(STREAM_SIZES)", hs);
        return false;
    }
    t->ss_header = sizes.cbHeader;
    t->ss_trailer = sizes.cbTrailer;
    t->ss_max = sizes.cbMaximumMessage;

    // ---- 对端证书：主体固化 + 校验 ----
    PCCERT_CONTEXT cert = nullptr;
    hs = QueryContextAttributesW(&t->ctx, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &cert);
    if (hs == SEC_E_OK && cert != nullptr)
    {
        qrt_tls_win_fill_subject(cert, t->subj, static_cast<int>(sizeof(t->subj)));
        bool ok = true;
        if (verify)
            ok = qrt_tls_win_verify(cert, name, ca_file);
        CertFreeCertificateContext(cert);
        if (!ok)
            return false;
    }
    else if (verify)
    {
        qrt_tls_seterr2("verify", "peer certificate unavailable");
        return false;
    }

    qrt_tls_win_fill_cipher(t);
    return true;
}

// ---- 记录层：加密 + 发送 ----
static bool qrt_tls_win_send_record(QrtTls *t, const char *data, int len)
{
    const size_t total = static_cast<size_t>(t->ss_header) + static_cast<size_t>(len) +
                         static_cast<size_t>(t->ss_trailer);
    char *buf = static_cast<char *>(qotrt_xalloc(total));
    std::memcpy(buf + t->ss_header, data, static_cast<size_t>(len));

    SecBuffer bufs[4];
    bufs[0].BufferType = SECBUFFER_STREAM_HEADER;
    bufs[0].cbBuffer = t->ss_header;
    bufs[0].pvBuffer = buf;
    bufs[1].BufferType = SECBUFFER_DATA;
    bufs[1].cbBuffer = static_cast<unsigned long>(len);
    bufs[1].pvBuffer = buf + t->ss_header;
    bufs[2].BufferType = SECBUFFER_STREAM_TRAILER;
    bufs[2].cbBuffer = t->ss_trailer;
    bufs[2].pvBuffer = buf + t->ss_header + len;
    bufs[3].BufferType = SECBUFFER_EMPTY;
    bufs[3].cbBuffer = 0;
    bufs[3].pvBuffer = nullptr;
    SecBufferDesc desc;
    desc.ulVersion = SECBUFFER_VERSION;
    desc.cBuffers = 4;
    desc.pBuffers = bufs;

    SECURITY_STATUS ss = EncryptMessage(&t->ctx, 0, &desc, 0);
    if (ss != SEC_E_OK)
    {
        qotrt_xfree(buf, total);
        qrt_tls_win_seterr_ss("send", "EncryptMessage", ss);
        return false;
    }
    const int n = static_cast<int>(bufs[0].cbBuffer + bufs[1].cbBuffer +
                                   bufs[2].cbBuffer);
    bool ok = qrt_tls_raw_send_all(t, buf, n, "send");
    qotrt_xfree(buf, total);
    return ok;
}

// ---- 记录层：解密出一条记录 → 明文进 plain ----
// 返回 1 = 有明文；0 = EOF；-1 = 失败
static int qrt_tls_win_fill_plain(QrtTls *t)
{
    if (t->failed)
        return -1;
    if (t->eof)
        return 0;

    int renegotiates = 0;
    for (;;)
    {
        if (t->rlen > 0)
        {
            SecBuffer bufs[4];
            bufs[0].BufferType = SECBUFFER_DATA;
            bufs[0].cbBuffer = static_cast<unsigned long>(t->rlen);
            bufs[0].pvBuffer = t->rec;
            for (int i = 1; i < 4; i++)
            {
                bufs[i].BufferType = SECBUFFER_EMPTY;
                bufs[i].cbBuffer = 0;
                bufs[i].pvBuffer = nullptr;
            }
            SecBufferDesc desc;
            desc.ulVersion = SECBUFFER_VERSION;
            desc.cBuffers = 4;
            desc.pBuffers = bufs;

            SECURITY_STATUS ss = DecryptMessage(&t->ctx, &desc, 0, nullptr);
            char *data = nullptr;
            int dlen = 0;
            char *extra = nullptr;
            unsigned long elen = 0;
            for (int i = 0; i < 4; i++)
            {
                if (bufs[i].BufferType == SECBUFFER_DATA)
                {
                    data = static_cast<char *>(bufs[i].pvBuffer);
                    dlen = static_cast<int>(bufs[i].cbBuffer);
                }
                else if (bufs[i].BufferType == SECBUFFER_EXTRA)
                {
                    extra = static_cast<char *>(bufs[i].pvBuffer);
                    elen = bufs[i].cbBuffer;
                }
            }

            if (ss == SEC_E_OK || ss == SEC_I_RENEGOTIATE)
            {
                const bool progressed = (data != nullptr && dlen > 0) ||
                                        (extra != nullptr && elen > 0);
                // 顺序纪律：明文必须先 memcpy 出去，再做 EXTRA 前移。
                // EXTRA 的前移目标是 rec[0]；当「一条已解记录 + 后续密文」同在
                // 缓冲里时，前移可能覆盖 data 指向的明文区（records 连续到达即触发）。
                if (data != nullptr && dlen > 0)
                {
                    if (dlen > t->pcap)
                    {
                        qrt_tls_seterr2("recv", "record exceeds plaintext buffer");
                        t->failed = true;
                        return -1;
                    }
                    std::memcpy(t->plain, data, static_cast<size_t>(dlen));
                    t->plen = dlen;
                    t->ppos = 0;
                    t->rlen = qrt_tls_take_extra(t, extra, elen);
                    return 1;
                }
                t->rlen = qrt_tls_take_extra(t, extra, elen);
                // TLS 1.3 的 NewSessionTicket 等后握手段会走 SEC_I_RENEGOTIATE；
                // 记录已被消费，继续解下一条即可（重协商本身不支持）。
                if (ss == SEC_I_RENEGOTIATE)
                {
                    if (!progressed || ++renegotiates > 8)
                    {
                        qrt_tls_seterr2("recv", "renegotiation is not supported");
                        t->failed = true;
                        return -1;
                    }
                }
                continue;
            }
            if (ss == SEC_I_CONTEXT_EXPIRED)
            {
                t->rlen = 0;
                t->eof = true;
                return 0;
            }
            if (ss != SEC_E_INCOMPLETE_MESSAGE)
            {
                qrt_tls_win_seterr_ss("recv", "DecryptMessage", ss);
                t->failed = true;
                return -1;
            }
            // 记录不完整：补读密文后重试（rlen 保持不变）
        }

        if (t->rlen >= t->rcap)
        {
            qrt_tls_seterr2("recv", "record buffer full");
            t->failed = true;
            return -1;
        }
        int n = qrt_tls_raw_recv(t, t->rec + t->rlen, t->rcap - t->rlen, "recv");
        if (n < 0)
        {
            t->failed = true;
            return -1;
        }
        if (n == 0)
        {
            // 无 close_notify 的 TCP EOF：按 EOF 处理（读取方拿到 ""）
            t->eof = true;
            return 0;
        }
        t->rlen += n;
    }
}

// ---- 关闭（尽力发 close_notify）----
static void qrt_tls_win_shutdown(QrtTls *t)
{
    if (t->have_ctx)
    {
        if (!t->failed && t->ss_header > 0)
        {
            DWORD type = SCHANNEL_SHUTDOWN;
            SecBuffer ctl;
            ctl.BufferType = SECBUFFER_TOKEN;
            ctl.cbBuffer = static_cast<unsigned long>(sizeof(type));
            ctl.pvBuffer = &type;
            SecBufferDesc ctld;
            ctld.ulVersion = SECBUFFER_VERSION;
            ctld.cBuffers = 1;
            ctld.pBuffers = &ctl;
            if (ApplyControlToken(&t->ctx, &ctld) == SEC_E_OK)
            {
                DWORD flags = 0;
                SecBuffer out_buf;
                out_buf.BufferType = SECBUFFER_TOKEN;
                out_buf.cbBuffer = 0;
                out_buf.pvBuffer = nullptr;
                SecBufferDesc out_desc;
                out_desc.ulVersion = SECBUFFER_VERSION;
                out_desc.cBuffers = 1;
                out_desc.pBuffers = &out_buf;
                const DWORD req = static_cast<DWORD>(ISC_REQ_SEQUENCE_DETECT) |
                                  static_cast<DWORD>(ISC_REQ_REPLAY_DETECT) |
                                  static_cast<DWORD>(ISC_REQ_CONFIDENTIALITY) |
                                  static_cast<DWORD>(ISC_REQ_EXTENDED_ERROR) |
                                  static_cast<DWORD>(ISC_REQ_STREAM) |
                                  static_cast<DWORD>(ISC_REQ_ALLOCATE_MEMORY);
                if (InitializeSecurityContextW(&t->cred, &t->ctx, nullptr, req, 0, 0,
                                               nullptr, 0, nullptr, &out_desc, &flags,
                                               nullptr) == SEC_E_OK &&
                    out_buf.pvBuffer != nullptr && out_buf.cbBuffer > 0)
                {
                    qrt_tls_raw_send_all(
                        t, static_cast<const char *>(out_buf.pvBuffer),
                        static_cast<int>(out_buf.cbBuffer), "close");
                }
                if (out_buf.pvBuffer != nullptr)
                    FreeContextBuffer(out_buf.pvBuffer);
            }
        }
        DeleteSecurityContext(&t->ctx);
        t->have_ctx = false;
    }
    if (t->have_cred)
    {
        FreeCredentialsHandle(&t->cred);
        t->have_cred = false;
    }
}

#endif // _WIN32

// ================================================================ POSIX 后端（OpenSSL）
#if !defined(_WIN32)

// 阻塞 fd + SO_RCVTIMEO/SO_SNDTIMEO 下，SSL_read/write 靠 WANT_* 报超时；
// 这里用剩余时间做 select 让重试有界（规格 §5.4：不允许无界重试）。
static bool qrt_tls_posix_wait(qrt_net_sock_t fd, bool for_read, int32_t left_ms)
{
    fd_set rs;
    fd_set ws;
    FD_ZERO(&rs);
    FD_ZERO(&ws);
    if (for_read)
        FD_SET(fd, &rs);
    else
        FD_SET(fd, &ws);
    struct timeval tv;
    if (left_ms < 0)
        left_ms = 0;
    tv.tv_sec = static_cast<long>(left_ms / 1000);
    tv.tv_usec = static_cast<long>((left_ms % 1000) * 1000);
    int n;
    do
    {
        n = ::select(fd + 1, for_read ? &rs : nullptr, for_read ? nullptr : &ws,
                     nullptr, &tv);
    } while (n < 0 && errno == EINTR);
    return n > 0;
}

// OpenSSL 错误栈 → qotrt_tls_err（`stage: detail`）
static void qrt_tls_posix_seterr(const char *stage, const char *what, long code)
{
    char detail[160];
    unsigned long e = ERR_get_error();
    char ossl[128];
    ossl[0] = 0;
    if (e != 0)
        ERR_error_string_n(e, ossl, sizeof(ossl));
    if (ossl[0] != 0)
        std::snprintf(detail, sizeof(detail), "%s: %s (%s)", what, ossl,
                      code != 0 ? "syscall" : "ssl");
    else if (code != 0)
        std::snprintf(detail, sizeof(detail), "%s: errno %ld", what, code);
    else
        std::snprintf(detail, sizeof(detail), "%s", what);
    qrt_tls_seterr2(stage, detail);
    ERR_clear_error();
}

static bool qrt_tls_posix_handshake(QrtTls *t, const char *name, bool verify,
                                    const char *ca_file, int alpn)
{
    ERR_clear_error();
    OPENSSL_init_ssl(0, nullptr); // 幂等；进程内自然只生效一次

    t->ssl_ctx = SSL_CTX_new(TLS_client_method());
    if (t->ssl_ctx == nullptr)
    {
        qrt_tls_posix_seterr("handshake", "SSL_CTX_new", 0);
        return false;
    }
    if (SSL_CTX_set_min_proto_version(t->ssl_ctx, TLS1_2_VERSION) != 1)
    {
        qrt_tls_posix_seterr("handshake", "SSL_CTX_set_min_proto_version", 0);
        return false;
    }
    // ALPN：按偏好声明（TLS 1.2+ 必需）。std/net 只讲 HTTP/1.1，必须只要
    // http/1.1 —— 服务器选中 h2 后收到 HTTP/1.1 请求会直接拒绝。
    {
        // 禁止函数内 static：qotrt_lib.cpp 会把 static 翻成 extern "C"。
        unsigned char alpn_list[24];
        const int alpn_len = qrt_tls_alpn_blob(alpn, alpn_list,
                                              static_cast<int>(sizeof(alpn_list)));
        if (alpn_len <= 0)
        {
            qrt_tls_seterr2("handshake", "invalid ALPN preference");
            return false;
        }
        SSL_CTX_set_alpn_protos(t->ssl_ctx, alpn_list,
                                static_cast<unsigned int>(alpn_len));
    }
    if (verify)
    {
        if (ca_file != nullptr && ca_file[0] != 0)
        {
            if (SSL_CTX_load_verify_locations(t->ssl_ctx, ca_file, nullptr) != 1)
            {
                qrt_tls_seterr2("verify", "cannot load ca_file");
                return false;
            }
        }
        else if (SSL_CTX_set_default_verify_paths(t->ssl_ctx) != 1)
        {
            qrt_tls_seterr2("verify", "cannot load system CA paths");
            return false;
        }
        SSL_CTX_set_verify(t->ssl_ctx, SSL_VERIFY_PEER, nullptr);
    }
    else
    {
        SSL_CTX_set_verify(t->ssl_ctx, SSL_VERIFY_NONE, nullptr);
    }

    t->ssl = SSL_new(t->ssl_ctx);
    if (t->ssl == nullptr)
    {
        qrt_tls_posix_seterr("handshake", "SSL_new", 0);
        return false;
    }
    if (SSL_set_fd(t->ssl, static_cast<int>(t->fd)) != 1)
    {
        qrt_tls_posix_seterr("handshake", "SSL_set_fd", 0);
        return false;
    }
    if (name != nullptr && name[0] != 0 && !qrt_tls_is_ipv4(name))
    {
        // SNI：仅主机名；IP 不发（规格 §4.1）
        SSL_set_tlsext_host_name(t->ssl, name);
    }
    if (verify && name != nullptr && name[0] != 0)
    {
        X509_VERIFY_PARAM *param = SSL_get0_param(t->ssl);
        X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
        unsigned char ip[4];
        if (qrt_tls_parse_ipv4(name, ip))
        {
            if (X509_VERIFY_PARAM_set1_ip_asc(param, name) != 1)
            {
                qrt_tls_seterr2("verify", "cannot set IP for verification");
                return false;
            }
        }
        else if (X509_VERIFY_PARAM_set1_host(param, name, 0) != 1)
        {
            qrt_tls_seterr2("verify", "cannot set hostname for verification");
            return false;
        }
    }
    SSL_set_connect_state(t->ssl);

    uint32_t t0 = qrt_tls_now_ms();
    for (;;)
    {
        int r = SSL_connect(t->ssl);
        if (r == 1)
            break;
        int se = SSL_get_error(t->ssl, r);
        if (se == SSL_ERROR_WANT_READ || se == SSL_ERROR_WANT_WRITE)
        {
            int32_t used = qrt_tls_ms_since(t0);
            int32_t left = (t->timeout_ms > 0) ? (t->timeout_ms - used) : -1;
            if (t->timeout_ms > 0 && left <= 0)
            {
                qrt_tls_seterr2("handshake", "timeout");
                return false;
            }
            if (!qrt_tls_posix_wait(t->fd, se == SSL_ERROR_WANT_READ, left))
            {
                qrt_tls_seterr2("handshake", "timeout");
                return false;
            }
            continue;
        }
        if (se == SSL_ERROR_SYSCALL && qrt_tls_sock_err_timeout(errno))
        {
            qrt_tls_seterr2("handshake", "timeout");
            return false;
        }
        long vfy = SSL_get_verify_result(t->ssl);
        if (vfy != X509_V_OK)
        {
            char detail[192];
            std::snprintf(detail, sizeof(detail), "%s",
                          X509_verify_cert_error_string(vfy));
            qrt_tls_seterr2("verify", detail);
            return false;
        }
        qrt_tls_posix_seterr("handshake", "SSL_connect", static_cast<long>(errno));
        return false;
    }

    // ALPN 协商结果（"h2" / "http/1.1" / ""）
    {
        const unsigned char *sel = nullptr;
        unsigned sel_len = 0;
        SSL_get0_alpn_selected(t->ssl, &sel, &sel_len);
        if (sel != nullptr && sel_len > 0 && sel_len < sizeof(t->alpn))
        {
            std::memcpy(t->alpn, sel, sel_len);
            t->alpn[sel_len] = 0;
        }
    }

    // 诊断：对端主体 / 协商套件
    // OpenSSL 3.0 才有 SSL_get1_peer_certificate；1.1.1 用 SSL_get_peer_certificate
    // （两者都返回持有引用的 X509*，用完必须 X509_free）。
#if defined(OPENSSL_VERSION_NUMBER) && OPENSSL_VERSION_NUMBER >= 0x30000000L
    X509 *cert = SSL_get1_peer_certificate(t->ssl);
#else
    X509 *cert = SSL_get_peer_certificate(t->ssl);
#endif
    if (cert != nullptr)
    {
        char *line = X509_NAME_oneline(X509_get_subject_name(cert), nullptr, 0);
        if (line != nullptr)
        {
            std::snprintf(t->subj, sizeof(t->subj), "%s", line);
            OPENSSL_free(line);
        }
        // 复核主机名（与链校验同一条路径，但显式区分错误面）
        if (verify && name != nullptr && name[0] != 0)
        {
            unsigned char ip[4];
            int ok_name;
            if (qrt_tls_parse_ipv4(name, ip))
                ok_name = X509_check_ip_asc(cert, name, 0);
            else
                ok_name = X509_check_host(cert, name, 0,
                                          X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS,
                                          nullptr);
            if (ok_name != 1)
            {
                X509_free(cert);
                qrt_tls_seterr2("verify", "hostname mismatch");
                return false;
            }
        }
        X509_free(cert);
    }
    else if (verify)
    {
        qrt_tls_seterr2("verify", "peer certificate unavailable");
        return false;
    }
    std::snprintf(t->cipher, sizeof(t->cipher), "%s %s",
                  SSL_get_version(t->ssl), SSL_get_cipher_name(t->ssl));
    return true;
}

static int qrt_tls_posix_read(QrtTls *t, char *buf, int cap)
{
    uint32_t t0 = qrt_tls_now_ms();
    for (;;)
    {
        ERR_clear_error();
        int n = SSL_read(t->ssl, buf, cap);
        if (n > 0)
            return n;
        int se = SSL_get_error(t->ssl, n);
        if (se == SSL_ERROR_ZERO_RETURN)
            return 0;
        if (se == SSL_ERROR_SYSCALL && n == 0)
            return 0; // 无 close_notify 的对端关闭
        if (se == SSL_ERROR_WANT_READ || se == SSL_ERROR_WANT_WRITE)
        {
            int32_t used = qrt_tls_ms_since(t0);
            int32_t left = (t->timeout_ms > 0) ? (t->timeout_ms - used) : -1;
            if (t->timeout_ms > 0 && left <= 0)
            {
                qrt_tls_seterr2("recv", "timeout");
                return -1;
            }
            if (!qrt_tls_posix_wait(t->fd, se == SSL_ERROR_WANT_READ, left))
            {
                qrt_tls_seterr2("recv", "timeout");
                return -1;
            }
            continue;
        }
        if (se == SSL_ERROR_SYSCALL && qrt_tls_sock_err_timeout(errno))
        {
            qrt_tls_seterr2("recv", "timeout");
            return -1;
        }
        qrt_tls_posix_seterr("recv", "SSL_read", static_cast<long>(errno));
        return -1;
    }
}

static bool qrt_tls_posix_write(QrtTls *t, const char *buf, int len)
{
    int off = 0;
    uint32_t t0 = qrt_tls_now_ms();
    while (off < len)
    {
        ERR_clear_error();
        int n = SSL_write(t->ssl, buf + off, len - off);
        if (n > 0)
        {
            off += n;
            continue;
        }
        int se = SSL_get_error(t->ssl, n);
        if (se == SSL_ERROR_WANT_READ || se == SSL_ERROR_WANT_WRITE)
        {
            int32_t used = qrt_tls_ms_since(t0);
            int32_t left = (t->timeout_ms > 0) ? (t->timeout_ms - used) : -1;
            if (t->timeout_ms > 0 && left <= 0)
            {
                qrt_tls_seterr2("send", "timeout");
                return false;
            }
            if (!qrt_tls_posix_wait(t->fd, se == SSL_ERROR_WANT_READ, left))
            {
                qrt_tls_seterr2("send", "timeout");
                return false;
            }
            continue;
        }
        if (se == SSL_ERROR_SYSCALL && qrt_tls_sock_err_timeout(errno))
        {
            qrt_tls_seterr2("send", "timeout");
            return false;
        }
        qrt_tls_posix_seterr("send", "SSL_write", static_cast<long>(errno));
        return false;
    }
    return true;
}

static void qrt_tls_posix_shutdown(QrtTls *t)
{
    if (t->ssl != nullptr)
    {
        if (!t->failed)
            SSL_shutdown(t->ssl); // 尽力而为（一次调用即可，不阻塞等待对端）
        SSL_free(t->ssl);
        t->ssl = nullptr;
    }
    if (t->ssl_ctx != nullptr)
    {
        SSL_CTX_free(t->ssl_ctx);
        t->ssl_ctx = nullptr;
    }
}

#endif // !_WIN32

// ================================================================ 对外接口

static const char *qotrt_tls_last_error_text()
{
    return qotrt_tls_err;
}

// 建立 TLS 会话（fd 必须已连好；失败返回 nullptr，错误已写入 qotrt_tls_err）
// alpn：0={h2,http/1.1} 1=仅 http/1.1 2=仅 h2
static QrtTls *qrt_tls_open(qrt_net_sock_t fd, const char *name, bool verify,
                            int32_t timeout_ms, const char *ca_file, int alpn = 0)
{
    qotrt_tls_err[0] = 0;
    if (fd == QRT_NET_SOCK_INVALID)
    {
        qrt_tls_seterr2("tcp", "invalid socket");
        return nullptr;
    }
    QrtTls *t = static_cast<QrtTls *>(qotrt_xalloc(sizeof(QrtTls)));
    std::memset(t, 0, sizeof(*t));
    t->fd = fd;
    t->verify = verify;
    t->timeout_ms = timeout_ms > 0 ? timeout_ms : 0;
    if (!qrt_tls_alloc_buffers(t))
    {
        qotrt_xfree(t, sizeof(QrtTls));
        qrt_tls_seterr2("tls", "out of memory");
        return nullptr;
    }
    if (t->timeout_ms > 0)
        qrt_tls_set_sock_timeout(fd, t->timeout_ms);

    bool ok;
#if defined(_WIN32)
    ok = qrt_tls_win_handshake(t, name, verify, ca_file, alpn);
#else
    ok = qrt_tls_posix_handshake(t, name, verify, ca_file, alpn);
#endif
    if (!ok)
    {
        // 失败路径：关闭 TLS 并释放（fd 由调用方关）
        if (t->plain != nullptr)
            qotrt_xfree(t->plain, static_cast<size_t>(t->pcap));
        if (t->rec != nullptr)
            qotrt_xfree(t->rec, static_cast<size_t>(t->rcap));
#if defined(_WIN32)
        qrt_tls_win_shutdown(t);
#else
        qrt_tls_posix_shutdown(t);
#endif
        qotrt_xfree(t, sizeof(QrtTls));
        return nullptr;
    }
    return t;
}

// 关闭 TLS（发 close_notify + 释放 TLS 资源与结构本身；不关 fd）
static void qrt_tls_close(QrtTls *t)
{
    if (t == nullptr)
        return;
#if defined(_WIN32)
    qrt_tls_win_shutdown(t);
#else
    qrt_tls_posix_shutdown(t);
#endif
    if (t->plain != nullptr)
        qotrt_xfree(t->plain, static_cast<size_t>(t->pcap));
    if (t->rec != nullptr)
        qotrt_xfree(t->rec, static_cast<size_t>(t->rcap));
    qotrt_xfree(t, sizeof(QrtTls));
}

// 发送：返回已交给 TLS 的明文字节数；失败 -1
static int qrt_tls_send(QrtTls *t, const char *data, int len)
{
    if (t == nullptr || t->failed || t->eof)
        return -1;
    if (len <= 0)
        return 0;
#if defined(_WIN32)
    int off = 0;
    while (off < len)
    {
        int chunk = len - off;
        if (t->ss_max > 0 && static_cast<unsigned long>(chunk) > t->ss_max)
            chunk = static_cast<int>(t->ss_max);
        if (!qrt_tls_win_send_record(t, data + off, chunk))
        {
            t->failed = true;
            return -1;
        }
        off += chunk;
    }
    return off;
#else
    if (!qrt_tls_posix_write(t, data, len))
    {
        t->failed = true;
        return -1;
    }
    return len;
#endif
}

// 接收：>0 字节；0 = EOF；-1 = 失败（socket_recv 契约把 0/-1 都映射成 ""）
static int qrt_tls_recv(QrtTls *t, char *buf, int want)
{
    if (t == nullptr || buf == nullptr || want <= 0)
        return 0;
    if (t->ppos < t->plen)
    {
        int n = t->plen - t->ppos;
        if (n > want)
            n = want;
        std::memcpy(buf, t->plain + t->ppos, static_cast<size_t>(n));
        t->ppos += n;
        if (t->ppos >= t->plen)
        {
            t->ppos = 0;
            t->plen = 0;
        }
        return n;
    }
#if defined(_WIN32)
    int r = qrt_tls_win_fill_plain(t);
    if (r <= 0)
        return r;
#else
    int n = qrt_tls_posix_read(t, t->plain, t->pcap);
    if (n <= 0)
    {
        if (n == 0)
            t->eof = true;
        return n;
    }
    t->plen = n;
    t->ppos = 0;
#endif
    int n2 = t->plen - t->ppos;
    if (n2 > want)
        n2 = want;
    std::memcpy(buf, t->plain + t->ppos, static_cast<size_t>(n2));
    t->ppos += n2;
    if (t->ppos >= t->plen)
    {
        t->ppos = 0;
        t->plen = 0;
    }
    return n2;
}

// 已解密、尚未读走的明文字节数
static int32_t qrt_tls_pending(QrtTls *t)
{
    if (t == nullptr)
        return 0;
    return t->plen - t->ppos;
}

static void qrt_tls_peer_subject(QrtTls *t, char *out, int cap)
{
    if (out == nullptr || cap <= 0)
        return;
    out[0] = 0;
    if (t == nullptr)
        return;
    std::snprintf(out, static_cast<size_t>(cap), "%s", t->subj);
}

static void qrt_tls_cipher(QrtTls *t, char *out, int cap)
{
    if (out == nullptr || cap <= 0)
        return;
    out[0] = 0;
    if (t == nullptr)
        return;
    std::snprintf(out, static_cast<size_t>(cap), "%s", t->cipher);
}

#endif // QOT_TLS_H_INCLUDED
