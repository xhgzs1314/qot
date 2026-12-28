# qotweb —— QOT 纯后端引擎子项目

`qotweb/` 是 QOT 的**后端脚本引擎**：把 `Request` 规范化成 dict 交给业务代码，
把业务代码返回的 `Response` dict 交回传输层。定位是长期演进的子引擎项目，
不是标准库，也不是模板系统。

明确边界：

- **纯后端**，参考 Node.js/Express/Koa 的 req/res 与中间件、Java Servlet 的
  Filter/Session、C++ 服务端框架的 adapter 边界；
- **没有 HTML 模板、没有 SSR、没有 `<?qot ?>`**：响应只有 JSON / 文本 / 文件；
- HTTP 只是**第一个适配器**，未来接 CGI / FPM / 原生服务器模块时只新增
  `adapters/<server>.qot`，`engine/` 不动；
- 唯一实现与验证工具链是 `qotc`（Python 端不再作为实现或验证入口）。

架构与"如何接一台新服务器"见 [ARCHITECTURE.md](ARCHITECTURE.md)。

---

## 1. 目录

```
qotweb/
├── engine/                    # 纯 QOT 引擎核心（零连接、零字节流）
│   ├── callable.qot           # 函数值调用规约适配层（call0..call3）
│   ├── response.qot           # 规范化响应构造 + 头部注入防御
│   ├── json_body.qot          # query / form / JSON 解析
│   ├── request.qot            # 规范化请求构造与字段访问
│   ├── context.qot            # 每请求上下文（log / now_ms 注入）
│   ├── errors.qot             # 结构化错误 + 状态码映射
│   ├── router.qot             # 路由匹配 + 404/405 分派
│   ├── session.qot            # Session 抽象 + 文件 store
│   ├── static_file.qot        # 静态文件中间件（只读文件，不碰 socket）
│   ├── middleware.qot         # 洋葱模型执行器
│   └── qotweb.qot             # 对外门面（唯一 require 汇聚点）
├── adapters/
│   ├── dev_http.qot           # 开发用 HTTP/1.0 适配器（唯一 socket 入口）
│   └── contract.qot           # 进程内假请求/假响应（证明核心与传输无关）
├── examples/hello/
│   ├── main.qot               # JSON API + 表单 + 会话 + 文件 + 健康探针
│   └── data/note.txt          # 文件响应样例
└── tests/
    ├── engine_core.qot        # 引擎自断言（118 项）
    ├── http_smoke.qot         # 纯 QOT HTTP 客户端（41 项）
    └── http_smoke.bat         # 起服务 → 跑客户端 → 收尾
```

---

## 2. 快速开始

在**仓库根目录**执行：

```bat
rem 1) 引擎核心自断言（不需要网络）
qotc run qotweb/tests/engine_core.qot

rem 2) 端到端 HTTP smoke（自起服务、自跑客户端、自收尾）
qotweb\tests\http_smoke.bat
```

单独跑示例服务：

```bat
set QOTWEB_PORT=18765
set QOTWEB_DURATION_MS=0
qotc run qotweb/examples/hello/main.qot
```

> 为什么用环境变量：`qotc run <src>` 目前不接受脚本参数（未知 `--xxx` 会直接
> 报错），所以示例同时支持两种入口 ——
> **命令行 `--port= / --host= / --duration-ms=`（AOT 产出的 exe 可用）**
> 与 **环境变量 `QOTWEB_PORT / QOTWEB_HOST / QOTWEB_DURATION_MS`（`qotc run` 可用）**。

参数与缺省值：

| 参数 | 环境变量 | 缺省 | 说明 |
|---|---|---|---|
| `--port=` | `QOTWEB_PORT` | `8080` | 监听端口 |
| `--host=` | `QOTWEB_HOST` | `127.0.0.1` | 绑定地址 |
| `--duration-ms=` | `QOTWEB_DURATION_MS` | `0` | `0` = 长期运行；>0 = 到期正常退出并打印统计 |

