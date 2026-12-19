# Subtask 3 — Evaluator 讲解

> 代码：`include/Frame.h`（Env 增加 slots/parent）、`src/Frame.cpp`（Env 实现）、
> `src/Evaluator.cpp`（原语、apply、evaluate、make_global_environment）。
> 测试：`python test\run_tests.py --stage evaluator --driver oj --oj-exe ./code.exe`（11/11）。
> 尚未 commit（按约定等确认）。

---

## 1. 这一阶段实际在做什么

Analyzer 已经把程序变成了“带标签的指令表”（AST）。Evaluator 是**真正去执行**它：

- 把变量取出来、把过程调用起来；
- `define`/`set!` 修改环境；
- 原语做真正的计算（加法、`cons`、`write`……）；
- 有错就抛异常，OJ 驱动接到后打印 `ERROR` 并继续下一行。

它不负责解析文本（Reader）、不负责查形状/名字（Analyzer）。

## 2. 运行环境 Env：一排格子和一个指针

```cpp
struct Env {
    std::vector<Datum> slots;     // 这一层的值，按 Analyzer 分配的槽位顺序
    std::shared_ptr<Env> parent;  // 外面那一层
};
```

Analyzer 给的标签 `(depth, index)` 这样用：

| 操作 | 实现 |
|---|---|
| `get(depth, index)` | 沿 `parent` 走 `depth` 步，取出那一层 `slots[index]` |
| `set(depth, index, v)` | 同样定位，把那个格子改成 v |
| `add(v)` | 在当前层末尾追加一个格子 |
| 构造 `Env(parent)` | 新建一层，指向外层 |

例：`(define x 10)` 之后 `(set! x (+ x 1))`：

1. `define` 在分析时给 `x` 分配了槽位（假设是全局第 24 个）。运行时 `DefineNode::eval`：
   先 `env.add(Void)` 占位 → 求值 `10` → `env.set(0, 24, 10)`；返回 Void。
2. `(set! x (+ x 1))`：
   - `+` 的节点是 `Variable(0, 0)` → 取出全局第 0 个 = 加法过程；
   - `x` 的节点是 `Variable(depth, 24)` → 取出 10；
   - 调用 `+` 得到 11；
   - `SetNode` 执行 `env.set(depth, 24, 11)`。
3. `x` → `Variable(depth, 24)` → 取出 11，打印。

`CompileEnv` 和 `Env` 是两套东西：前者在分析期存在，负责“名字在哪个槽位”；后者在运行期存在，负责“槽位里现在是什么值”。两边的槽位顺序必须一致——`make_global_environment` 就是同时做这两件事的地方。

## 3. 一个完整程序：闭包计数器

```scheme
(define make-counter
  (lambda (n)
    (lambda () (set! n (+ n 1)) n)))
(define c1 (make-counter 0))
(c1)
```

1. `make-counter` 定义后，它的值是 `ClosureProcedure`，`captured_environment` = 全局环境。
2. `(make-counter 0)` → `apply` 调 `ClosureProcedure::apply`：
   - 新建帧 `F1`，其 `parent` = 捕获的环境（全局），`slots = [0]`（n=0）；
   - 求值 body 里的 `(lambda () ...)`：`LambdaNode::eval` 创建新的 `ClosureProcedure`，它的
     `captured_environment` = **F1 的 shared_ptr**；返回这个闭包，绑定为 `c1`。
   - 注意 body 没有被执行。
3. `(c1)` → `ClosureProcedure::apply`：
   - 新建空帧 `F2`，`parent` = F1；
   - body 第一个表达式 `(set! n (+ n 1))`：`n` 的地址是 `(1, 0)` → 走 1 步到 F1，把 0 改成 1；
   - body 最后一个表达式 `n`：地址 `(1, 0)` → 读到 1；返回 1。
4. `c1` 还活着 → 它持有 F1 的 `shared_ptr` → F1 不会被销毁 → 下次 `(c1)` 读到 1，改成 2。

