# qotweb 架构与适配器接入契约

本文说明三件事：引擎怎么分层、请求/响应契约是什么、**未来接一台新服务器时
需要做什么**。目标是把"改服务器"变成"加一个文件"，而不是重新设计引擎。

---

## 1. 目标与非目标

**目标**

- 与传输层无关的引擎核心：输入 `Request` dict，输出 `Response` dict；
- 窄而稳定的契约（字段固定、错误形状固定），不绑死 HTTP/1.0 细节；
- 中间件、路由、会话、静态文件都可以通过注入进入 app；
- 请求态只存在于 `ctx` / `session`，app 上只有"表"和"配置"。

**非目标（首期）**

- HTML 模板 / SSR / 静态页面生成（前端由别的系统负责）；
- PHP 语法兼容、超级全局变量、`<?php ?>`；
- CGI / FPM 协议本身（只保留接入边界）；
- HTTPS / WebSocket / HTTP/2 / 连接池调优；
- ORM、SQL 抽象、迁移、配置中心。

---

## 2. 分层

```
examples/hello/main.qot        ← 业务：注册中间件与路由
        │  qotweb##route / use
        ▼
engine/*                       ← 纯 QOT 核心：只认 dict，不碰连接
        │  qotweb##handle(app, req) -> res
        ▼
adapters/dev_http.qot          ← 唯一处理字节流/连接/超时的文件
        │  socket_* 与报文编解码
        ▼
qotc run  /  未来 CGI、FPM、原生服务器模块
```

依赖方向只有一条：`examples → adapters → engine`。反向依赖不存在，
`engine/` 里也**不出现**任何 `socket_` / `http_` 字样（`engine_core.qot` 会扫描断言）。

---

## 3. 模块清单

| 文件 | 职责 | 依赖 |
|---|---|---|
| `callable.qot` | 函数值调用规约（`call0..call3`） | 无 |
| `response.qot` | 响应构造 + 头部注入防御 | 无 |
| `json_body.qot` | query / form / JSON 解析 | 无 |
| `request.qot` | 请求构造与字段访问、惰性解析回填 | json_body |
| `context.qot` | 每请求上下文、日志/时钟注入 | 无 |
| `errors.qot` | 结构化错误与状态码映射 | response |
| `router.qot` | 路由匹配、404/405、handler 分派 | request/response/errors |
| `session.qot` | 会话抽象 + 文件 store | std/crypto_hash、response |
| `static_file.qot` | 静态文件中间件 | response/errors |
| `middleware.qot` | 洋葱模型执行器 | router |
| `qotweb.qot` | 对外门面、响应规整、统计 | 以上全部 |

> 依赖在源码层面只由 `qotweb.qot` 一处 `require` 表达，其余模块互相"裸调用"。
> 原因见第 9 节（qotc 内联器按路径字符串去重）。

---

## 4. 生命周期

```
app_new(config)         创建 app：config / routes / middlewares / warnings / stats
  use(app, mw)          追加中间件，注册顺序 = 进入顺序
  route(app, m, pat, h) 追加路由；同 method+pattern 覆盖并登记告警
start(app)              建会话目录、打印并清空告警、置 started
handle(app, req)        逐请求：ctx → 中间件链 → 路由 → 响应规整 → session 提交
shutdown(app)           置 started=false（未来可关连接池/落盘）
```

`handle` 的完整流程：

1. `req` 为空时构造一个空请求（防御）；
2. `context##build(app, req)` 建 ctx（注入 `log` / `now_ms`）；
3. `middleware##run(app, ctx)` 走洋葱链，链尾是 `router##dispatch(ctx)`；
4. 任何未捕获异常 → 记 `ctx.log` 并产出 500；
5. 响应规整：`null` 或非 dict → 500；缺 `status`/`headers` 补默认；
6. `session##commit(ctx, res)`（幂等）：脏会话落盘 + 下发 `Set-Cookie`；
7. 统计 `handled` / `failed`；返回 res。

`handle` **不读 stdin、不写 stdout**。日志走 `ctx.log`，缺省实现写 stderr。

---

## 5. 中间件洋葱

签名 `mw(ctx, next) -> res`，`next` 是零参闭包：

```
middleware##run(app, ctx)
  └─ invoke(list, 0, ctx)
       ├─ mw0(ctx, next0)   next0 = () → invoke(list, 1, ctx)
       │    ├─ mw1(ctx, next1)
       │    │    └─ … invoke 越界 → router##dispatch(ctx)
       │    └─ （mw1 返回后）
       └─ （mw0 返回后）
```