`http_smoke.bat` 另有 `QOTWEB_SMOKE_PORT`（缺省 `18765`）；端口已被 LISTENING
占用时会直接失败并提示换端口。

---

## 3. 示例路由表

| 方法 | 路径 | 行为 |
|---|---|---|
| GET | `/` | JSON 欢迎信息（name/version/routes） |
| GET | `/hello?name=` | JSON `{"greeted": "..."}`，演示 query 与 `%XX` 解码 |
| POST | `/api/echo` | JSON：回显 form + query + content-type + request_id |
| GET | `/counter` | 会话计数：无 cookie 从 1 开始，同 cookie 连续 +1 |
| GET | `/health` | JSON 健康探针（status/uptime_ms/started） |
| GET | `/file` | 返回 `data/note.txt`（文件响应：核心只给路径） |
| GET | `/static/*` | 静态文件中间件（`data/` 为根，`/static/note.txt`） |
| 其他 | 其他 | 404 JSON；路径命中但方法不符 → 405 JSON + `Allow` |

响应一律是 JSON / 文本 / 文件。会话 cookie 名 `qot_sid`，属性
`Path=/; HttpOnly; SameSite=Lax`（`secure` 由配置开关）。

---

## 4. API 摘要

QOT 的脚本模块在编译期**文本内联**，成员名就是全局函数名，所以调用处写
`模块##成员(...)`、实际解析到同名顶层函数。下表即"调用写法 → 语义"。

### 4.1 门面 `qotweb##`

| 调用 | 说明 |
|---|---|
| `qotweb##app_new(config)` | 新建 app（config 可为 `null`） |
| `qotweb##use(app, mw)` | 注册中间件 `mw(ctx, next) -> res` |
| `qotweb##route(app, method, pattern, handler)` | 注册路由 `handler(ctx) -> res` |
| `qotweb##use_session(app)` | 按 `config.session` 建文件 store 并装会话中间件 |
| `qotweb##use_static(app, root, prefix)` | 装静态文件中间件（prefix 缺省 `/static`） |
| `qotweb##handle(app, req)` | **纯分发**：Request → Response，不碰任何 I/O |
| `qotweb##start(app)` / `qotweb##shutdown(app)` | 只管理注入资源（会话目录、重复路由告警），不监听 |
| `qotweb##request(fields)` | 适配器用的请求构造入口 |
| `qotweb##error_response(status, code, message)` | 适配器在协议层出错时用 |
| `qotweb##config_get(app, key, fallback)` | 读配置 |
| `qotweb##session_store(app)` | 取/建会话 store |
| `qotweb##describe_error(e)` | 异常值 → 可读字符串 |

### 4.2 请求 `request##`

`create(fields)`、`header(req,name)`、`cookie(req,name)`、`form(req)`、
`json_value(req)`、`params(req)`、`set_params(req,params)`、`describe(req)`。

`fields` 可用键：`method / target / path / raw_path / query / headers / cookies /
body / proto / remote_addr / request_id`。给了 `target`（如 `/a?b=c`）就会自动拆出
`raw_path` / `path`（URL 解码）/ `query`。

### 4.3 响应 `response##`

`blank()`、`text(status, body, content_type)`、`json(status, obj)`、
`redirect(status, location)`、`file(status, path, content_type)`、
`error(status, code, message)`、`set_header(res,name,value)`、
`get_header(res,name)`、`has_header(res,name)`。

### 4.4 上下文 `context##`

`build(app, req)`、`log_write(ctx, level, message, fields)`、`now_ms(ctx)`、
`state_get(ctx,key)`、`state_set(ctx,key,value)`。

### 4.5 路由 `router##` / 中间件 `middleware##`

`router##add(app,method,pattern,handler)`、`router##match(app,method,path)`、
`router##dispatch(ctx)`、`router##segments(path)`、`router##pattern_score(pattern)`、
`router##normalize_pattern(pattern)`、`router##match_pattern(pattern,path)`。

