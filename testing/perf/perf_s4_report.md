# S4 直译器性能报告

- 机器: Intel64 Family 6 Model 69 Stepping 1, GenuineIntel / Windows-10-10.0.19042-SP0
- Python: 3.9.12
- commit: 056199e
- 时间: 2026-12-07 03:25:40
- stage: default / repeat: 15
- qotc: qotc\qotc.exe

| 基准 | exec 中位数 | exec 最小 | wall 中位数 | 编译开销 | 最小/基线 | 判定 |
|---|---|---|---|---|---|---|
| s4_fib30 | 585.0 ms | 560.0 ms | 617.7 ms | 32.7 ms | 0.99x | OK |
| s4_loop15m | 125.0 ms | 91.0 ms | 156.1 ms | 31.1 ms | 1.00x | OK |
| s4_call200k | 13.0 ms | 9.0 ms | 44.8 ms | 31.8 ms | 1.00x | OK |
| s4_closure200k | 49.0 ms | 35.0 ms | 82.1 ms | 33.1 ms | 0.97x | OK |
| s4_array500k | 95.0 ms | 65.0 ms | 126.7 ms | 31.7 ms | 0.81x | OK |
| s4_try50k | 5.0 ms | 4.0 ms | 35.5 ms | 30.5 ms | 1.00x | OK |

> exec = 程序内 `time_now_ms()` 差值（纯执行）；wall = 子进程总墙钟；编译开销 = wall − exec。
> 退化判定：exec **最小值** 相对基线最小值 > 1.15x。用 min 是因为本机 median 会被后台负载抬到 ±30%；共享开发机上偶发假红请复测。
