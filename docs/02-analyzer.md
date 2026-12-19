# Subtask 2 — Analyzer 讲解与 CR 问答

> 代码：`src/Analyzer.cpp`（全部 AST 节点类 + 分析逻辑；`include/Analyzer.h` 未改动）。
> 测试：`python test\run_tests.py --stage analyzer --oj-exe ./code.exe`（官方 5 条，全部通过）。

---

## 1. 这一阶段在做什么

输入：Reader 读出的 `Datum`（还只是"语法"）。
输出：`AST::ASTNode`（`std::shared_ptr<AST::ASTNodeBase>` 的包装，每个节点有
`eval(Frame::Env&, bool tail_position)`）。

**不执行程序。** 做三件事：

1. **形状检查**：`quote` 恰好一个参数、`if` 是 2 或 3 个参数、`begin` 非空、`lambda` 有过程体……
2. **名称解析**：把符号换成它在 `CompileEnv` 里的词法地址 `(depth, index)`；找不到 → 报错。
3. **构造节点**：把 Datum 的嵌套结构变成 AST 节点树。

`Analyzer::analyze(datum, env)` 的入口就是 `analyze_expr`（[src/Analyzer.cpp](src/Analyzer.cpp)），
按 `datum.getType()` 分派。

## 2. AST 节点一览

所有节点类都放在 `src/Analyzer.cpp` 的匿名命名空间里，继承 `AST::ASTNodeBase`，
并实现 `eval`。这些类的**成员**就是分析结果，**eval** 是第 3 阶段要用的行为。

| 节点类 | 存什么 | eval 做什么（Evaluator 阶段实现后生效） |
|---|---|---|
| `LiteralNode` | 一个字面量 `Datum` | 直接返回它（布尔/整数/有理数/字符/字符串） |
| `QuoteNode` | 一个 `Datum` | 原样返回（内部**不**再分析） |
| `VariableNode` | `depth`, `index` | `env.get(depth, index)` |
| `IfNode` | test、consequent、可选 alternative | 只有 `#f` 为假；只求值选中分支；尾位置传给分支；没有 alternative 且为假 → Void |
| `BeginNode` | `vector<ASTNode>`（非空） | 依次求值，前几个结果丢弃，最后一个的值/尾调用作为结果 |
| `DefineNode` | `depth`, `index`, 初始化式 AST | 预留槽位 → 求值初始化式 → `env.set`；返回 Void |
| `SetNode` | `depth`, `index`, 值 AST | 求值 → `env.set`；返回 Void |
| `LambdaNode` | 参数名、可选 rest 名、body 节点列表 | 构造 `ClosureProcedure`，记住当前环境（**不执行 body**） |
| `CallNode` | 过程表达式 AST、参数 AST 列表 | 先求值过程，再从左到右求值参数；尾位置返回 `TailCall`，否则调 `Evaluator::apply` |

**`CallNode` 的 `tail_position` 分支**是尾递归 bonus 的接口：不是递归调用自己，而是把
"下一次要调用的过程 + 参数 + 环境" 打包返回，由 `Evaluator::apply` 的循环接管（第 3 阶段写）。

## 3. 词法地址：`depth` 和 `index` 是什么

`CompileEnv` 是一条帧链，每个帧有 `std::vector<std::string> local_vars`。`resolve(name)`：

- 当前帧找不到 → 去 `parent`，`depth` 加 1；
- 找到 → 返回 `{depth, 该名字在本帧 local_vars 的下标}`；
- 全都没找到 → `{-1, -1}`，Analyzer 报"unbound variable"；
- 都找不到时还会查 root 的 `introduced_aliases`（宏的卫生性改名，Expander 阶段用）。

例子（ANALYZER 模式下，oj_main 先登记了 24 个原语：`+` 在 slot 0，…，`newline` 在 slot 23）：

```scheme
(define outer 10)                    ; outer 占 slot 24
(lambda (x)                          ; 帧 E1：x → slot 0
  (lambda (y)                        ; 帧 E2：y → slot 0
    (+ x y outer)))
```

body 里三个引用的地址（E2 是当前帧，E1 是外层，root 是最外层）：

| 符号 | 在哪找到 | depth | index |
|---|---|---|---|
| `y` | E2 | 0 | 0 |
| `x` | E1 | 1 | 0 |
| `+` | root | 2 | 0 |
| `outer` | root | 2 | 24 |

**这就是为什么 Analyzer 不需要在运行时按名字查找**：运行时只需沿 `parent` 走 `depth` 步、取第
`index` 个槽位。