`middleware##attach(app,mw)`、`middleware##run(app,ctx)`、`middleware##invoke(list,idx,ctx)`。

### 4.6 会话 `session##`

`store_file(dir, secret, opts)`、`open(ctx, store)`、`read(ctx,key)`、
`write(ctx,key,value)`、`bump(ctx,key,delta)`、`clear(ctx)`、`destroy(ctx)`、
`commit(ctx,res)`、`middleware(store)`、`cookie_name(store)`、
`cookie_value(store,id)`、`valid_id(id)`、`id_new(store)`、
`load(store,id)` / `save(store,id,data)` / `destroy_id(store,id)`。

### 4.7 错误 `errors##`

`bad_request`(400)、`unauthorized`(401)、`forbidden`(403)、`not_found`(404)、
`method_not_allowed(allow)`(405，写 `Allow` 头)、`payload_too_large`(413)、
`internal`(500)、`payload(status,code,message)`。错误体固定为
`{"status":..., "code":"...", "message":"..."}`。

### 4.8 解析 `json_body##` / 静态文件 `static_file##`

`json_body##decode(s)`、`parse_pairs(raw)`、`parse_query(req)`、`parse_form(req)`、
`parse_json(req)`、`content_type(req)`。

`static_file##mount(root, prefix)`、`mime(path)`、`safe_relative(rel)`。

### 4.9 适配器

`dev_http##serve(app, opts) -> {ok, error, served, bytes_out, peak_conns, errors}`、
`dev_http##serialize_response(app,res,method)`、`dev_http##parse_head(head)`、
`dev_http##reason(status)`。

`contract##fake_request(method,target,headers,body)`、`contract##fake_response(status,body)`、
`contract##boundary()`。

---

## 5. 数据契约

### Request（13 个固定字段）

| 字段 | 类型 | 说明 |
|---|---|---|
| `method` | string | 大写方法 |
| `path` | string | URL 解码后的路径，不含 query |
| `raw_path` | string | 原始路径（排错用） |
| `query` | string | 原始查询串，无 `?` 时 `""` |
| `params` | dict | 路由参数（`:id` 命中结果） |
| `headers` | dict | 请求头，**键统一小写** |
| `cookies` | dict | 解析后的 Cookie（键区分大小写） |
| `body` | string | 按 `Content-Length` 收齐的请求体 |
| `form` | dict | 惰性解析结果（初值 `null`） |
| `json` | any | 惰性解析结果（初值 `null`） |
| `proto` | string | 如 `HTTP/1.1` |
| `remote_addr` | string | 对端地址，未知 `""` |
| `request_id` | string | 本请求唯一 id |

### Response（5 个固定字段）

| 字段 | 类型 | 说明 |
|---|---|---|
| `status` | number | 状态码 |
| `headers` | dict | 响应头，键保持原样（适配器负责最终序列化） |
| `body` | string | 文本/JSON 体，缺省 `""` |
| `file` | string | 文件路径，与 `body` 互斥；适配器读盘发送 |
| `content_type` | string | 便捷字段，构造时同步写入 `headers` |

### Context（9 个固定字段）

`app / req / res / session / state / config / log / now_ms / request_id`。
`log(level, message, fields)` 与 `now_ms()` 都**由 app 配置注入**，测试可替换。

### 配置键

| 键 | 缺省 | 说明 |
|---|---|---|
| `http_host` | `127.0.0.1` | 适配器绑定地址 |
| `http_port` | `8080` | 端口 |
| `http_duration_ms` | `0` | `0` = 长期运行 |
| `http_max_body` | `262144` | 请求体上限（超出 → 413） |
| `http_max_head` | `16384` | 请求头上限（超出 → 400） |
| `http_max_conns` | `32` | 同时在线连接上限 |
| `http_idle_ms` | `5000` | 单连接读超时 |
| `http_settle_ms` | `30` | 无 `Content-Length` 时的静默判定窗口 |
| `session` | — | `{dir, secret, secure, cookie_name}` |
| `session_store` | — | 直接注入 store（优先于 `session`） |
| `logger` / `now_ms` | 缺省实现 | 注入的日志函数 / 时钟函数 |