- **进入顺序 = attach 顺序**，返回时逆序；
- 中间件可不调 `next` 直接返回 → 短路；
- 404/405 也走同一条返回链，所以日志/头部后处理对"命中/未命中"一致；
- `invoke` 每层递归拥有独立栈帧，`next` 捕获当层下标，不会串层。

会话中间件就是这一层的普通用户：

```
any_t func sess_mw(ctx, next) {
    session##open(ctx, store);
    var res = call0(next);
    return session##commit(ctx, res);
}
```

---

## 6. 路由

模式三种：

| 模式 | 例 | 优先级 |
|---|---|---|
| 精确 | `/health` | 3 |
| 单段参数 | `/notes/:id` | 2 |
| 前缀通配 | `/static/*` | 1 |

匹配算法：

1. 逐条模式对路径求 `match_pattern`；
2. 方法相等且 score ≥ 当前最优 → 更新（同分"后者覆盖"，用于重复注册语义）；
3. 路径有命中但方法都不匹配 → `method_not_allowed`（405，带 `Allow`）；
4. 路径无命中 → `not_found`（404）；
5. 命中 → `request##set_params(req, params)` 后 `handler(ctx)`。

路径比较使用**已解码**的 `path`（适配器负责解码），因此 `%2F` 会被视为分隔符 ——
这是"路径先解码再匹配"的既定口径，写在 README 的限制里。

---

## 7. 会话

核心只依赖 store 的四个动作，由 store dict 里的闭包提供：

| 成员 | 签名 | 说明 |
|---|---|---|
| `load` | `load(id) -> dict \| null` | 读会话数据 |
| `save` | `save(id, data) -> boolean` | 写会话数据 |
| `destroy` | `destroy(id) -> boolean` | 删会话数据 |
| `cookie_name` | 字符串字段 | cookie 名（缺省 `qot_sid`） |

首期文件 store：`<session_dir>/<id>.json`，id = `sha256(secret + 时间 + 进程内序号)`
前 32 位 hex（同时用作路径安全校验：只接受 32 位小写 hex）。

提交语义（`session##commit`）：

- `dirty` 或 `is_new` → 落盘 + `response##set_header(res,"Set-Cookie", ...)`；
- 已提交过则直接返回（幂等，中间件和 `handle` 都可以调）；
- `destroy(ctx)` 删文件并下发 `Max-Age=0` 的过期 cookie。

**安全口径**：不签名、不加密、不做分布式与并发锁，仅本地/开发用途。
换签名 store 只需给一个同形 dict（例如 `load/save/destroy` 改成 Redis 客户端调用），
`engine` 与业务代码零改动。

---

## 8. 适配器契约

### 8.1 一个适配器必须做的三件事

```
原始请求  --翻译-->  Request dict  --qotweb##handle-->  Response dict  --写回--> 原始响应
```

- **只能**调用门面：`qotweb##handle` / `start` / `shutdown` / `request` /
  `error_response` / `config_get`（不得直接调 router/session 内部函数）；
- 必须给 `ctx.log` 与 `ctx.now_ms` 注入真实实现（`serve` 里
  `_dhttp_install_defaults` 会把闭包写进 `app.config`，已注入则不覆盖）；
- 必须对响应头做二次净化（引擎已净化一次，这里是纵深防御）。

### 8.2 `dev_http` 内部

单进程 `socket_select` 循环，每连接一个状态 dict：

| 状态 | 含义 |
|---|---|
| `buf` | 头部累计缓冲（直到出现 `\r\n\r\n`） |
| `head_done` / `head` | 头部已解析（method/target/proto/headers） |
| `need` / `body` | 需要的体长度 / 已收体 |
| `pending_body` / `pending_at` | 无 `Content-Length` 时的静默判定窗口 |
| `draining` / `drained` | 已回错误响应，正在排空剩余字节 |
| `responded` | 已发过响应（防重复） |

硬阈值：`max_head`（超了 400）、`max_body`（超了 413）、`max_conns`（满了不 accept）、
`idle_ms`（每连接读超时）。

413 的流程值得注意：**先回 413，再排空**（最多 `max_body*4 + 1MB`），避免客户端
还在写就吃到 RST 而看不到错误体。`http_smoke` 的 300KB 用例就靠这个。

序列化规则：`Content-Type` 与 `Content-Length` 由适配器统一生成；`Connection: close`；
同名字段用**数组**表达多值（一次写多行，预留给多 `Set-Cookie`）；`HEAD` 只回头部。

### 8.3 接一台新服务器：步骤清单

以"将来接 FPM/原生模块"为例：

