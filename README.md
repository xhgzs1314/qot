# QOT 语言

[![license](https://img.shields.io/badge/license-MIT-green.svg)](LICENSE)
[![platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-blue.svg)]()
[![version](https://img.shields.io/badge/version-V1.3-orange.svg)]()

当前发行版为 **V1.3**（对应 `master` 分支标签 `V1.3`）。

QOT 是一门动态类型语言。发行版由 `qotc/qotc.exe`（Linux 为 `qotc/qotc`）与 `qotc/runtime/` 组成，提供两种执行方式：

- `qotc run`：源码直译，无需 C++ 工具链，适合开发与脚本任务；
- `qotc build`：生成独立可执行文件，适合交付。

两种方式共用同一套前端、运行时、内建函数与语义规则，同一程序在两种方式下输出一致。支持 Windows x64 与 Linux x64。

# 目录

- [快速开始](#快速开始)
- [命令行](#命令行)
- [语言基础](#语言基础)
- [数据类型](#数据类型)
- [变量与作用域](#变量与作用域)
- [运算符](#运算符)
- [控制结构](#控制结构)
- [函数](#函数)
- [可鉴符（静态原生域）](#可鉴符静态原生域)
- [数组与字典](#数组与字典)
- [字符串](#字符串)
- [模块](#模块)
- [标准库](#标准库)
- [类与协议](#类与协议)
- [编译期宏](#编译期宏)
- [异常](#异常)
- [FFI 与原生插件](#ffi-与原生插件)
- [图形界面](#图形界面)
- [错误处理](#错误处理)
- [执行模型](#执行模型)
- [兼容与历史产物](#兼容与历史产物)
- [项目结构](#项目结构)
- [许可证](#许可证)

# 快速开始

## 获取发行版

将 `qotc/` 目录整体复制出来即可使用：

```
qotc/
├── qotc.exe              # 命令行入口：run / build / --emit=...
└── runtime/              # 运行时资源与运行库
```

`qotc run` 不依赖外部工具链。`qotc build` 需要本机 C++ 工具链（Windows 为 MinGW-w64 的 `g++`，Linux 为 `build-essential`；Linux 还需 `libssl-dev`）。可用环境变量 `QOT_CXX` 指定编译器。

在 Linux 源码目录下执行 `make -j` 可构建 `qotc/qotc` 及相应运行库。

## 运行程序

```
// hello.qot
output("Hello, QOT");
```

```
qotc run hello.qot
Hello, QOT
```

## 编译为可执行文件

```
qotc build hello.qot -o hello.exe
hello.exe
```

`-o` 缺省为当前目录下的同名 `.exe`。

# 命令行

## qotc run

```
qotc run <源.qot> [--no-ownership] [--no-color]
```

直接执行源码。`--stage`、`--opt`、`--inline` 作为历史兼容选项保留，会被忽略。

## qotc build

```
qotc build <源.qot> [-o 输出.exe] [--no-ownership] [--mir-stats] [--emit-asm=路径] [-v] [--no-color]
```

- `-o`：指定输出路径，缺省为当前目录下的同名 `.exe`；
- `--no-ownership`：关闭默认启用的显式所有权处理，用于对照排查；
- `--mir-stats`：输出编译统计；
- `--emit-asm=路径`：保留生成的汇编文本；
- `-v`：打印构建结果。

显式指定 `--native`、`--split`、`--dll`、`--safe`、`--emit-c` 时走历史后端，仅用于维护旧项目，见「兼容与历史产物」。

## 中间产物

```
qotc --in=<源.qot> --emit=mir|qbe|qasm|tokens|ast|astopt|qtc|lir|cpp|asm|exe|cppsplit|merged [--out=<路径>]
```

常用产物：

| 产物 | 说明 |
| --- | --- |
| `mir` | 编译期中间表示 |
| `qbe` | 机器层中间文本 |
| `qasm` | 生成的 x64 汇编 |
| `tokens` / `ast` / `astopt` | 词法与语法分析产物 |
| `exe` | 直接生成可执行文件 |
| `qtc` / `lir` / `cpp` / `cppsplit` / `merged` | 历史工具链产物 |

`--sema` 输出语义检查信息，`--no-color` 关闭彩色诊断。

构建结果会缓存在用户缓存目录；设置 `QOT_CACHE_DIR` 可指定其位置。离线文档可直接用浏览器打开 [plugin/index.html](plugin/index.html)。

# 语言基础

## 程序结构

QOT 程序由语句组成，语句通常以分号 `;` 结尾。源文件扩展名为 `.qot`。

```
var x = 1;
output(x);
```

## 注释

QOT 使用 `//` 单行注释，没有块注释。

```
// 注释
var x = 1;   // 行尾注释
```

以 `@-@-@` 开头的行是注解，必须独占一行，不产生运行时行为，用于向编译器传递指令。

```
@-@-@ rule::nowarning
```

## 关键字

- 控制结构：`if`、`else`、`eif`、`loop`、`for`、`in`、`continue`、`stop`
- 变量声明：`var`、`const`
- 函数：`func`、`return`
- 类型说明符：`number_t`、`string_t`、`boolean_t`、`array_t`、`any_t`
- 类与宏：`class`、`macro`
- 其他：`null`、`true`、`false`、`require`、`try`、`catch`、`throw`、`switch`、`case`、`default`、`finally`

QOT 没有 `while`、`break`、`else if` 关键字。条件循环使用 `loop`，跳出循环使用 `stop`，多层条件使用 `eif`。

`output`、`strings` 等是内建函数，不是关键字。

# 数据类型

## 数值

QOT 的数值包含整数与浮点数：

```
42;       // 整数
3.14;     // 浮点数
-10;      // 负整数
```

整数字面量使用 64 位有符号整数表示，整数之间的加法、减法和乘法保持精确；运算结果超出 64 位范围时提升为浮点数。除法、幂运算以及含浮点数的运算使用双精度浮点数。

整数按十进制输出；浮点数按六位小数输出。

```
output(42);       // 42
output(7 / 2);    // 3.500000
```

支持十六进制、二进制和八进制字面量：

```
0xFF;       // 255
0b1010;     // 10
0o755;      // 493
```

## 字符串

字符串使用单引号或双引号包裹，内容是 UTF-8 文本。字符串不可变。`s[1]` 可读取指定位置的字符，写入字符不会生效。

```
var s = "hello";
output(s[1]);   // e
s[1] = "x";     // 不生效
```

字符串与数字使用 `+` 时恒为拼接：

```
output("a" + 3);    // a3
output(3 + "a");    // 3a
output("123" + 5);  // 1235
```

需要算术时请显式转换：

```
output(str_to_num("123") + 5);
```

## 布尔

布尔值只有 `true` 和 `false`。

## 数组

数组是有序元素集合：

```
var a = [1, 2, 3];
output(a[0]);   // 1
a[1] = 9;
```

下标从 0 开始。越界读取返回 `null`，越界写入被忽略。

```
output(glen(a));    // 3
```

## 字典

字典使用 `&<` 与 `>&` 定义：

```
var person = &< "name": "Alice", "age": 30 >&;
output(person["name"]);
person["city"] = "Beijing";
```

字符串字面量作为键时必须加引号；变量作为键时直接写变量名：

```
var key = "age";
var person = &< "name": "Alice", key: 30 >&;
```

读取不存在的键返回 `null`。字典键顺序不保证稳定；需要固定顺序时请自行维护键数组。

## 空值

`null` 表示没有值。以下情形返回 `null`：

- 声明但未赋值的变量；
- 数组越界读取；
- 字典中不存在的键；
- 没有 `return` 的函数；
- 调用失败的 ffi 函数。

# 变量与作用域

## var 与 const

```
var x = 1;
const PI = 3.14159;
```

`const` 必须同时赋初值。

## 作用域

QOT 使用词法作用域，分为全局作用域和函数作用域。`if`、`loop`、`for` 的大括号不产生新作用域。

```
if (true) {
    var inner = 1;
}
output(inner);   // 1
```

名字解析顺序为：当前函数的参数、当前函数内 `var` 声明的变量、全局变量。写全局变量时不需要额外声明：

```
var g = 1;

any_t func set_g() {
    g = 15;
}

set_g();
output(g);   // 15
```

`qotc run` 与 `qotc build` 对全局变量写入的行为一致。

## 顶层函数

顶层函数在整个编译单元内可见，可以先调用后定义，也可以相互递归：

```
output(add(1, 2));

number_t func add(a, b) {
    return a + b;
}
```

变量仍然按书写顺序初始化。读取尚未初始化的全局变量得到 `null`。

# 运算符

## 算术运算符

| 运算符 | 说明 |
| --- | --- |
| `+` | 加法；任一侧为字符串时做拼接 |
| `-` | 减法 |
| `*` | 乘法 |
| `/` | 浮点数除法 |
| `%` | 取模 |
| `^` | 幂运算，右结合 |
| `-`（一元） | 取负 |

QOT 没有 `++`、`--` 自增自减运算符，也没有 `**` 运算符。`^` 不是按位异或；异或写作 `^^`。

位运算符与等价内建：

| 运算符 | 含义 | 等价内建 |
| --- | --- | --- |
| `&` | 按位与 | `bit_and` |
| `\|` | 按位或 | `bit_or` |
| `^^` | 按位异或 | `bit_xor` |
| `~` | 按位取反（一元） | `bit_not` |
| `<<` | 左移 | `bit_shl` |
| `>>` | 算术右移 | `bit_shr` |

## 比较与逻辑运算符

比较运算符：`==`、`!=`、`<`、`>`、`<=`、`>=`。

逻辑运算符：`&&`、`||`、`!`。

比较运算符优先级相同，从左到右结合。`&&` 与 `||` 优先级相同，从左到右结合；混用时应加括号：

```
if (isVip || (age > 60 && hasCard)) { ... }
```

## 赋值与三元表达式

支持 `=`、`+=`、`-=`、`*=`、`/=`、`%=`。复合赋值只能用于变量名，不能用于数组下标或字典键。赋值是语句，不是表达式，不能连等，也不能写在条件或参数里。

```
var sign = x > 0 ? "pos" : "neg";
var grade = s >= 90 ? "A" : s >= 80 ? "B" : "C";
```

三元表达式右结合，只求值命中的分支。

## 运算符优先级

从高到低：

1. `()`、`[]`、`->`、`##`、一元 `-`、`!`
2. `^`
3. `*`、`/`、`%`
4. `+`、`-`
5. `<`、`>`、`<=`、`>=`、`==`、`!=`
6. `&&`、`||`
7. `? :`

# 控制结构

## 条件语句

```
if (x > 0) {
    output("positive");
} eif (x < 0) {
    output("negative");
} else {
    output("zero");
}
```

## for 循环

```
for (i in 5) { ... }                  // 0,1,2,3,4
for (i in 0..5) { ... }               // 0,1,2,3,4
for (i in 10..0 by -2) { ... }        // 10,8,6,4,2
for (i in 0..1 by 0.25) { ... }       // 小数步长
for (x in array) { ... }
for (ch in "hello") { ... }
for (k in dict) { ... }
```

`A..B` 是半开区间，不包含 B。`by` 指定步长，可为小数或负数；对数组、字符串、字典迭代时也可按步长取元素。数字 `0`、负数与布尔值作为迭代对象时循环零次。

## loop 循环与循环控制

```
var i = 0;
loop (i < 10) {
    if (i % 2 == 0) { continue; }
    if (i == 7) { stop; }
    output(i);
    i = i + 1;
}
```

`stop;` 跳出最内层循环，`continue;` 跳过本轮剩余语句并进入下一轮。

# 函数

## 函数定义

函数定义必须写返回类型：

```
number_t func add(a, b) {
    return a + b;
}
```

返回类型只能是 `number_t`、`string_t`、`boolean_t`、`array_t`、`any_t`。参数列表只写参数名，不写类型。返回类型用于静态检查，不在运行期做类型约束。

## 参数个数

实参数量不匹配时不会报错。缺少的参数值为 `null`；多传的参数从前面丢弃，最后 N 个实参绑定到 N 个形参。

```
any_t func f(a, b) { ... }
f(1, 2, 3);   // a=2, b=3
```

## 函数引用与 lambda

函数引用使用 `&(?)函数名(预置参数)`：

```
number_t func add_offset(base, x) {
    return base + x;
}

var result = arr_map([1, 2, 3], &(?)add_offset(10));
```

lambda 是单表达式函数值：

```
var add = func(a, b) -> a + b;
```

## 闭包

函数内可以定义函数。嵌套函数按引用捕获外层变量：

```
number_t func counter() {
    var n = 0;
    number_t func step() {
        n = n + 1;
        return n;
    }
    return step;
}
```

# 可鉴符（静态原生域）

> 可鉴符为显式启用的静态类型声明，与 `var` 的动态语义并存。

```qot
i32 a = 1;
u32 b = 2;
i64 n = 0;
u64 m = 3;
f32 x = 1.0;
f64 y = 2.5;
bool ok = true;
```

封闭类型集合：`i32`、`u32`、`i64`、`u64`、`f32`、`f64`、`bool`、`ptr`、`str`、`arr`、`dict`、`any`。其中 `any` 是动态逃生口。

函数支持 typed 签名，与老函数并存（老函数参数不写类型、返回类型仅静态检查）：

```qot
i64 func fast_add(i64 a, i64 b) {
    return a + b;
}

number_t func old_add(a, b) {
    return a + b;
}
```

`str`/`arr`/`dict`/`bool`/`ptr`/`any` 这些词在旧语料里也是合法标识符或内建名，因此只在类型声明位识别为类型；表达式位的 `str(x)`、`var arr = [...]` 等写法保持不变。

## 静态原生域语义

- 整数不含 `null`；`+ - *` 使用溢出检查，溢出触发确定性运行时错误，**不**执行动态域的「溢出提升浮点」；
- `/` 仍按 QOT 语义返回 `f64`；需要整数除法时用 `int_div(a, b)`（向零截断）；`int_div`/`int_mod` 除零触发确定性运行时错误；
- `bit_and`/`bit_or`/`bit_xor`/`bit_shl`/`bit_shr`/`bit_not`（含 `& | ^^ << >> ~` 语法糖）直接做原生位运算；
- 数组越界不会静默变成 `null`，除非显式走动态兼容路径；
- `f64` 使用 IEEE 双精度，与动态域一致；`ptr` 初值只允许 `null`。

## 转换边界

动态值与静态原生域之间不允许静默穿透：

```qot
i64 n = to_i64(x);      // any -> i64，带运行时检查
f64 f = to_f64(x);
i32 w = to_i32(x);
any v = to_any(n);      // i64 -> any
```

- `any -> typed` 推荐显式 `to_*`；直接用于可鉴符初值、赋值、形参或返回时，编译器会生成带运行时检查的转换；`typed -> any` 需显式装箱或由 `any` 形参隐式装箱一次；
- 安全扩宽可隐式，其余一律显式；宽度与符号都按类型判，不只看「都是数值」：

  | 源 → 目标 | 可隐式 | 说明 |
  | --- | --- | --- |
  | 同类型 | 是 | |
  | `i32 → i64`、`u32 → u64`、`u32 → i64` | 是 | 安全扩宽 |
  | `f32 → f64` | 是 | 安全扩宽 |
  | `i32 → u32`、`i64 → u64`、`u64 → i64` | 否 | 符号位语义会变 |
  | `i64 → i32`、`u64 → u32`、`f64 → f32` | 否 | 窄化 |
  | 任意 `f* → i*`、任意 `i* → f*` | 否 | 建议一律走显式 `to_*` |

  同一张表同时用于四条边界：typed 变量初值、typed 函数实参、typed 函数 `return`、typed 赋值；
- 初值或返回类型不符时报编译错误，例如 `str s = 42;`；
- 字面量按目标类型定型并做范围检查：`i32 a = 5000000000;` 报常量超出范围，`i32 b = 1.5;` 报常量不是整数。

静态原生域的溢出与除零错误在 `qotc run` 和 `qotc build` 下一致，与动态域的哨兵/提升语义分开。

# 数组与字典

## 数组方法

数组支持通过 `->` 调用内置函数：

```
var a = [1, 2, 3];
a->push(4);
a->remove(2);   // 按值删除
a->pop(0);      // 按下标删除
output(a->glen());
```

## 字典函数

```
var keys = dict_keys(person);
var v = dict_get(person, "name");
dict_set(person, "age", 31);
```

# 字符串

内置函数 `glen` 返回字符串长度或数组长度。

```
output(glen("hello"));   // 5
```

字符串与数字相互转换请使用 `strings()`、`str_to_num()` 与 `str_to_int()`。

`U"..."` 与 `L"..."` 属于历史前缀，不建议在新程序中使用。普通字符串本身就是 UTF-8 文本。

# 模块

## require

```
require "utils.qot";
utils##add(1, 2);
```

模块名取自文件名。模块中的函数和变量可以通过 `模块名##成员` 访问；直接写成员名也能找到同名定义，但建议始终使用模块名前缀。

模块可以继续 `require` 其他模块。循环依赖会在编译期报错。

## 动态库与插件

QOT 通过 ffi 调用动态库中的 C 符号：

```
var lib = ffi_load("msvcrt.dll");
var sq = ffi_sym(lib, "sqrt");
output(ffi_call(sq, [2.0]));
```

关联辅助函数包括 `ffi_call_v`、`ffi_str`、`ffi_ptr`、`ffi_free`、`ffi_last_error`。

原生插件通过 `plugin_load`、`plugin_names`、`plugin_call`、`plugin_free` 使用。插件 ABI 头文件位于 `ot-asset/c/plugin/qot_plugin_abi.h`。

# 标准库

`std/` 目录提供以下模块，均为 `.qot` 源码，可直接阅读：

| 模块 | 内容 |
| --- | --- |
| `std/text` | CSV 解析与写出、文本规整 |
| `std/fs` | 文件读写、目录遍历、路径匹配 |
| `std/net` | URL 解析、HTTP/1.1 keep-alive、HTTPS（TLS 1.2+）、chunked/gzip |
| `std/gzip` | gzip 解压（纯 QOT inflate，零外部依赖） |
| `std/http2_client` | HTTP/2 客户端（ALPN + HPACK，按需 require） |
| `std/http2` | HTTP/2 帧层与 HPACK（纯 QOT，按需 require） |
| `std/http2_static` | HPACK 静态表（由 `std/http2` 引入） |
| `std/data` | 统计与分组 |
| `std/cli` | 命令行参数解析与使用说明 |
| `std/codec_base64` | Base64 编解码 |
| `std/crypto_aes` | AES 加解密 |
| `std/qrcode` | QR 二维码生成（字节模式、版本 1–10、四档纠错） |
| `std/crypto_hash` | SHA-256、CRC32、Adler32 |
| `std/algo` | 稳定排序、二分查找、去重、分组 |
| `std/codec_zip` | ZIP 打包/解包（STORED + 存储型 deflate） |

使用方式：

```
require "std/text.qot";
var rows = text##csv_parse(csv_text);
```

### std.qrcode

纯 QOT 实现的二维码生成器（ISO/IEC 18004）：

```
require "std/qrcode.qot";

var v = qrcode##version("https://example.com", "M");   // 选出的版本，放不下 0
var m = qrcode##matrix("https://example.com", "M");    // 二维 0/1 数组（不含静默区）
output(qrcode##ascii("HELLO WORLD", "M"));             // 终端字符画
qrcode##svg("link.svg", "https://example.com", "M");   // 纯矢量文件
qrcode##png("link.png", "https://example.com", "M");   // PNG 文件，每模块 8 px
qrcode##png_scaled("link_big.png", "URL", "M", 16);    // 自定义像素/模块
```

`png`、`png_scaled` 与 `svg` 自带 6 模块静默区；扫描器建议每模块 ≥ 8 px。纠错档位 `"L"` / `"M"` / `"Q"` / `"H"`，传 `""` 或 `null` 按 `"M"`。字节模式容量（版本 1–10）：L ≤ 271、M ≤ 213、Q ≤ 151、H ≤ 119 字节。

### std.net 与 TLS

`http_get`、`http_post`、`download` 按 URL scheme 自动选择传输：

```
require "std/net.qot";

var r = net##http_get("https://example.com/");   // 自动走 TLS
if (r != null) {
    output(dict_get(r, "status"));
    output(dict_get(r, "body"));
}
```

- `url_parse`：`scheme` 归一为小写，只接受 `http` / `https`；默认端口 `80` / `443`；
- `https` 默认校验证书链与主机名、使用系统信任库、超时 10s；失败返回 `null`，不回退明文；
- 请求 `HTTP/1.1` + `Connection: keep-alive`，带 `Accept-Encoding: gzip`；响应有帧界时连接可复用，空闲 30s 回收；
- 返回 `dict{status, body, headers}`：`headers` 为「小写名 → 值」的 dict，`body` 已按 gzip 自动解压；
- 正文分帧按 RFC 7230 §3.3.1 处理：`Transfer-Encoding: chunked` 优先，其次 `Content-Length`，最后读到 EOF；
- `download(url, path)` 把解码后的正文按二进制覆写落盘，成功返回 `true`。

TLS 客户端内建（Windows = SChannel，Linux = OpenSSL，最低 TLS 1.2）：

| 内建 | 说明 |
| --- | --- |
| `tls_connect(host, port, servername, verify, timeout_ms, ca_file)` | 建连+握手，ALPN 声明 `{h2, http/1.1}`；失败 `null` |
| `tls_connect_h1(...)` | 同上，ALPN 只声明 `http/1.1` |
| `tls_upgrade(handle, servername, verify, timeout_ms, ca_file)` | 在已连接的明文句柄上升级 |
| `tls_pending(handle)` | 已解密、尚未读走的明文字节数 |
| `tls_peer_subject(handle)` / `tls_cipher(handle)` | 对端证书主体 / 协商的协议与套件 |
| `tls_alpn(handle)` | ALPN 协商结果 |
| `tls_last_error()` | 最近一次 TLS 失败原因 |

只讲 HTTP/1.1 的客户端必须使用 `tls_connect_h1`；`std/http2_client` 才需要 `tls_connect`。`ca_file` 非空时读取 PEM CA，为空用系统信任库。`verify=false` 仅用于测试与本地 mock，生产代码不应使用。

### std.http2_client

独立模块，按需 `require`：

```
require "std/http2_client.qot";

var r = http2_client##http2_get("https://example.com/");
// r = dict{status, body, headers, h2:true}；失败 null
```

- HTTPS 必须 ALPN 协商出 `h2`（失败即 `null`，不降级到 HTTP/1.1）；明文 URL 走 h2c prior knowledge；
- 支持 HPACK 静态表、动态表与 Huffman 解码；帧层覆盖 SETTINGS、HEADERS、DATA、WINDOW_UPDATE、PING、GOAWAY/RST_STREAM；
- 面向同步请求模型：单流（stream 1），不做多路复用与服务端推送；
- 响应 gzip 自动经 `std/gzip` 解压。

`std/gzip` 也可单独使用：`gzip##gunzip(data)` 返回字节串或 `null`（含 CRC32 与 ISIZE 校验）。

已知限制：`std/net` 无 pipelining、无自动重定向、无代理与 cookie 管理、无 mTLS、无 OCSP/CRL 在线检查；Linux 构建需 OpenSSL 开发包，生成的二进制依赖系统 `libssl` / `libcrypto`。

# 类与协议

## 类

```
class Point {
    var x = 0;
    var y = 0;

    func init(a, b) {
        this->x = a;
        this->y = b;
    }

    number_t func dist2() {
        return this->x * this->x + this->y * this->y;
    }
}

var p = Point(3, 4);
output(p->dist2());
```

字段按声明顺序固定布局，未声明字段读取返回 `null`，写入被忽略。`init` 是构造器，构造表达式总是返回实例。对象相等比较使用引用同一性。

## 协议方法

类可以定义以下协议方法，参与运算符、比较、下标、迭代、排序与输出：

`__add__`、`__sub__`、`__mul__`、`__div__`、`__mod__`、`__eq__`、`__ne__`、`__lt__`、`__le__`、`__gt__`、`__ge__`、`__index_get`、`__index_set`、`__for_keys`、`__iter_len`、`__to_str`。

类型已知时，协议方法在编译期绑定；类型未知时保持运行期行为。`__ne__` 未定义时回落到 `__eq__` 取反；`arr_sort` / `arr_sort_by` 对对象键或元素排序时优先走 `__lt__`，未定义时沿用原始类型排序口径；其余未定义方法沿用默认行为。

# 编译期宏

宏在编译期展开：

```
macro twice {
    ...
}
```

宏调用使用 `name!()` 形式。宏与协议共用同一套 AST 改写机制，展开结果参与后续编译流程。

详细语法见 [plugin/macros.html](plugin/macros.html)。

# 异常

```
try {
    throw "error";
} catch (e) {
    output(e);
}
```

`throw` 可以抛出任意值。`catch (e)` 绑定被抛出的值，也可以写成 `catch { ... }` 不绑定。

未捕获的异常会向标准错误输出 `[错误] [2001]`，并以退出码 4 结束程序。错误对象相关函数：`err`、`is_err`、`err_val`。

# FFI 与原生插件

QOT 通过 `ffi_*` 系列函数调用 C ABI 符号。调用支持推断模式和显式类型模式：

```
ffi_call(sym, [2.0]);
ffi_call_v(sym, ["i32", "i64", "f64"], [1, 2LL, 3.5]);
```

类型码包括 `void`、`i32`、`i64`、`f64`、`str`、`ptr`。一次调用最多八个参数。

原生插件使用 `qot_plugin_abi.h` 定义的结构注册函数，宿主通过 `plugin_*` 系列调用。Windows 使用 `.dll`，Linux 使用 `.so`。

# 图形界面

`vg_*` 系列与 `window_*` 系列属于历史图形界面接口，仅在冻结的旧后端可用。默认的 `qotc run` 与 `qotc build` 不提供窗口与绘图接口，调用这些函数会报未支持函数/内建。历史 GUI 文档见 [plugin/gui_manual.html](plugin/gui_manual.html) 与 [plugin/vgui-extension.html](plugin/vgui-extension.html)。

# 错误处理

## 错误格式

```
[错误] [错误码]
错误描述
  --> 源文件名:行号
```

错误码分段：

| 范围 | 类别 |
| --- | --- |
| 1000–1099 | 语法错误 |
| 2000–2099 | 运行时错误 |
| 3000–3099 | 文件与模块错误 |
| 4000–4099 | 编译错误 |
| 5000–5099 | 断言错误 |
| 9000–9099 | 系统错误 |

## 常见行为

- 未定义变量产生编译期警告；运行时读取得到 `null`；
- 数组越界读取得到 `null`，越界写入被忽略；
- 除零不产生异常；
- 修改 `const` 会产生语义检查警告；
- 语法错误一定会中止编译；
- 递归深度上限默认为 5000，可用环境变量 `QOT_MAX_DEPTH` 调整；超限触发 `[2000]` 错误并以退出码 3 结束。

## 警告

警告不中止编译或执行。常见警告包括未定义变量、常量修改和类型相关提示。

`@-@-@ rule::nowarning` 只关闭警告输出，不影响错误。

# 执行模型

`qotc run` 与 `qotc build` 共享同一份 C++ 前端、同一套运行时 `qotrt` 和同一张由 `builtins.toml` 生成的内建函数表。两者不维护第二份语言语义，因而在同一输入下行为一致。

整数字面量与整数运算在两种方式下都保持 64 位精度；浮点数按六位小数输出。函数内写全局变量、闭包捕获、异常处理等语义在两种方式下一致。

# 兼容与历史产物

以下形态与产物已冻结维护，仅用于兼容旧项目，不作为新项目的实现口径：

- `--native`（`native.cpp`）、`--split`、`--dll`、`--safe`、`--emit-c`：仅在 `qotc build` 显式指定时走旧 C++ 后端；
- `--emit=qtc`、`--emit=lir`、`--emit=cpp`、`--emit=cppsplit`：旧工具链产物；
- `.qbc`、`.qtc`、`qotrun.dll`：历史字节码与运行时格式；
- `index.py`、`qguoat` 及 `lir_*.py`：历史源码开发路径，不属于发行版组件。

新项目请使用 `qotc run` 与 `qotc build`。

# 项目结构

```
QOT/
├── qotc/               # 编译器、直译器与运行时资源（发行主体）
├── plugin/             # 离线文档中心
├── std/                # 标准库源码
├── examples/           # 示例程序
├── qotweb/             # 纯后端引擎子项目（见 qotweb/README.md）
├── ot-asset/           # 运行时、插件 ABI 与图形界面资源
├── builtins.toml       # 内建函数定义
├── Makefile            # Linux 构建入口
└── LICENSE
```

`qotweb/` 是纯后端引擎子项目：规范化 `Request` 进、`Response` dict 出，网络字节流只存在于适配器层。它不含模板与 SSR，定位为未来服务器接入层。用法与契约见 [qotweb/README.md](qotweb/README.md)、[qotweb/ARCHITECTURE.md](qotweb/ARCHITECTURE.md)。

# 许可证

本项目使用 MIT 许可证，详见 [LICENSE](LICENSE)。