---

## 6. 安全边界（首期口径）

- 引擎核心**零 socket**：`engine/` 里不出现任何连接或报文代码，测试会用
  `dir_list` 扫描全目录断言 `socket` / `http_` 字样为 0。
- 响应头名与值在 `response##set_header` 与适配器序列化处各净化一次：
  `\r`/`\n` 被剥掉，非法头名（含 `:`）被忽略。
- 静态文件只服务 `GET`/`HEAD`，路径拒绝 `..`、盘符与反斜杠。
- 适配器对请求头/请求体设硬上限，连接有读超时，避免慢客户端拖死进程。
- **会话是本地/开发用途**：cookie 值不签名、不加密、不做分布式与并发锁。
  生产接入前必须替换为签名 store（接口已就位，见 ARCHITECTURE）。

---

## 7. 已知限制

1. 适配器是 **HTTP/1.0 + `Connection: close`**：不支持 keep-alive、chunked、
   pipelining、HTTP/2、HTTPS、WebSocket。
2. 单进程 select 循环、单线程执行；`engine` 内部无锁，未来并发服务器需要
   按"每连接/每请求"隔离上下文（当前所有请求态都在 `ctx`/`session`，无全局
   可变请求状态，但业务代码仍需自觉）。
3. `Content-Length` 缺失时（标准库 `http_post` 就是这种报文）用"静默窗口"判定
   请求体结束：首块到达后再等 `http_settle_ms` 毫秒，最多收 `http_max_body`。
   这是开发适配器的取舍，未来服务器适配器应按协议自身分帧。
4. 同一 `method + pattern` 重复注册 → 后者覆盖，`start` 时打印一条 warn。
5. 会话文件目录默认 `<data>/sessions`，`http_smoke.bat` 会先清空它以保证计数断言。
6. 不做 ORM / SQL / 配置中心 / 迁移工具。
7. 示例 `/counter` 的 `is_new` 字段依赖"每个响应都可能下发 cookie"的缺省行为。

---

## 8. 与交接规格的命名偏差（语言约束所致）

QOT 的模块成员名就是全局函数名，且部分名字在语言层面不可用，所以有两处改名：

| 规格写法 | 实际写法 | 原因 |
|---|---|---|
| `session##get` / `session##set` | `session##read` / `session##write` | `get` 是历史内建，同名用户函数会让直译器 `unsupported builtin get` |
| `qotweb##stop` | `qotweb##shutdown` | `stop` 是关键字（跳出循环），不能作函数名 |

其余契约名（`response##text/json/redirect/file/error`、`errors##*`、
`qotweb##app_new/use/route/handle/start`、`dev_http##serve`）与规格一致。

另外新增一个文件 `engine/callable.qot`（`call0..call3`），原因见 ARCHITECTURE
"qotc 现状与命名纪律"：函数体内把**局部变量**当被调方在运行期会报
`call: null function`，必须经形参转发。

---

## 9. 验证

| 命令 | 期望 |
|---|---|
| `qotc run qotweb/tests/engine_core.qot` | 退出码 0，末行 `OK (118 checks)` |
| `qotweb\tests\http_smoke.bat` | 退出码 0，客户端末行 `OK (41 checks)`，服务端到期退出并打印统计 JSON |

`engine_core` 的 stderr 会出现两行**预期内**日志：一条重复路由告警（`start` 时
打印，用于验证覆盖告警）和一条 `unhandled exception: boom`（验证未捕获异常 → 500）。

这两条命令只用 `qotc` 与 Windows 批处理；不调用任何 Python 脚本。
