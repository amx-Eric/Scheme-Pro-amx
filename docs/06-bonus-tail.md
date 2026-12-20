# Bonus A — 尾递归（Proper Tail Recursion）讲解

> 代码：`TailCall` 接口来自 `include/Evaluator.h`；使用在 `src/Analyzer.cpp`（`CallNode`/`IfNode`/`BeginNode`）
> 与 `src/Evaluator.cpp`（`evaluate`/`apply`/`ClosureProcedure::apply`）。
> 测试文件与结果：`bonus/tail-recursion/`（含 README、`.scm` 用例和 64KB 栈测试工具）。

## 1. 问题是什么

```scheme
(define (loop n)
  (if (= n 0)
      'done
      (loop (- n 1))))
(loop 1000000)
```

如果照普通的递归求值：调用 `loop(1000000)` 内部再调用 `loop(999999)`，每一层都压在 C++ 调用栈上，
100 万层早把栈撑爆。

尾递归优化的思路：当**调用是当前表达式最后要做的事**时，不需要“等它返回再继续做什么”——
可以直接把“接下来要调用谁、参数是什么”交出去，用循环继续。这样 C++ 栈只用一个固定的深度。

## 2. 哪些位置是“尾位置”

| 表达式 | 尾位置在哪里 |
|---|---|
| `(lambda (...) e1 e2 ... en)` 的 body | 只有 `en` 是尾位置；`e1..e(n-1)` 的结果被丢弃，不是 |
| `(if test a b)` | `a` 和 `b` 各自继承“if 所在的尾位置”；`test` 永远不是 |
| `(begin e1 ... en)` | 只有 `en` 继承尾位置 |
| `(f arg1 arg2)` | 函数调用表达式本身在尾位置时，这个**调用**是尾调用；`f` 和参数不是 |
| `(set! x e)` / `(define x e)` | 不是尾位置（`e` 的值要存下来，之后还要返回 Void） |
| `let` / `letrec` / `cond` / `and` / `or` | 展开后看展开结果：`let`→lambda 调用、`cond`→`if`/`begin`、`or`→`let`+`if`，只要展开结果在尾位置，尾调用就保留 |

反例：`(+ 1 (loop (- n 1)))` 里 `loop` 的结果还要拿来加 1，所以它不是尾调用，会耗栈。

## 3. 实现：`TailCall` 与 `apply` 循环

接口（`include/Evaluator.h` 原本就留好了）：

```cpp
struct TailCall { Datum procedure; std::vector<Datum> arguments; std::shared_ptr<Env> environment; };
class EvalResult { std::variant<Datum, TailCall> result; ... };
```

协作方式：

1. **`CallNode::eval(env, tail_position)`**：
   - 先把操作符和参数求值出来；
   - `tail_position == false`：直接 `Evaluator::apply(proc, args, env)`，等它算完；
   - `tail_position == true`：**不调用**，返回 `EvalResult::tail_call(proc, args, 当前环境)`。
2. **`IfNode::eval` / `BeginNode::eval`**：把 `tail_position` 原样传给被选中的分支 / 最后一个表达式，
   所以尾调用不会在半路被“吞掉”。
3. **`ClosureProcedure::apply`**：
   - 新建调用帧（parent = 捕获环境），按 Analyzer 的槽位布局绑定参数/rest；
   - body 前面所有表达式用 `evaluate(..., false)` 求值（为了副作用，结果丢弃）；
   - **最后一个表达式**直接 `body.back()->eval(*frame, true)`，并把返回的 `EvalResult`（可能是
     `TailCall`）原样交上去。
4. **`Evaluator::evaluate(node, env, tail)`**：`node.eval(env, tail)`；如果结果是 `TailCall`，
   就交给 `apply`。
5. **`Evaluator::apply(proc, args, env)` 是一个循环**：

   ```text
   loop:
       确认 current 是过程，取出 ProcedureDatum*
       result = callable->apply(args, current_env)
       如果 result 是 TailCall：
           current     = tail.procedure
           args        = tail.arguments
           current_env = tail.environment   // 用 shared_ptr 持有，保证环境活着
           continue
       否则 return Datum
   ```

   这样，尾位置上的过程调用（不管还是不是同一个过程）都不新增 C++ 栈帧；
   **互递归**也自动成立——循环只认“下一个要调用谁”，不要求是当前过程自己。

## 4. 为什么宏、`let`、`cond` 展开后也有尾位置

Expander 先把它们变成核心形式再交给 Analyzer，例如：

```scheme
(my-if (= n 0) 'done (begin (my-or #f (loop (- n 1)))))
```