两个计数器 = 两次 `make-counter` 调用 = 两个帧 F1、F1′，各自被对应的闭包持有。

## 4. 调用与尾调用

- `ClosureProcedure::apply(args, …)`：
  1. 检查参数个数（有 rest 时允许更多）；
  2. `make_shared<Env>(captured_environment)` 新建调用帧；
  3. 按顺序 `add` 固定参数；有 rest 就把剩余参数组成列表再加一个槽位；
  4. 依次求值 body：前几个 `evaluate(..., false)`，**最后一个**直接 `eval(*frame, true)`，
     把它的 `EvalResult`（可能是 `TailCall`）作为返回值。
- `CallNode::eval(env, tail)`：
  - 求值过程和参数；
  - 若 `tail == false`：直接调 `Evaluator::apply`（会一直算完才返回）；
  - 若 `tail == true`：返回 `TailCall{过程, 参数, 当前环境}`，**不递归**。
- `Evaluator::apply(proc, args, env)` 是一个循环：

  ```text
  loop:
      如果不是过程 → 抛异常
      结果 = 过程.apply(args)
      如果结果是 TailCall：把"要调用的过程/参数/环境"换成新的，继续 loop
      否则返回结果
  ```

所以在尾位置的调用不会多占一层 C++ 栈。我们用 `(loop 1000000)` 实测：返回 `done`，约 3 秒，
不爆栈。

## 5. 原语（全局环境里的 24 个名字）

| 名字 | 行为（都会检查参数个数/类型，不合法就抛异常） |
|---|---|
| `+` `-` `*` `/` | 0/1/多个参数；数值（整数/有理数）；`(- 5)` 取负，`(/ 2)` 是 `1/2`；`(-)`、`(/)`、除零、结果超出 int 范围 → 报错 |
| `=` `<` `>` `<=` `>=` | 至少 2 个参数，链式比较（`(< 1 2 3)` 等价于 1<2 且 2<3）；非数字 → 报错 |
| `cons` `car` `cdr` `list` | `car`/`cdr` 要求 Pair；`list` 0 个或多个参数 |
| `pair?` `null?` `list?` `not` `boolean?` `number?` `symbol?` | 恰 1 个参数，返回 `#t`/`#f` |
| `eq?` `equal?` | 恰 2 个参数 |
| `write` `newline` | `write` 恰 1 个参数，输出后返回 Void；`newline` 无参数 |

**数值归一**：加减乘除的结果都走 `from_number(分子, 分母)`：

- 分母为负就把符号移到分子；
- 用 `std::gcd` 约分；
- 约分后分子/分母超出 `int` 范围 → 抛异常；
- 分母为 1 → 存成整数（所以 `(+ -1/4 1/4)` 打印 `0`，`(/ 6 4)` 打印 `3/2`）。

中间计算的乘积用 `long long`（项目文档说明不做每个中间乘法的溢出检查）。
`-2147483648` 取负、`2147483647 + 1`、两个大分数相加越界，都会在校验范围时报错。

**`eq?` 与 `equal?`**：

- `eq?`：整数比数值、布尔比真假、符号比名字，其余按对象身份（同一个 `shared_ptr` 才是同一个）；
- `equal?`：数值按数值（`1/2` 与 `2/4` 相等、`1` 与 `2/2` 相等）；字符串比内容；字符比值；
  Pair 递归比较 car/cdr；过程按身份。
- 所以 `(eq? (list 1 2) (list 1 2))` 是 `#f`，而 `(equal? '(a (b . c)) '(a (b . c)))` 是 `#t`。

## 6. 错误怎么体现

- 分析期错误（形状、未绑定变量）→ OJ 的 `run_evaluator` 里 `catch` → `ERROR`；
- 运行期错误（类型不对、参数个数错、除零、越界、调用非过程）→ 原语/`apply` 抛异常 → 同样 `ERROR`；
- 每行的异常互不影响：`run_evaluator` 的 `try` 在循环内部，后面的输入继续处理。
- 例：`(car 1)` → `primitive_car` 抛 `Unexpected_Type` → `ERROR`；`(1 2)` → `apply` 发现不是过程 → `ERROR`。

