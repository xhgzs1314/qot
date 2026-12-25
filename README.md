# QOT 语言

[![license](https://img.shields.io/badge/license-MIT-green.svg)](LICENSE)
[![platform](https://img.shields.io/badge/platform-Windows-blue.svg)]()
[![version](https://img.shields.io/badge/version-qotc%200.1.0-orange.svg)]()

QOT 是一门动态类型语言。发行版由 `qotc/qotc.exe` 与 `qotc/runtime/` 组成，提供两种执行方式：

- `qotc run`：C++ 直译器，无需 Python 与 C++ 工具链，适合开发和脚本化使用；
- `qotc build`：AOT 编译，生成独立 Windows 可执行文件，适合交付。

两种方式共用同一套运行时、内存模型、内建函数和语义规则，程序行为一致。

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
- [包模式](#包模式)
- [错误处理](#错误处理)
- [执行模型](#执行模型)
- [历史产物](#历史产物)
- [项目结构](#项目结构)
- [许可证](#许可证)

# 快速开始

## 获取发行版

将 `qotc/` 目录整体复制出来即可使用：

```
qotc/
├── qotc.exe              # 命令行入口：run / build / --emit=...
└── runtime/              # 运行时资源
    ├── qot_aot_runtime.h
    ├── qot_tls.h          # TLS 客户端后端（SChannel / OpenSSL）
    ├── qotrt.lib
    └── gui_*.o
```

`qotc.exe` 已包含编译器、直译器和图形界面支持。`qotc run` 不依赖 Python，也不调用 g++；`qotc build` 需要本机的 C++ 工具链。

## 运行程序

```
qotc run hello.qot
```

例如：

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

默认使用 C 后端，需要本机 g++。使用 `--native` 时走内置 x64 后端：

```
qotc build hello.qot -o hello.exe --native
```

# 命令行

## qotc run

```
qotc run <源.qot> [--stage=lower] [--inline] [--opt] [--no-color]
```

直接执行源码。常用场景是开发、调试和不需要独立可执行文件的脚本任务。`run` 始终在编译期展开 `require`，无需额外设置。

## qotc build

```
qotc build <源.qot> [-o 输出.exe] [--native] [--dev] [--safe] [--no-cache] [-v]
```

- `-o`：指定输出路径，缺省为当前目录下的同名 `.exe`；
- `--native`：使用 x64 后端，不生成中间 C++ 源码；
- `--dev`：开发档优化，编译更快；
- `--safe`：安全档（完整运行时检查），用于排查裸档下的类型假设问题；
- `--no-cache`：跳过内容寻址缓存；
- `-v`：打印缓存命中与耗时。

## 中间产物

```
qotc --in=<源.qot> --emit=tokens|ast|astopt|qtc|lir|cpp|asm|exe|cppsplit|merged [--out=<路径>]
```

常用产物：

| 产物 | 说明 |
| --- | --- |
| `cpp` | 自包含 C++ 源码 |
| `asm` | x64 GAS 汇编 |
| `lir` | 中间表示，可按 `--stage` 选择阶段 |
| `qtc` | 历史字节码格式 |
| `exe` | 直接生成可执行文件 |
| `merged` | `require` 内联后的单文件源码 |

`--sema` 输出语义检查信息，`--opt` 启用编译优化，`--inline` 展开脚本模块，`--no-color` 关闭彩色诊断。

## 源码开发路径

仓库内的 `index.py` 与 `qguoat` 属于源码开发路径，不是发行版必需组件。它们保留用于历史工具链维护和开发测试。正式使用请以 `qotc` 为准。

`qguoat hdps` 启动本地帮助站点；也可以直接用浏览器打开 `plugin/` 目录下的离线文档。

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

以 `@-@-@` 开头的行是注解。注解必须独占一行，不产生运行时行为，用于向编译器传递指令。

```
@-@-@ rule::nowarning
```

## 关键字

- 控制结构：`if`、`else`、`eif`、`loop`、`for`、`in`、`continue`
- 变量声明：`var`、`const`
- 函数：`func`、`return`
- 类型说明符：`number_t`、`string_t`、`boolean_t`、`array_t`、`any_t`
- 类与宏：`class`、`macro`
- 其他：`null`、`stop`、`true`、`false`、`require`

QOT 没有 `while`、`break`、`else if` 关键字。条件循环使用 `loop`，跳出循环使用 `stop`，多层条件使用 `eif`。

`output`、`strings` 等是内置函数，不是关键字。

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

字符串使用单引号或双引号包裹，内容是 UTF-8 文本。

```
"Hello, QOT";
'中文字符串';
```

字符串不可变。`s[1]` 可读取指定位置的字符，写入字符不会生效。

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

数组下标与长度示例：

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

QOT 没有 `++`、`--` 自增自减运算符，也没有 `**` 运算符。`^` 不是按位异或。

位运算运算符（推荐写法，与 `bit_*` 内建同义）：

| 运算符 | 含义 | 等价内建 |
| --- | --- | --- |
| `&` | 按位与 | `bit_and` |
| `\|` | 按位或 | `bit_or` |
| `^^` | 按位异或 | `bit_xor` |
| `~` | 按位取反（一元） | `bit_not` |
| `<<` | 左移 | `bit_shl` |
| `>>` | 算术右移 | `bit_shr` |

`^` 仍是幂运算，**不是**异或；异或必须写 `^^`。
控制流只有 `loop (...)`（while 形式）与 `loop (init; cond; step)`，
**没有** `break`、`while` 关键字、`else if`（要写嵌套 `else { if ... }`）；
提前退出循环用标志变量。写标准库前先按本节与 `testing/cases/native/bitops_ops.qot` 核对语法。

## 比较与逻辑运算符

比较运算符：`==`、`!=`、`<`、`>`、`<=`、`>=`。

逻辑运算符：`&&`、`||`、`!`。

比较运算符优先级相同，从左到右结合。`&&` 与 `||` 优先级相同，从左到右结合；混用时应加括号：

```
if (isVip || (age > 60 && hasCard)) { ... }
```

## 赋值运算符

支持 `=`、`+=`、`-=`、`*=`、`/=`、`%=`。复合赋值只能用于变量名，不能用于数组下标或字典键。

赋值是语句，不是表达式。不能连等，也不能写在条件或参数里。

## 三元表达式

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
for (i in 5) { ... }             // 0,1,2,3,4
for (i in 0..5) { ... }          // 0,1,2,3,4
for (i in 10..0 by -2) { ... }   // 10,8,6,4,2
for (x in array) { ... }
for (ch in "hello") { ... }
for (k in dict) { ... }
```

`A..B` 是半开区间，不包含 B。`by` 后的步长必须是编译期数字字面量。数字 `0`、负数与布尔值作为迭代对象时循环零次。

## loop 循环

```
var i = 0;
loop (i < 10) {
    output(i);
    i = i + 1;
}
```

## 循环控制

`stop;` 跳出最内层循环，`continue;` 跳过本轮剩余语句并进入下一轮。

```
for (i in 10) {
    if (i % 2 == 0) { continue; }
    if (i == 7) { stop; }
    output(i);
}
```

# 函数

## 函数定义

函数定义必须写返回类型：

```
number_t func add(a, b) {
    return a + b;
}
```

返回类型只能是 `number_t`、`string_t`、`boolean_t`、`array_t`、`any_t`。参数列表只写参数名，不写类型。

返回类型用于静态检查，不在运行期做类型约束。

## 参数个数

实参数量不匹配时不会报错。缺少的参数值为 `null`；多传的参数从前面丢弃，最后 N 个实参绑定到 N 个形参。

```
any_t func f(a, b) { ... }
f(1, 2, 3);   // a=2, b=3
```

## 函数引用与 lambda

函数引用使用 `&(?)函数名(预置参数)`：

```
vg_button_on_click(btn, &(?)on_click(1));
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

> qotc-only；AOT 裸档默认启用，`--safe` 档保留旧动态回退。

`var` 保持动态语义不变。**可鉴符**是开发者显式声明、类型封闭、一一映射到固定
C++/ABI 表示的符号，用独立声明形态 opt-in：

```qot
i32 a = 1;
u32 b = 2;
i64 n = 0;
u64 m = 3;
f32 x = 1.0;
f64 y = 2.5;
bool ok = true;
```

封闭类型集合：

| 类型 | C++ 表示 | 类型 | C++ 表示 |
| --- | --- | --- | --- |
| `i32` | `int32_t` | `u32` | `uint32_t` |
| `i64` | `long long` | `u64` | `unsigned long long` |
| `f32` | `float` | `f64` | `double` |
| `bool` | `bool` | `ptr` | `void*` |
| `str` | `QStr*` | `arr` / `dict` | `QArr*` / `QObj*` |
| `any` | `V16`（动态逃生口） | | |

函数支持 typed 签名，与老函数并存（老函数参数不写类型、返回类型仅静态检查）：

```qot
i64 func fast_add(i64 a, i64 b) {
    return a + b;
}

number_t func old_add(a, b) {
    return a + b;
}
```

typed 函数生成静态 C++ 签名，调用点直连静态核心；函数引用/闭包仍走兼容的
动态适配入口。`str`/`arr`/`dict`/`bool`/`ptr`/`any` 这些词在旧语料里也是合法
标识符或内建名，因此只在「类型声明位」识别为类型；表达式位的 `str(x)`、
`var arr = [...]` 等写法保持不变。

## 静态原生域语义

选择可鉴符即进入静态原生域，这不是给动态值加注解：

- 整数不含 `null`；`+ - *` 使用 checked arithmetic，溢出触发确定性运行时错误，
  **不**执行动态域的「溢出提升浮点」；
- `/` 仍按 QOT 语义返回 `f64`；需要整数除法时用显式 `int_div(a, b)`（向零截断）；
  `int_div`/`int_mod` 在 typed 整数上直接生成原生 `/`/`%`，除零触发确定性错误；
- `bit_and`/`bit_or`/`bit_xor`/`bit_shl`/`bit_shr`/`bit_not`（含 `& | ^^ << >> ~`
  语法糖）在 typed 整数上直接生成 C++ 位运算，不构造 `V16`；
- 数组越界不会静默变成 `null`，除非显式走动态兼容 helper；
- `f64` 使用 IEEE 双精度，与动态域一致；
- `ptr` 初值只允许 `null`。

## 转换边界

动态值与静态原生域之间不允许静默穿透：

```qot
i64 n = to_i64(x);      // any -> i64，带运行时检查
f64 f = to_f64(x);
i32 w = to_i32(x);
any v = to_any(n);      // i64 -> any，装箱一次
```

- `any -> typed` 必须显式转换；`typed -> any` 必须显式装箱或由 `any` 形参隐式装箱一次；
- 安全扩宽可隐式，其余一律显式。**宽度与符号都按类型判，不只看「都是数值」**：

  | 源 → 目标 | 可隐式 | 说明 |
  | --- | --- | --- |
  | 同类型 | ✅ | |
  | `i32 → i64`、`u32 → u64`、`u32 → i64` | ✅ | 安全扩宽 |
  | `f32 → f64` | ✅ | 安全扩宽 |
  | `i32 → u32`、`i64 → u64`、`u64 → i64` | ❌ | 符号位语义会变 |
  | `i64 → i32`、`u64 → u32`、`f64 → f32` | ❌ | 窄化 |
  | 任意 `f* → i*`、任意 `i* → f*` | ❌ | 建议一律走显式 `to_*` |

  同一张表同时用在四条边界：typed 变量初值、typed 函数实参、typed 函数 `return`、typed 赋值；
- 初值/返回类型不符时报编译错误，例如 `str s = 42;` 或 `i64 func f() { return "x"; }`；
- **字面量按目标类型定型并做范围检查**：`i32 a = 5000000000;` 报
  `常量 5000000000 超出 i32 范围`，`i32 b = 1.5;` 报常量不是整数 —— 不会静默落到
  动态槽里「假装成功」。`i32 m = 2147483640; i32 r = m + 7;` 里的 `7` 按 `i32`
  定型，整条表达式留在静态原生域（checked 算术）。

## 三档一致的口径

`--safe` 档保留改造前的完整动态检查路径，用于排查裸档下类型静态证明边界之外的问题；
可鉴符在 dynamic/safe/naked 三档下**结果值一致**，并且两类静态域错误在三档都是
确定性中止（`[2000]` + 退出码 3），与动态域的哨兵/提升语义分开：

| 情形 | 裸档（默认） | `--safe` | 直译器（`qotc run`） |
| --- | --- | --- | --- |
| typed 整数 `+ - *` 溢出 | `__builtin_*_overflow` 中止 | `qotrt_native_checked_arith` 中止 | 同左（同一函数） |
| typed 整数 `int_div`/`int_mod` 除零 | 原生判定中止 | `qotrt_native_checked_divzero` 中止 | 同左 |
| 动态域（`var`）溢出 | 提升浮点 | 提升浮点 | 提升浮点 |
| 动态域 `int_div(x, 0)` | 返回 `-1` 哨兵 | 返回 `-1` 哨兵 | 返回 `-1` 哨兵 |

只有裸档生成静态原生局部量与函数签名；safe 档与直译器按同一条判定（同一个运行时
函数）保证「同一份代码不会一个崩、一个静默返回 -1」。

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

模块名取自文件名。脚本模块在编译期内联，模块中的函数和变量可以通过 `模块名##成员` 访问。直接写成员名也能找到同名定义，但建议始终使用模块名前缀。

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

仓库自带十三个标准库模块：

| 模块 | 内容 |
| --- | --- |
| `std/text` | CSV 解析与写出、文本规整 |
| `std/fs` | 文件读写、目录遍历、路径匹配 |
| `std/net` | URL 解析、HTTP/1.1 keep-alive、HTTPS（TLS 1.2+）、chunked/gzip |
| `std/gzip` | gzip 解压（纯 QOT inflate，零外部依赖） |
| `std/http2_client` | HTTP/2 客户端（ALPN + HPACK，独立模块按需 require） |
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

纯 QOT 实现的二维码生成器（ISO/IEC 18004：GF(256) Reed–Solomon、块交织

```
require "std/qrcode.qot";

var v = qrcode##version("https://example.com", "M");   // 选出的版本，放不下 0
var m = qrcode##matrix("https://example.com", "M");    // 二维 0/1 数组（不含静默区）
output(qrcode##ascii("HELLO WORLD", "M"));             // 终端字符画（4 模块静默区）
qrcode##svg("link.svg", "https://example.com", "M");   // 纯矢量文件，返回 boolean
qrcode##png("link.png", "https://example.com", "M");   // PNG 文件，每模块 8 px
qrcode##png_scaled("link_big.png", "URL", "M", 16);    // 自定义像素/模块
```

`png`、`png_scaled` 与 `svg` 都自带 6 模块静默区；扫描器建议每模块 ≥ 8 px。PNG 用 1-bit 灰度 + 存储型 deflate + 自算 CRC32/Adler32

纠错档位 `"L"` / `"M"` / `"Q"` / `"H"`，传 `""` 或 `null` 按 `"M"`。
字节模式容量（版本 1–10）：L ≤ 271、M ≤ 213、Q ≤ 151、H ≤ 119 字节；UTF-8 文本按字节数计。
失败哨兵：`version` 返回 `0`，`matrix` 返回 `null`，`ascii` 返回 `""`，`svg` 返回 `false`。

### std.net

`http_get` / `http_post` / `download` 按 URL scheme 自动选择传输：

```
require "std/net.qot";

var r = net##http_get("https://example.com/");   // 自动走 TLS
if (r != null) {
    output(dict_get(r, "status"));
    output(dict_get(r, "body"));
}
```

- `url_parse`：`scheme` 归一为小写，只接受 `http` / `https`（其它返回 `null`）；
  默认端口 `80` / `443`，端口越界返回 `null`；
- `https` 由 `tls_connect_h1` 完成 TCP + TLS：默认校验证书链**与**主机名、使用系统信任库、
  超时 10s；失败返回 `null`，**绝不**回退明文。ALPN 只声明 `http/1.1`（本模块不会讲 h2，
  声明 h2 会被对端按 h2 处理，请求随即被拒）；
- 请求 `HTTP/1.1` + `Connection: keep-alive`，带 `Accept-Encoding: gzip`；
  响应有帧界（chunked / Content-Length）且服务端未要求关闭时连接归还池，
  下次同 host:port 请求直接复用；复用失效自动新建重试一次，空闲 30s 回收；
- 返回 `dict{status, body, headers}`：`headers` 是「小写名 → 值」的 dict；
  `body` 已按 `Content-Encoding: gzip` 自动解压（校验 CRC32 + ISIZE）；
- **状态行解析不出合法状态码就不算成功**：重试一次仍拿不到 `100..999` 就返回
  `null`，绝不把 `status=0` / 空正文的字典当正常响应交出去（fail-closed）；
- **正文分帧按 RFC 7230 §3.3.1 处理**：`Transfer-Encoding: chunked` 优先（支持
  chunk-ext、大小写十六进制、trailer，块大小行/数据跨 TCP 包均可），其次
  `Content-Length` 精确读取（读够即停，不等对端关序），最后才是读到 EOF；
- `download(url, path)`：把**解码后的正文**按二进制覆写落盘，成功 `true`；
  HTTP 失败或文件打不开 `false`（需要区分时用 `http_get`）；
- `Host` 头在非默认端口时带 `:port`。

TLS 客户端内建（`Windows` = 系统 SChannel，`Linux` = 系统 OpenSSL，最低 TLS 1.2）：

| 内建 | 说明 |
| --- | --- |
| `tls_connect(host, port, servername, verify, timeout_ms, ca_file)` | 建连+握手 → 与 `socket_*` 同一套句柄；ALPN 声明 `{h2, http/1.1}`；失败 `null` |
| `tls_connect_h1(host, port, servername, verify, timeout_ms, ca_file)` | 同上，但 ALPN **只**声明 `http/1.1` |
| `tls_upgrade(handle, servername, verify, timeout_ms, ca_file)` | 在已连接的明文句柄上升级；之后 `socket_*` 自动走 TLS |
| `tls_pending(handle)` | 已解密、尚未读走的明文字节数（`socket_select` 只保证 fd 级可读，需配合它） |
| `tls_peer_subject(handle)` / `tls_cipher(handle)` | 对端证书主体 / 协商的协议与套件描述 |
| `tls_alpn(handle)` | ALPN 协商结果（`h2` / `http/1.1` / `""`） |
| `tls_last_error()` | 最近一次 TLS 失败原因（`stage: detail`，如 `verify: hostname mismatch`） |

**只会讲 HTTP/1.1 的客户端必须用 `tls_connect_h1`**（`std/net` 就是这么做的）。
用 `tls_connect` 时 ALPN 列表里带 `h2`，支持 h2 的站点会选中 `h2`，随后收到
`GET / HTTP/1.1` 直接拒绝 —— 症状是「连上了但 `status=0` / 0 字节」，看着像服务端故障。
`std/http2_client` 才需要 `tls_connect`（要的就是 h2）。

`servername` 为空时用 `host`；`host` 是 IP 时不发 SNI，按 IP SAN 校验。
`ca_file` 非空时读取 PEM CA（私有网关/测试），为空用系统信任库。
`verify=false` **只允许测试与本地 mock**，生产代码评审必须拒绝。

### std.http2_client

独立模块（按需 require，不内联进 `std/net`，避免拖慢 HTTP/1.1 用例的 AOT 编译）：

```
require "std/http2_client.qot";

var r = http2_client##http2_get("https://example.com/");
// r = dict{status, body, headers, h2:true}；失败 null
```

- HTTPS 必须 ALPN 协商出 `h2`（失败即 `null`，**绝不静默降级**到 HTTP/1.1）；
  明文 URL 走 h2c prior knowledge；
- HPACK 静态表 + 动态表 + Huffman 解码；请求头用 indexed / literal-without-indexing 编码；
- 帧层：SETTINGS/ACK、HEADERS、DATA、WINDOW_UPDATE、PING、GOAWAY/RST_STREAM；
  当前面向 std/net 的同步模型：**单流（stream 1），不做多路复用与服务端推送**；
- 响应 `Content-Encoding: gzip` 自动经 `std/gzip` 解压；
- 实测 `nghttp2.org` / `www.cloudflare.com` / `example.com` 均返回 200。

`std/gzip` 也可单独使用：`gzip##gunzip(data)` → 字节串 / `null`（CRC32 + ISIZE 校验）。

### AOT 编译速度（大模块）

HTTP/2 用例改造前首次 AOT 编译约 72s。`g++ -ftime-report` 实测：QOT 前端只占约 2s，
GCC `-O2` 的 **IPA 函数体克隆/内联占 57s（83%）**（运行时头里大量 `static inline`
互相内联），不是 require 链代码量问题。

v3 起默认启用 **裸档（naked）**：编译器在槽类型可静态证明时直接生成字段读写，
通用回退收敛为单行运行时调用；槽声明按实际引用裁剪；`--safe` 保留改造前的
完整检查路径。发布仍用 `-O2`，不降优化级别。

| 设置 | 首次编译（http2_h2c） | 生成 C++ 行数 | 用途 |
| --- | --- | --- | --- |
| 默认（裸档 + P0 extern 运行时） | **约 6.9s** | 约 1.57 万行 | 发布/生产/开发统一 |
| 裸档 + `--split`（多 TU 并行） | **约 4.1s** | 同上 | 大模块/增量构建 |
| `--safe` / `QOT_SAFE=1` | 约 70–73s | 约 2.5 万行 | 排查 UB、教学、与旧产物对拍 |
| 裸档 + `QOT_AOT_FAST=1` | 约 9s | 同上 | 更快的开发迭代（运行性能有代价） |
| 裸档 + `QOT_AOT_DEV=1` | 约 8s | 同上 | 只验证语义 |

P0（运行时 extern 化）后，生成 TU 只包含 `qot_aot_runtime_decl.h`（纯 extern 声明 +
宏），函数体只在预编译 `libqotrt_cpp.a` 里编一次。`-ftime-report` 实测 http2 的
`callgraph ipa passes` 从旧版 57s（83%）降到 **0.75s（11%）**；单 TU 首次编译
13.9s → 6.9s，`--split` 进一步降到 4.1s。

`QOT_AOT_FAST=1` 用 `-O2 -fno-inline -finline-functions-called-once`，
`QOT_AOT_DEV=1` 用 `-O0/-O1`，两者与裸档/安全档正交。TU 增量缓存命中后各档都是秒级。

**裸档语义边界**：正确代码的行为与安全档一致；静态类型边界之外的错误写法不再
保证运行时捕获（详见「裸档风险」）。需要定位这类问题时用 `--safe` 重新编译。

**可鉴符（见「可鉴符（静态原生域）」）**是 opt-in 的静态原生域：裸档下 typed 局部量
直接生成 C++ 原生局部量，typed 函数生成静态签名（`qot_t_*`）+ 动态适配器
（`qot_u_*`），静态直连调用不构造 `V16 args[]`、不拆装箱；`--safe` 档忽略 typed
元数据，完全走旧动态路径。

已知限制（P1）：

1. `std/net` 无 pipelining、无 HTTP/2（请用 `std/http2_client`）；无正文解压以外的
   内容编码（gzip 已支持，deflate/br 未支持）；
2. 无自动重定向、无代理、无 cookie 管理；
3. 无客户端证书（mTLS）、无服务器端 TLS（`tls_accept` 留待后续）；
4. 无 OCSP/CRL 在线吊销检查；
5. `socket_select` 对 TLS 只保证底层 fd 可读，已解密数据用 `tls_pending` 判定；
6. Linux 构建需要 OpenSSL 开发包（`apt-get install -y build-essential libssl-dev`），
   生成的二进制依赖系统 `libssl` / `libcrypto`（Windows 只依赖系统 DLL，不新增可分发包）；
7. `verify=false` 仅测试用途，生产禁用。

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

类可以定义以下协议方法，用于参与运算符、下标、迭代和输出：

`__add__`、`__sub__`、`__mul__`、`__div__`、`__mod__`、`__eq__`、`__index_get`、`__index_set`、`__for_keys`、`__iter_len`、`__to_str`。

类型已知时，协议方法在编译期绑定；类型未知时保持运行期行为。协议方法未定义时沿用默认行为。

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

未捕获的异常会向标准错误输出 `[错误] [2001]`，并以退出码 124 结束程序。

错误对象相关函数：`err`、`is_err`、`err_val`。

# FFI 与原生插件

QOT 通过 `ffi_*` 系列函数调用 C ABI 符号。调用支持推断模式和显式类型模式：

```
ffi_call(sym, [2.0]);
ffi_call_v(sym, ["i32", "i64", "f64"], [1, 2LL, 3.5]);
```

类型码包括 `void`、`i32`、`i64`、`f64`、`str`、`ptr`。一次调用最多八个参数。

原生插件使用 `qot_plugin_abi.h` 定义的结构注册函数，宿主通过 `plugin_*` 系列调用。

# 图形界面

QOT 的官方图形界面是 `vg_*` 系列函数，基于 DirectComposition 与 Direct2D 实现，覆盖窗口、常用控件、画布绘制、动画、视觉模板、表格、颜色选择器和日期选择器。

`vg_*` 在 `qotc run`、`qotc build` 生成的程序以及 Python 开发解释器中均可使用。

## 最小示例

```
var w = vg_create_window("示例", 420, 260);
var label = vg_create_label(w, "你好", 40, 40, 300, 32);
var btn = vg_create_button(w, "关闭", 40, 100, 120, 40);

vg_on_click(btn, func(id, value, x, y) -> vg_close_window(w));
vg_show_window(w);
vg_run();
```

## 事件

推荐通过回调绑定事件：

```
vg_on_click(btn, handler);
vg_on_change(slider, handler);
vg_on_frame(func(dt) -> tick(dt));
```

回调统一接收 `id, value, x, y`；帧回调接收 `dt`。也可使用 `vg_wait_event(ms)` 或 `vg_poll_event()` 进行轮询。

事件类型包括点击、改变、选中、动画完成、全关、鼠标、滚动、键盘、文本改变、关闭请求、尺寸、焦点、菜单命令和拖放文件。

## 绘制

`vg_canvas_on_draw` 注册画布绘制回调。回调中可使用 `vg_draw_*` 系列原语绘制矩形、圆角矩形、椭圆、线条、文字、渐变、图片，以及路径、画刷、文本样式、混合、阴影、蒙版和裁剪。

完整的函数清单见 [plugin/vgui-extension.html](plugin/vgui-extension.html) 与 [plugin/function_inside.html](plugin/function_inside.html)。

## 轻量窗口

`window_*` 是基于 Tk 的历史轻量接口，仅 Python 开发解释器支持。新程序建议使用 `vg_*`。

# 包模式

包是包含 `qot.pkg` 清单的目录。清单描述入口文件与可选插件：

```
[package]
name = "example"
version = "0.1.0"
entry = "main.qot"
```

源码开发路径可使用：

```
python index.py pkg init <目录>
python index.py pkg build <目录>
python index.py pkg run <目录>
```

包模式负责插件构建与入口程序编译，不提供依赖下载或中心仓库。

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
- 语法错误一定会中止编译。

## 裸档风险（默认档）

裸档保留数组越界返回 `null`、整数溢出提升浮点、除零定价、递归深度与回边超时等
**语言语义**，不会把它们静默改成 UB。风险只在类型静态证明边界：

- 编译器只对常量、算术结果、白名单纯内建返回值等可证槽生成裸字段读写；
- 若代码通过别名、闭包、FFI 或不可见写点让某个槽的实际类型偏离证明，
  裸档会直接读 `V16.u` 的对应字段，结果未定义；
- 类型错误、不可调用、跨类型运算这类动态错误在裸档下仍走通用运行时语义，
  但不再生成每个调用点的完整分派代码。

排查此类问题请用 `--safe` 重编：该档生成代码与 v3 之前逐字节一致（仅多一行
`// MODE: SAFE` 注释），包含完整类型检查、边界检查与回边保护。

## 警告

警告不中止编译或执行。常见警告包括未定义变量、常量修改和类型相关提示。

`@-@-@ rule::nowarning` 可以关闭警告输出。

# 执行模型

`qotc run` 与 `qotc build` 共享以下组成部分：

- 同一份 C++ 前端：词法、语法、语义检查、宏展开、协议绑定；
- 同一套运行时 `qotrt`：数值、容器、字符串、异常、ffi、GUI 包装；
- 同一张内建函数表，由 `builtins.toml` 生成。

直译器直接执行中间表示，AOT 将中间表示翻译为 C++ 或 x64 汇编后编译为可执行文件。两者不维护第二份语言语义，因而在同一输入下行为一致。

整数字面量与整数运算在两种方式下都保持 64 位精度；浮点数按六位小数输出。函数内写全局变量、闭包捕获、异常处理等语义在两种方式下一致。

Python 开发解释器保留部分历史内建函数（如 `max`、`min`、`window_*`），不属于发行语义基准。

# 历史产物

以下产物属于历史工具链，已冻结维护，仅用于兼容旧项目：

- `.qbc`：编码后的 AST，由 `qguoat distrust` 生成；
- `.qtc`：旧字节码格式，由 `qguoat bstrust compile` 生成；
- `qotrun.dll`：旧字节码 VM 运行时。

新项目请使用 `qotc run` 或 `qotc build`。

# 项目结构

```
QOT/
├── qotc/               # C++ 编译器、直译器与运行时资源（发行主体）
├── plugin/             # 离线文档中心
├── std/                # 标准库源码
├── examples/           # 示例程序
├── qotweb/             # 纯后端引擎子项目（未来服务器接入层，见 qotweb/README.md）
├── ot-asset/           # 运行时、插件 ABI 与图形界面资源
├── builtins.toml       # 内建函数定义
├── grammar.py          # 源码开发路径的语法定义
├── index.py            # 源码开发入口
└── LICENSE
```

`qotweb/` 是纯后端引擎子项目：规范化 `Request` 进、`Response` dict 出，网络字节流
只存在于 `qotweb/adapters/`。它不含模板与 SSR，定位为未来服务器接入层（当前提供
开发用 HTTP 适配器）。用法与契约见 [qotweb/README.md](qotweb/README.md)、
[qotweb/ARCHITECTURE.md](qotweb/ARCHITECTURE.md)。

# 许可证

本项目使用 MIT 许可证，详见 [LICENSE](LICENSE)。