`my-or` 展开成 `(let ((t e1)) (if t t (my-or e2 ...)))` → 再变成 lambda 调用 → 调用结果里的
`if`/`begin` 仍是当前表达式最后要做的事，`tail_position` 一路传下去，最后的 `(loop (- n 1))`
照旧返回 `TailCall`。`letrec` 互递归（`even-loop`/`odd-loop`）同理。

## 5. 实测结果（2026-12-20）

| 测试 | 输出 | 说明 |
|---|---|---|
| 自递归 1,000,000（`self.scm`） | `done`、`1000000` | `if` + `begin` + `set!` 副作用正确 |
| 自递归 100,000（`self-100k.scm`） | `done`、`100000` | 同上 |
| 互递归 1,000,000（`mutual.scm`） | `(#t #f)` | `letrec` 里 even/odd 互相调用 |
| 宏展开后尾位置（`macro.scm`） | `done` | `my-if` + `my-or` + `begin` |
| 派生形式尾位置（`derived.scm`） | `done` | `cond` + `or` + `begin` |

**栈空间验证**：`stack_harness.cpp` 用 Windows `CreateThread` 创建只有 **64KB** 栈的线程，在里面跑
解释器：

- `self-100k.scm`、`self.scm`（100k 与 1M）、`mutual.scm`、`macro.scm`、`derived.scm` 全部正常完成
  （退出码 0）——调用栈不随次数增长；
- 对照组 `nontail.scm`（100,000 次**非**尾递归 `(+ n (sum (- n 1)))`）在同样 64KB 栈上以
  `0xC00000FD`（STACK_OVERFLOW）崩溃——说明工具确实能测到栈增长。

耗时：100k 约 0.4s，1M 约 3.9s（时间随迭代次数增长是应该的，增长的是执行时间，不是栈）。

## 6. CR 问答

1. **Q：为什么 `(+ 1 (f))` 里的 `(f)` 不是尾调用？**
   A：`f` 返回后还要做加法。只有“调用结果直接就是整个表达式结果”时才在尾位置。

2. **Q：尾位置判断在哪里做？**
   A：语义上由父节点决定：`ClosureProcedure::apply` 对 body 最后一个表达式传 `true`、前面的传 `false`；
   `IfNode` 把 `tail_position` 传给所选分支；`BeginNode` 只传给最后一个；`CallNode` 在 `true` 时返回
   `TailCall`。所以“尾位置”不是靠节点自己猜，而是一路传下来的。

3. **Q：`Evaluator::evaluate` 和 `apply` 为什么不统一成一个循环？**
   A：`evaluate` 负责“某个 AST 节点求值”，它可能收到 `TailCall`（来自尾位置的 `CallNode`）；
   `apply` 负责“驱动一次或多次过程调用”，内部循环消化 `TailCall`。非尾调用直接走 `apply` 算完，
   尾调用把 `TailCall` 交上去，最终都会回到 `apply` 的循环里。拆开后 `evaluate` 的返回类型仍是
   `Datum`，调用方（OJ、REPL）简单。

4. **Q：`TailCall` 里的 `environment` 有什么用？会不会悬垂？**
   A：它保存调用发生的词法环境（`shared_ptr<Env>`），在循环替换 `current_env` 时保活；闭包真正执行时
   仍然用自己 `captured_environment` 建新帧，所以词法作用域不变。`shared_ptr` 保证不悬垂。

5. **Q：为什么互递归也能优化？**
   A：循环只认 `TailCall.procedure`，不检查它是不是当前闭包；`even-loop` 的尾调用指向 `odd-loop`，
   下一个循环迭代调用它，栈深度不变。

6. **Q：把 `if` 换成 `cond` 或 `let` 呢？**
   A：`cond`、`let`、`letrec`、`or` 在 Expander 里被改写成 `if`/`begin`/lambda 调用，尾位置在这
   些核心形式的规则下自然保留；`macro.scm`/`derived.scm` 就是在验证这一点。

7. **Q：所有 `tail_position == true` 的调用都能优化吗？**
   A：优化的是“过程调用”本身（`CallNode` 返回 `TailCall`）。过程内部最后一步如果只是 `if`/`begin`
   等，只是传递标志；如果最后一步是 `set!` 或 `define`，表达式返回 Void，调用不在尾位置
   （它们的值还要用），不涉及尾调用优化。参数表达式、操作符表达式永远不是尾位置。

8. **Q：副作用和顺序有没有变化？**
   A：没有。参数仍然从左到右求值；`begin` 前面的表达式照常执行；`set!` 修改的是同一个槽位。
   `self.scm` 的 `hits` 计数正确（1000000）就是证据。

## 7. 提交要求

README 要求“提交仓库时在 main 函数最上方注明选择”。`src/main.cpp` 的 `main()` 第一行已加：

```cpp
// Bonus A: proper tail recursion
```