## 7. 验证

```powershell
cmake --build build
python test\run_tests.py --stage reader --stage analyzer --stage evaluator --driver oj --oj-exe ./code.exe
# reader 29/29, analyzer 5/5, evaluator 11/11

"EVALUATOR`n(define (loop n) (if (= n 0) 'done (loop (- n 1))))`n(loop 1000000)" | .\code.exe
# done
```

`SCHEME_INT`（交互循环）还是占位，所以 `--stage evaluator` 默认的 REPL 驱动会失败——那是
Subtask 4（main.cpp）要做的。

## 8. CR 问答

1. **Q：`Env::set` 为什么不创建新槽位？`define` 又是怎么设置新变量的？**
   A：`set!` 只能改已有绑定，`set` 只做 `slots[index] = v`（越界报错）。`define` 的节点在求值时先
   `env.add(Void)` 占位（Analyzer 已经分配好的下一个槽位），求值初始式后 `set`。

2. **Q：为什么参数个数不对时是运行期报错，而不是分析期？**
   A：Analyzer 只知道 AST，不知道运行时传进来几个实参；调用表达式 `(f 1 2)` 在分析期无法知道
   `f` 最终是什么过程（可能是 `if` 选出来的、传进来的）。所以参数个数/类型检查在 `apply` 里。

3. **Q：`apply` 里的循环和 `TailCall` 为什么不会无限递归？**
   A：尾位置时 `CallNode::eval` 直接返回 `TailCall`，不调用 `apply`；`ClosureProcedure::apply`
   对最后一个 body 用 `tail_position=true` 求值并返回那个 `EvalResult`；外层 `apply` 收到 `TailCall`
   后替换 `proc/args` 继续循环。整个链条只有 `apply` 这一个 C++ 函数在循环。

4. **Q：`make-counter` 的 `n` 为什么两个计数器独立？**
   A：每次调用 `make-counter` 都新建一个调用帧（`make_shared<Env>(captured_environment)`），内层闭包
   的 `captured_environment` 指向该次调用的帧；两个闭包指向两个不同帧，各自的 slot 0 就是各自的 n。

5. **Q：为什么 `(eq? 1/2 1/2)` 可能是 `#f`？**
   A：项目规定有理数 `eq?` 按对象身份；两次 `()` 里读到的 `1/2` 是两个不同的 `RationalNumberDatum`
   对象。值比较请用 `=` 或 `equal?`。

6. **Q：`(list? (cons (cons 1 2) '(3)))` 为什么是 `#t`？**
   A：`list?` 只检查“沿 cdr 走”的链是否以 `()` 结束；第一个元素 `(1 . 2)` 本身不是列表不影响外层
   链的 proper 性。

7. **Q：`write` 和 REPL 打印是什么关系？**
   A：`write` 是原语，输出值后返回 Void（不加换行）；OJ/REPL 对非 Void 的求值结果再调用
   `Datum::write` 并换行。所以 `(begin (write "hello") (write '(1 2)) (newline))` 的输出完全由
   这三个过程决定，驱动不会额外加换行。

8. **Q：为什么 `(+ 1 2)` 中 `+` 是变量而不是特殊关键字？**
   A：只有 `quote/if/begin/define/set!/lambda` 会在 Analyzer 里按特殊形式处理。`+` 是普通名字，
   `make_global_environment` 在全局环境里给它装了一个 `PrimitiveProcedure`。

## 9. 下一步：Subtask 4（main.cpp）

- 建 `CompileEnv`、`Expander`、全局 `Env`；
- 循环：读一个 datum → 展开 → 分析 → 求值 → 非 Void 打印并换行；
- 错误输出到 `std::cerr`，继续处理后续输入，EOF 返回 0；
- 交互终端（`_isatty`）先打印 `scheme> ` 并 flush 再 `peek()`；管道模式不要多余提示符；
- 然后 `expander`（Subtask 5）。