注意：`analyze_lambda` 里的子 `CompileEnv child(&env, locals)` 是**栈上对象**，分析完就销毁了；
但节点里只存整数，不存指针，所以不会悬空。运行时由 `ClosureProcedure::apply` 用相同的槽位
布局新建 `Env`（parent = 捕获的环境）。

## 4. 形状检查清单（我们实现了什么）

- `()` → 不是表达式，报错；
- `(quote)`、`(quote a b)` → quote 必须恰好一个 datum；`(quote X)` 的 X 原样作为数据；
- `(if)`、`(if #t)`、`(if #t 1 2 3)` → 报错；`(if #t 1)`（无 alternative）→ 合法；
- `(begin)` → 报错；`(begin e1 e2 ...)` 合法；
- 非正规列表（`(if #t 1 . 2)`、`(a . b)` 作为表达式）→ 报错（`collect_elements` 返回 false）；
- `define`：
  - 只允许顶层：`env.is_global()` 为假 → 报错（`(lambda (x) (define y x) y)` → ERROR）；
  - `(define 1 2)`、`(define bad-x)`、`(define bad-y 1 2)` 等形状错误；
  - 重复顶层名 → `Double_Definition`（包括与预登记的原语重名，如 `(define + 1)`）；
  - 函数简写 `(define (f x . rest) body ...)` 等价于 `(define f (lambda (x . rest) body ...))`；
  - **先 `env.add(name)` 预留槽位，再分析初始化式**，所以初始化式里可以引用自己（递归）；
    初始化式分析失败时回滚（恢复到加入前的 `local_vars` 大小）；
  - `(define (empty-fn x))`（无 body）→ 报错；
- `set!`：恰好 2 个参数、目标必须是已解析的符号；未绑定 → 报错；
- `lambda`：
  - 形参表：`()` / `x` / `(x y)` / `(x y . rest)` / `(x . rest)`；
  - 重复参数（含 rest）→ 报错；形参不是符号（`(lambda (1) 1)`）→ 报错；
  - 必须有至少一个 body 表达式；
  - 参数在子 `CompileEnv` 中按 `[x, y, …, rest]` 顺序占槽位，与将来 `ClosureProcedure::apply`
    填入实参的顺序一致；
- 未绑定变量（`missing`）→ 分析期报错（不是运行期）；
- **第一个元素是核心关键字时**是特殊形式；**不是关键字时**一律当调用，哪怕操作符是表达式：
  `((if #t + -) 1 2)` 合法（操作符是 `if` 表达式）；`(lambda (+) (+ 1 2))` 合法（`+` 是形参，
  在子帧里遮蔽全局 `+`）。

## 5. 关键设计决策

| 决策 | 原因 |
|---|---|
| 变量节点存 `(depth, index)` 而不是字符串名 | 分析时一次解析，运行时 O(depth) 直接取槽位；未绑定名字提前到分析期发现；名字遮蔽由 CompileEnv 链自然处理 |
| `quote` 的内容不做任何分析 | 数据可以含未绑定的符号、任意嵌套 dot 对，不能当表达式检查 |
| 条件运算符是任意表达式 | `((if #t + -) 1 2)`、`((lambda (x) x) 1)` 都要支持 |
| `define` 先预留后分析、失败回滚 | 支持 `(define f (lambda ... f ...))` 自递归；失败后名字不残留（`03_define_rules_and_rollback` 用例） |
| `define` 的"顶层"判定用 `env.is_global()` | 与给定的 `CompileEnv::is_global()` 接口一致；顶层 `(begin (define x 1) x)` 也被接受（R5RS 允许顶层 begin 中的定义）。副作用：`(if #t (define x 1) 2)` 也会通过——这是跟随接口的取舍，CR 时可说明 |
| `CallNode` 尾位置返回 `TailCall` 而不是直接调用 | 让 `Evaluator::apply` 用一个循环驱动尾调用（bonus A 的 TCO 接口） |
| 节点类放在 `.cpp` 里 | 头文件只暴露 `ASTNodeBase`（虚 `eval`）与 `ASTNode` 包装；外部不需要知道具体节点类型 |

## 6. CR 问答

1. **Q：为什么不直接 eval Datum，要先生成 AST？**
   A：分离"分析"和"执行"：形状/名字错误在分析期一次性发现；变量解析成 `(depth, index)` 后
   求值不用每次按字符串查；同一个 AST 可被多次调用（lambda 的 body）。这也是 README 要求
   的"检查并分析程序结构和名称，将 Datum 转换为你设计的 AST"。

