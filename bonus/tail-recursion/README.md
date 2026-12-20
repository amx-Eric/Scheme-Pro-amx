# Bonus A — Proper Tail Recursion

在 `src/main.cpp` 的 `main()` 最上方已注明选择：`// Bonus A: proper tail recursion`。

实现机制：`CallNode` 在尾位置返回 `TailCall{过程, 参数, 环境}` 而不递归调用；
`ClosureProcedure::apply` 对 body 的最后一个表达式以 `tail_position = true` 求值并把它返回的
`EvalResult` 原样上交；`Evaluator::apply` 用一个循环接管 `TailCall`，每次只替换
“过程/参数/环境”继续下一轮，不增加 C++ 栈。`if` 的分支、`begin` 的最后一个表达式都会把
`tail_position` 传下去；`let`/`letrec`/`cond`/`and`/`or` 展开成 `lambda` 调用、`if`、`begin`
后，尾位置仍然保留。详见 [docs/06-bonus-tail.md](../../docs/06-bonus-tail.md)。

## 测试文件

| 文件 | 内容 | 期望输出 |
|---|---|---|
| `self-100k.scm` | 自递归 100,000 次，`if` + `begin` + `set!` 计数副作用 | `done`、`100000` |
| `self.scm` | 同上，1,000,000 次 | `done`、`1000000` |
| `mutual.scm` | `letrec` 互递归（even-loop/odd-loop）各 1,000,000 次 | `(#t #f)` |
| `macro.scm` | 宏 `my-if`/`my-or` 展开后的尾位置，1,000,000 次 | `done` |
| `derived.scm` | `cond` + `or` + `begin` 展开后的尾位置，1,000,000 次 | `done` |
| `nontail.scm` | 非尾递归 `(+ n (sum (- n 1)))`，对照组（在 64KB 栈线程里会栈溢出） | 崩溃 |
| `stack_harness.cpp` | 在指定大小的线程栈上运行给定 `.scm`，用来验证栈不随调用次数增长 | — |

## 运行

普通运行（交互循环或 OJ 驱动都行）：

```powershell
Get-Content .\bonus\tail-recursion\self.scm | .\build\SCHEME_INT.exe
Get-Content .\bonus\tail-recursion\mutual.scm | .\build\SCHEME_INT.exe
Get-Content .\bonus\tail-recursion\macro.scm | .\build\SCHEME_INT.exe
Get-Content .\bonus\tail-recursion\derived.scm | .\build\SCHEME_INT.exe
```

也可以走 OJ 驱动：

```powershell
(Add-Content -Path in.txt -Value "EVALUATOR"; Get-Content .\bonus\tail-recursion\self.scm | Add-Content in.txt)
.\code.exe < in.txt
```

## 栈空间对比（64KB 线程栈）

构建并运行小栈测试工具（Windows）：

```powershell
g++ -std=c++23 -Iinclude bonus\tail-recursion\stack_harness.cpp build\libSCHEME_LIB.a build\libUTILITY.a -o bonus\tail-recursion\stack_harness.exe
.\bonus\tail-recursion\stack_harness.exe .\bonus\tail-recursion\self-100k.scm 65536
.\bonus\tail-recursion\stack_harness.exe .\bonus\tail-recursion\self.scm 65536
.\bonus\tail-recursion\stack_harness.exe .\bonus\tail-recursion\mutual.scm 65536
.\bonus\tail-recursion\stack_harness.exe .\bonus\tail-recursion\macro.scm 65536
.\bonus\tail-recursion\stack_harness.exe .\bonus\tail-recursion\derived.scm 65536
.\bonus\tail-recursion\stack_harness.exe .\bonus\tail-recursion\nontail.scm 65536
```

本机实测结果（64KB 线程栈，Windows / MinGW g++ 16.2）：

| 输入 | 输出 | 结果 |
|---|---|---|
| `self-100k.scm` | `done`、`100000` | 完成，约 0.4s |
| `self.scm` | `done`、`1000000` | 完成，约 3.9s |
| `mutual.scm` | `(#t #f)` | 完成 |
| `macro.scm` | `done` | 完成 |
| `derived.scm` | `done` | 完成 |
| `nontail.scm`（100,000 次非尾递归） | 无输出 | 进程以 `0xC00000FD`（STACK_OVERFLOW）退出 |

100,000 次与 1,000,000 次尾递归都能在只有 64KB 的线程栈上跑完，说明 C++ 调用栈不随调用次数
增长；对照组非尾递归在同样的 64KB 栈上溢出，说明这个工具确实能测出栈增长。
