# Subtask 5 — Expander 讲解

> 代码：`src/Expander.cpp`（全部实现 + `Expander::Impl`）、`src/main.cpp`（接入 Expander）。
> 测试：`python test\run_tests.py --oj-exe ./code.exe --repl-exe ./build/SCHEME_INT.exe` → 57/57。
> 尚未 commit（等确认）。

## 1. 为什么需要这一步

Analyzer 只认识 6 个核心特殊形式：`quote`、`if`、`begin`、`define`、`set!`、`lambda`。
但写程序时我们还想用：

- `let`、`letrec`、`cond`、`and`、`or`（**派生形式**：能用核心形式表达，但写起来方便）
- `define-syntax` / `syntax-rules`（**宏**：用户自己定义的新语法）

Expander 坐在 Reader 和 Analyzer 中间，任务只有一个：**把派生形式和宏调用改写成核心形式**，
再交给 Analyzer。它只处理“语法数据”（Datum），不执行程序。

```text
(let ((x 2)) (+ x 1))   ──Expander──►   ((lambda (x) (+ x 1)) 2)   ──Analyzer──►  AST
```

## 2. 派生形式的改写规则

| 输入 | 改写成 |
|---|---|
| `(let ((x e) ...) body ...)` | `((lambda (x ...) body ...) e ...)` |
| `(letrec ((n e) ...) body ...)` | `(let ((n #f) ...) (set! n e) ... body ...)`（`let` 继续展开） |
| `(cond)` | `(if #f #f)`（Void） |
| `(cond (else e ...))` | `(begin e ...)` |
| `(cond (test e ...) rest...)` | `(if test (begin e ...) (cond rest...))` |
| `(cond (test) rest...)` | `(let ((tmp test)) (if tmp tmp (cond rest...)))` |
| `(cond (test => proc) rest...)` | `(let ((tmp test)) (if tmp (proc tmp) (cond rest...)))` |
| `(and)` / `(and e)` / `(and e1 e2 ...)` | `#t` / `e` / `(if e1 (and e2 ...) #f)` |
| `(or)` / `(or e)` / `(or e1 e2 ...)` | `#f` / `e` / `(let ((tmp e1)) (if tmp tmp (or e2 ...)))` |

要点：

- **`let` 用 lambda 实现**：为什么初始化式在外层求值？因为展开成函数调用后，实参先求值、再进入
  lambda 参数帧。所以 `(let ((gx 2) (gy (+ gx 3))) ...)` 里的 `gy` 用的是外层 `gx`。
- `let`、`letrec` 的绑定子句必须是“两元素列表，名字是符号”，否则报错；`(let ((x 1)))` 缺 body 也报错。
- **`cond` 的 test-only 和 `=>` 必须把 test 只算一次**，所以引入临时变量 `tmp`：
  `(let ((tmp test)) (if tmp ...))`。临时变量名由 `fresh_name("cond-tmp")` 生成，形如
  `cond-tmp#3`——用户写不出带 `#` 的名字，所以不可能撞名。
  `=>` 的 `proc` 放在 `if` 的真分支里，所以 test 为假时它不会被求值。
- `else` 必须是最后一个子句且至少一个结果表达式；`=>` 子句必须恰有一个过程表达式；没有匹配分支时
  展开为 `(cond)` → `(if #f #f)`（Void）。
- `and`/`or` 必须短路并返回“决定结果的那个原值”：`(or 0 3)` → `0`，`(and #t 0 #f)` → `#f`。

## 3. 宏：define-syntax + syntax-rules

```scheme
(define-syntax when
  (syntax-rules ()
    ((when test body ...) (if test (begin body ...) #f))))
```

- `define-syntax` 登记一条宏；它**不产生表达式**，所以 `expand_top_level` 返回 `nullopt`，
  调用方跳过分析/求值、不打印。
- `syntax-rules` 第一部分是 **literal 列表**（`()`）；后面每个规则是 `(pattern template)`。
- 调用 `(when (> n 0) n)` 时：
  1. 取第一个规则，把**模式去掉第一个元素后的部分**与调用的实参部分匹配：
     `(test body ...)` 对 `((> n 0) n)`；
  2. `test` 绑定 `(> n 0)`，`body ...` 绑定序列 `[n]`（0 个或多个）；
  3. 用模板 `(if test (begin body ...) #f)`，把模式变量替换成捕获的语法片段：
     `(if (> n 0) (begin n) #f)`；
  4. 结果还要**继续递归展开**（结果里可能还有 `let`/宏调用）。