1. 新建 `adapters/<server>.qot`；
2. 写一个 `translate_request(raw) -> Request dict`：
   填 `method / target(或 path+query) / headers（键小写）/ body / proto /
   remote_addr / request_id`，其余交给 `qotweb##request`；
3. 写一个 `write_response(res) -> 平台写回`：
   读 `status / headers / body / file`，文件用平台的原生发送（可零拷贝）；
4. 写 `serve(app, opts)`：初始化 → 循环收请求 → `qotweb##handle(app, req)` →
   `write_response`；统计口径保持 `{ok,error,served,bytes_out,peak_conns,errors}`；
5. **不修改 `engine/`**；若发现契约缺口（比如需要 `stream`），先改本文件与
   契约表，再改引擎 —— 契约优先于实现；
6. 加一条 `tests/<server>_smoke.*`，用同一批断言（可复用 `http_smoke.qot` 的
   断言结构，只换传输实现）。

---

## 9. qotc 现状与命名纪律

这一节是踩坑记录，写下来是为了以后新增模块不再重复试错。

1. **模块文本内联**：`require "x.qot"` 把文件内容原地内联；`mod##member`
   代码里替换成 `member`。因此
   - 成员名必须是该模块里**真实存在的顶层函数名**；
   - **所有模块共享一个全局函数命名空间**（跨模块同名 = 重复定义）。
2. **内联按"路径字符串"去重**：同一文件用不同相对拼写 require（`./a.qot`
   vs `../engine/a.qot`）会被当成两份 → 重复定义 + 两份代码。所以本项目的
   依赖只在 `qotweb.qot` 一处 require，适配器不 require 引擎（由宿主文件负责）。
3. **嵌套函数名也参与全局查重**：工厂里的局部函数名（`mw` 等）也要全项目唯一，
   本项目统一前缀（`sess_mw` / `sf_mw` / `t_*` / `smk_*`）。
4. **顶层函数不是一等值**：`var f = top_level_func;` 得 `null`。所以 handler /
   中间件必须写成**闭包**（工厂内的局部函数或 lambda）。
5. **函数体内"局部变量当被调方"不可用**：`var f = dict_get(d,"h"); f(x);`
   运行期报 `call: null function`；而**形参被调方**正常。因此所有"从容器取函数
   再调用"都过 `callable.qot` 的 `call0..call3`。
6. **名字与内建/关键字冲突**：`get`/`push`/`remove` 等历史内建同名会导致
   `unsupported builtin xxx`；`stop` 是关键字。命名前先对照 `builtins.toml`
   与 README 关键字表。
7. **局部变量名撞全局函数名**会触发"函数已重复定义"告警（不致命但噪音大）。
   本项目因此改掉了 `payload` / `route` 这类局部名。
8. **`dict_keys` 形参声明为 `dict`**，传 `any`（如 `dict_get` 的结果）会报类型
   硬错误。取值遍历请用 `dict_items(x)`（形参 `any`，返回 `[[k,v],…]`）。

新增模块时的自检清单：

- [ ] 成员名全局唯一，且不与内建/关键字冲突；
- [ ] 只由 `qotweb.qot` require（不要在兄弟模块里 require）；
- [ ] handler / 中间件一律闭包；
- [ ] 容器内函数调用一律 `callN`；
- [ ] 局部变量名不撞全局函数名；
- [ ] `qotc run qotweb/tests/engine_core.qot` 无非预期告警。

---

## 10. 测试策略

| 层 | 文件 | 做法 |
|---|---|---|
| 核心 | `tests/engine_core.qot` | 进程内自断言：契约字段、路由、中间件顺序、解析、会话、错误、注入防御、engine 纯净性扫描 |
| 端到端 | `tests/http_smoke.qot` + `.bat` | 真起 `qotc` 服务；`std/net` 客户端 + 裸 socket 客户端混合断言（cookie、自定义头、300KB 体） |

设计原则：**核心测试不依赖网络**（用 `contract.qot` 的假请求），端到端测试
不依赖任何第三方工具（纯 QOT 客户端 + 批处理编排）。

---

## 11. 未决问题

1. 会话签名（HMAC）/ 加密与分布式 store 未做，接口已留；
2. 并发模型未定：单线程听起来够用，但真接入多线程宿主时需要明确"ctx 隔离 +
   store 线程安全"契约；
3. 流式响应 / 大文件零拷贝未做：`Response.file` 只给路径，是为此预留的；
4. 请求体分帧在无 `Content-Length` 时用静默窗口，未来服务器适配器应改用
   协议自身分帧；
5. 路由未做正则与主机匹配；`HEAD` 目前不会自动回落到 `GET`。