2. **Q：`(define x 10)` 的 `x` 为什么能出现在它自己的初始化式里？**
   A：因为 `env.add(name)` 在分析初始化式**之前**；节点里存下 index，初始化式里的引用解析到同一个
   index；运行时 `DefineNode::eval` 先占位（`env.add(Void)`）再求值再填值。若中途失败，
   Analyzer 回滚 `local_vars`，名字不留。

3. **Q：为什么 `(lambda (x) (define y x) y)` 报错，而 `(define (f x) ...)` 定义过程不报错？**
   A：`define` 只在 `env.is_global()` 时允许；`lambda` 的 body 在子 `CompileEnv` 中分析，
   `is_global()` 为假。函数定义的简写是"`define` + `lambda`"，`define` 本身在顶层。

4. **Q：`(lambda (x x) x)` 和 `(lambda (x . x) x)` 分别在哪一步被拒？**
   A：都在 `analyze_lambda` 里，`register_parameter` 用 `unordered_set` 查重——固定参数重复
   和 rest 与固定参数同名都会被拒。

5. **Q：`(if #t 1)` 没有 else 分支，AST 怎么表示？求值结果是什么？**
   A：`std::optional<AST::ASTNode> alternative_` 为空；条件为假且无 alternative 时 `eval` 返回
   `Void`（项目规定 `(if #f 1)` 得到 Void）。

6. **Q：`(if #t 1 . 2)` 为什么不是"元素 2 作为 alternative"？**
   A：`if` 的形式必须是 proper list；`collect_elements` 遍历 Pair 链，尾部不是 NIL 时返回 false，
   直接报错。`(a . b)` 作为表达式同样被判非法。

7. **Q：`((if #t + -) 1 2)` 为什么合法？AST 长什么样？**
   A：列表第一个元素是 `if` 表达式（不是符号关键字），所以按普通调用处理：
   `CallNode{ procedure = IfNode{...}, arguments = [Literal 1, Literal 2] }`；运行时先求值操作符
   得到过程（`+` 或 `-`），再求值参数并调用。

8. **Q：`(lambda (+) (+ 1 2))` 里的 `+` 是全局原语吗？**
   A：不是。形参表里的 `+` 在子 `CompileEnv` 里占 slot 0；body 里的 `( + 1 2)` 解析到子帧的
   `(0, 0)`，调用的是传进来的参数值；若之后 `(+ 1 2)` 调用时该值不是过程，是运行期错误。

9. **Q：Analyzer 和 Expander 的分工？为什么 `let` 在这里报"未绑定变量"？**
   A：Analyzer 只识别核心形式（quote/if/begin/define/set!/lambda）；`let`、`cond`、`and`、
   `or`、`define-syntax` 是 Expander 的职责。Expander 还没实现时，ANALYZER 模式下这些名字
   就是普通符号 → 未绑定 → ERROR；INTEGRATION 模式下 Expander 先把它们改写成核心形式。

10. **Q：为什么 `begin`、`if` 在尾位置要把 `tail_position` 传给子节点？**
    A：`(if test (f) 0)` 在尾位置时，`(f)` 这个调用也是尾调用；只有一路把 `tail_position` 传下去、
    并且 `CallNode` 在尾位置返回 `TailCall`，`Evaluator::apply` 才能不增长 C++ 栈地循环处理。

## 7. 验证

```powershell
cmake --build build
python test\run_tests.py --stage analyzer --oj-exe ./code.exe   # 5/5
python test\run_tests.py --stage reader --oj-exe ./code.exe     # 回归 29/29
```

当前阶段 EVALUATOR / INTEGRATION 仍会 ERROR：AST 的 `eval` 已经写好，但 `Frame::Env`、
`Evaluator::apply`、原语、`make_global_environment` 还是骨架（下一阶段实现）。

## 8. 下一阶段（Evaluator）要做的事

- `Frame::Env`：`slots` + `parent`，`get/set` 按 `(depth, index)` 走，`add` 追加；
- `Evaluator::apply`：验证过程、循环处理 `TailCall`；`PrimitiveProcedure::apply` 调函数；
  `ClosureProcedure::apply` 建子帧、绑定参数/rest、依次求值 body（最后一个传 `tail_position=true`）；
- 原语：`+ - * / = < > <= >= cons car cdr list pair? null? list? not boolean? number? symbol?
  eq? equal? write newline`（数值用 `int64` 计算、约分，分母 1 → 整数）；
- `make_global_environment(CompileEnv&)`：按顺序登记原语名与槽位，与 `CompileEnv` 完全对齐；
- `Evaluator::evaluate`：调用 `node.eval`，处理返回的 `TailCall`；
- 然后跑 evaluator 用例（`--driver oj` 先，再接 main.cpp）。