### 模式匹配规则

- `_`：通配符，匹配任意东西，不绑定；
- literal 列表里的名字（如 `keep`）：必须和输入同名符号匹配（本项目按名字比较）；
- 其它符号：模式变量，捕获输入的语法片段；同一规则里重复出现时必须与已捕获的相等；
- 数字/布尔/字符串/字符：必须相等；
- 列表：逐项匹配；`sub ...` 匹配 0 个或多个 `sub`（**回溯**：尝试不同长度）；
- 点对模式 `(a . b)`：`b` 匹配剩下的尾部（可以是任意 datum）；
- 规则的**第一个元素**（模式里的宏名）不参与匹配（标准做法），调用时已经用宏表按名字找到宏。

### 模板填充

- 模式变量替换成捕获的语法片段；
- 模板中的 `sub ...`：根据“sub 里出现的重复模式变量”的捕获长度重复 0..n 次；
  所有出现在同一重复模板中的重复变量长度必须一致；嵌套 `...` 按层次逐级展开
  （`(rows ((x ...) ...))` → `(list (list x ...) ...)`）；
- 模板里的模式变量如果没有处在对应层的 `...` 下（例如重复变量直接裸用）→ 报错；
- 匹配不到任何规则 → 报错（OJ 里就是 ERROR）。
- **规则按顺序取第一个匹配成功的**。

### 宏定义的“定义段”限制

`define-syntax` 只能出现在**第一个普通顶层表达式之前**。`expand_top_level` 维护
`definition_section_closed`：一旦处理过任何非 `define-syntax` 的顶层 datum，就置为 true；
之后再遇到 `define-syntax` 就抛错。这就是官方用例 08 里
`(define-syntax too-late ...)` 在 `(my-and 1 2)` 之后报错的原因。

### 卫生性（本项目支持的这一部分）

两个问题都要解决：

```scheme
(define-syntax add-one
  (syntax-rules ()
    ((add-one x) (+ x 1))))

(let ((+ (lambda (a b) 999)))
  (add-one 4))            ; 应该是 5，不是 999
```

```scheme
(define-syntax with-temp
  (syntax-rules ()
    ((with-temp expr)
     (let ((tmp 100)) expr))))

(let ((tmp 9))
  (with-temp tmp))        ; 应该是 9，不是 100
```

我们的做法：

1. **模板引入的标识符改名为唯一名**：`tmp` → `tmp#1`，`+` → `+#1`。`#` 不是合法标识符字符，
   用户写不出这个名字，所以不会和调用处的局部变量（`tmp`、`+`）撞上。
   同一次宏展开里同一个名字的多次出现用同一个新名字（绑定和引用还对得上）。
2. **每个新名字记一条 alias**：`+#1 → +`。Analyzer 解析 `+#1` 时先按普通词法找，找不到再查
   根 `CompileEnv` 的 `introduced_aliases`，于是解析成**全局的 `+`**——这就是“模板自由标识符
   通过定义侧 alias 解析”，调用处的局部 `+` 捕获不到它。
3. **不改名的东西**：核心/派生关键字、已定义的宏名（这样递归宏才能继续展开）、
   `quote` 里面的数据（`(quote (a b))` 是数据，不应该被改名）。
4. 派生形式 `cond`/`or` 自己产生的临时变量用 `#` 形式的唯一名，天然不会被捕获。

`Expander::register_aliases(CompileEnv&)` 把当前积累的 alias 注入 Analyzer 的根环境；
`main.cpp` / `oj_main.cpp` 都在展开后、分析前调用它。

> 限制：literal 匹配只按符号名，不是完整的词法绑定身份比较；所以这不是完整的 R5RS hygienic
> macro 系统（OurScheme 5.5 也明确说了这一点）。

## 4. main.cpp 的接入

```cpp
Expander::Expander expander;                 // 循环外：宏表、alias、计数器长期存在
...
const Datum source = Reader::read_datum(input);
const auto expanded = expander.expand_top_level(source);
if (!expanded) continue;                     // 宏定义：不分析、不打印
expander.register_aliases(compile_environment);
const auto ast = Analyzer::analyze(*expanded, compile_environment);
```

OJ 的 `INTEGRATION` 模式早就按同样顺序调用；现在两条路径行为一致。

## 5. 验证

```powershell
python test\run_tests.py --oj-exe ./code.exe --repl-exe ./build/SCHEME_INT.exe
# reader 29/29, analyzer 5/5, evaluator 11/11, expander 8/8, integration 4/4 = 57/57
```

额外手测过：`(let ((x 1) (y 2)) (let ((x y) (y x)) (list x y)))` → `(2 1)`；
`(cond (#t))` → `#t`；`(letrec () 1)` → `1`；宏模板里的 `'foo` 保持 `foo`；
`(swap! tmp p)` 不捕获用户的 `tmp`；模式 `(x ... y)` 能匹配 `(collect 1 2 3)` → `((1 2) 3)`。

## 6. CR 问答

1. **Q：`(let ((x 2) (y 3)) (+ x y))` 展开后是什么？为什么初始化式不会看到新绑定？**
   A：`((lambda (x y) (+ x y)) 2 3)`。参数是在调用前由外层环境求值的，之后才建立 `x,y` 参数帧，
   所以初始化式看不到同组的新名字。

2. **Q：`(cond (test))` 为什么不直接展开成 `(if test test rest)`？**
   A：那样 `test` 会被求值两次（条件一次、结果一次），有副作用或昂贵时不对。用
   `(let ((tmp test)) (if tmp tmp rest))` 保证只求值一次。

3. **Q：`=>` 的 `proc` 为什么不提前求值？**
   A：展开把 `(proc tmp)` 放在 `if` 的真分支；条件为假时不会求值 `proc`。这保留了原语义。

4. **Q：`(+ x 1)` 模板里的 `+` 为什么不会被调用处的 `(let ((+ ...)) ...)` 捕获？**
   A：卫生性改名：模板的 `+` → `+#1` 并登记 alias `+#1 → +`。调用处的 `+` 是另一个名字，局部帧里
   没有 `+#1`；Analyzer 查 alias 最终落到全局 `+`。

5. **Q：`with-temp` 里模板的 `tmp` 和用户的 `tmp` 怎么区分？**
   A：模板的 `tmp` 改名成 `tmp#N`，`expr` 是模式变量，替换时原样代入用户提供的 `tmp`（不改名）。
   展开后为 `(let ((tmp#N 100)) tmp)`，语言规则把用户的 `tmp` 解析到外层 `(let ((tmp 9)) ...)`。

6. **Q：`my-and` 的模板里调用自己，为什么不会无限改名/失效？**
   A：模板填充时，名字若在当前宏表里就**不改名**（属于语法关键字/宏名）；展开结果再递归展开时
   还能识别 `my-and`，按规则长度递减，最终命中基础规则。

7. **Q：为什么 `define-syntax` 之后不能再定义宏？**
   A：项目规定宏定义属于顶层 definition section；一旦出现普通表达式，就给宏表“封口”，避免
   宏定义与已展开的语义顺序产生歧义。实现用 `definition_section_closed` 标记。

8. **Q：`(quote (x ...))` 在模板里怎么处理？**
   A：`quote` 内部仍是数据，但模式变量需要替换、`...` 仍要按长度展开；只是模板引入的符号不改名。
   例：`(head-tail (a . b))` 的模板 `(quote (x . y))` → `(quote (a . b))`。

9. **Q：宏和函数的区别？**
   A：函数先求值实参再调用；宏接收的是**语法片段**，不做求值，而是按模式改写代码，发生在分析之前。
   所以 `(when #f (/ 1 0))` 里的 `(/ 1 0)` 只是被写进展开结果的分支，最终因为 `if` 不选中而不执行。

## 7. 全部完成后的状态

- Subtask 0–5 的功能和官方 57 条黑盒测试全部通过；
- 正式提交前还有：更新文档、按需清理，以及可选的 Bonus（尾递归已经具备能力，可用于选项 A）。
