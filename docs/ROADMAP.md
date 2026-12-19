# Scheme Pro — 路线图与学习手册（陪你做到 CR）

> 这份文档是"项目地图 + 学习计划"，不是答案。每完成一个阶段，我们会在 `docs/` 下补一份该阶段的
> 讲解与 CR 问答，并对照 OJ 协议自测。
>
> 当前状态（2026-12-19）：已合并助教两次远程更新（官方 `test/` 套件；修订版 DELIM/约分规则；
> REPL 交互/非交互模式指南；`Datum` 访问器修复；Expander 骨架改为 pass-through）。
> **Subtask 0 与 Subtask 1（Reader）已完成**：官方 reader 用例 29/29 通过；其余阶段仍是 `TODO`。

---

## 0. 一句话认识这个项目

写一个解释器：把字符流 `" (+ 1 2)"` 一步步变成值 `3`。五个阶段各管一件事：

```text
源文本 --Reader--> Datum --Expander--> 核心 Datum --Analyzer--> AST --Evaluator--> 值/副作用
                                        (宏/派生语法)              (词法地址)      (环境/闭包)
```

`Datum is Program, Program is Datum`：读进来的数据结构和程序是同一套表示。

### 交付物清单

| 文件 | 内容 | 分值 |
|---|---|---|
| `CMakeLists.txt` | 3 个库/程序目标 + `code` | 不单独计分（构建前提） |
| `src/Reader.cpp`（+ 可改 `include/Reader.h`） | 字符 → Datum | 20 |
| `src/Analyzer.cpp`（+ 头文件里加 AST） | Datum → AST，词法解析 | 20 |
| `src/Evaluator.cpp` + `src/Frame.cpp` | 环境、闭包、原语、求值 | 20 |
| `src/main.cpp` | 交互循环 | 5 |
| `src/Expander.cpp` | let/letrec/cond/and/or + `syntax-rules` | 15 |
| — | Code Review（讲清设计与细节） | 25 |
| — | Bonus 三选一，5 分/项，封顶 10 | ≤10 |

**总分 100 封顶**：80 分代码 + 25 CR + 10 bonus。验收时间 12 月 25 日（还有 13 天）。

---

## 1. 已经给你的基础设施（必须理解，不能"绕开"）

### 1.1 `Datum`：值的统一表示

- `Datum` 是 **`shared_ptr<DatumBase>` 的薄包装**（值语义拷贝 = 共享底层对象）。
- `DatumBase::type` 是标签；`write()` 是虚函数。子类型：`Boolean/Integer/Rational/
  Character/String/Symbol/Pair/NIL/Primitive/Closure/Void`。
- `NilDatum` 是**全局单例**（`NilAccessor::nil_datum()`），生命周期用 no-op deleter。
  → 判断空表用 `getType() == D_NIL`，**不要** `new NilDatum`（构造函数私有）。
- `PairDatum` 的值是 `std::pair<Datum, Datum>`；`PairDatum::write` 已经实现了
  `(a b . c)` 的打印，你直接复用。
- `Datum` 没有默认构造函数：容器里要么 `Datum(NilAccessor::nil_datum())` 初始化，要么用 `std::optional<Datum>`。
- `Datum::operator->()` / `operator*()` / `get()` 在上游 `5cda0be` 被修正为返回**底层 `DatumBase`**
  （之前错误地返回 `this`）。所以现在 `datum->getType()` 可用；取 `shared_ptr` 仍写 `datum.base`。

### 1.2 `Frame::CompileEnv`：**编译期**名字环境

```cpp
struct CompileEnv {
    CompileEnv* parent;
    std::vector<std::string> local_vars;                    // 本层槽位，下标=slot
    std::unordered_map<std::string,std::string> introduced_aliases; // 卫生性别名（只看 root）
    std::pair<int,int> resolve(const std::string&) const;   // (depth, index)，找不到 (-1,-1)
    std::pair<int,int> add(const std::string&);             // 追加槽位，返回 {0, index}
    void remove_last();
    bool is_global() const;                                  // parent == nullptr
    void add_alias(const std::string& introduced, const std::string& original);
};
```

- `resolve` 从当前层向外走，`depth=0` 是当前层；找不到时**回退查 root 的 alias 表**，
  且只在 root 的 `local_vars` 里找目标。这就是宏"定义侧作用域"的实现入口。
- `CompileEnv` 只在分析期存在；它的槽位布局必须与运行期 `Env` 一致（同一个 `depth/index` 两边通用）。
- `add_alias` 会走到 root 再插入。

### 1.3 `Frame::Env`：**运行期**环境（空壳，由你设计）

接口只有 `Env(parent)` / `get(depth,index)` / `set(depth,index,value)` / `add(value)`。
最自然的实现：`std::vector<Datum> slots; std::shared_ptr<Env> parent;`
（`enable_shared_from_this` 已继承，说明闭包要拿 `shared_ptr<Env>` 保活。）

### 1.4 `Evaluator`：已经定好的骨架

- `EvalResult = variant<Datum, TailCall>`，`TailCall{procedure, arguments, environment}`。
- `ProcedureDatum::apply(args, Env&)` 是虚函数 → `PrimitiveProcedure`（`std::function`）
  与 `ClosureProcedure`（参数名 + 可选 rest + body AST + 捕获环境）。
- `evaluate(node, env, tail_position)`、`apply(proc, args, env)`、`make_global_environment(CompileEnv&)`。
- **尾递归接口是留好的**：不做 TCO 也能完成基础分；做 TCO 只需 `evaluate`/`apply` 里对
  `TailCall` 做循环（不递归），各节点在尾位置返回 `EvalResult::tail_call(...)`。

### 1.5 `Expander`：pimpl

`Expander::Impl` 由你定义（建议：宏表 `unordered_map<string, Macro>` + 定义段是否结束的
标志 + 别名表 + 计数器的唯一名生成器）。`expand_top_level` 返回 `nullopt` 表示"宏定义，
不产生表达式"；`register_aliases(CompileEnv&)` 把定义侧别名注入分析器。

> 上游 `4ca5452` 把骨架里的 `expand_top_level` 改成**原样返回 datum**（`register_aliases` 为空操作），
> 这样核心语法还没实现 Expander 时也能跑 INTEGRATION 测试。实现 Subtask 5 时要替换掉这个
> pass-through，行为按 OurScheme §5 来。

### 1.6 `src/oj_main.cpp`：OJ 驱动（已给，不改）

四种模式：`READER`（逐 datum 打印，读失败输出 `ERROR` 并结束）、`ANALYZER`（OK/ERROR）、
`EVALUATOR`（不展开）、`INTEGRATION`（展开+分析+求值）。它已经演示了正确的调用顺序：

```cpp
expander.expand_top_level(source) → expander.register_aliases(compile_env)
→ Analyzer::analyze → Evaluator::evaluate(*ast.get(), *env, true)
```

CMake 必须把 `oj_main.cpp` 构建成名为 `code` 的可执行文件并**放在仓库根目录**。

---

## 2. 分阶段计划（每阶段都有"能讲清"的标准）

### Subtask 0 — CMake ✅ 已完成

`CMakeLists.txt` 定义 `UTILITY`（Exception/Frame/Datum）、`SCHEME_LIB`（四阶段，PUBLIC 依赖
UTILITY）、`SCHEME_INT`（main.cpp）、`code`（oj_main.cpp，输出到源码根目录）。
`include/` 通过 `target_include_directories(UTILITY PUBLIC include)` 传递。

验证（本机）：

```powershell
cmake -S . -B build -G "MinGW Makefiles"   # 注意：Ninja 在本机会卡在 ABI 探测
cmake --build build
```

产物：`build/SCHEME_INT.exe`（当前打印 TODO 并返回 1，符合预期）、根目录 `code.exe`
（输入 `READER` + `42` 输出 `ERROR`，符合骨架预期）。

CR 会被问：为什么 `SCHEME_LIB` 用 `PUBLIC` 链 `UTILITY`？`PRIVATE`/`INTERFACE` 区别？
为什么 `code` 要设 `RUNTIME_OUTPUT_DIRECTORY`？

### Subtask 1 — Reader（20）

目标：`Reader::read_datum(CharStream&)` 每次读**一个** datum，后续留给下一次调用。

必须覆盖：布尔、整数（`#b/#o/#d/#x`，小写前缀）、有理数、字符 `#\a`、字符串（`\n \t \\ \"`）、
符号（INITIAL/SUBSEQUENT/`+`/`-`/`...`）、空表、proper/dotted list、`'x → (quote x)`、
空白与 `;` 注释、多个 datum、非法 token 报错、EOF 报错。

推荐实现顺序（也是我们学习顺序）：

1. `CharSets` 一组判定函数（对照 OurScheme 1.1/1.2 的 regex 表）；
2. token 扫描（在 delimiter 处结束；修订版 `DELIM` 已明确包含空白、`;`、`(`、`)`、`"`、`'`、EOF）；
3. `validNumber`（radix → 符号位 → 数字体 → 可选 `/` 分母；`int64` 累积后检查 `int` 范围；
   有理数按修订版要求约分到最简分数，分母为 1 时存成整数）；
4. `validSymbol`；
5. `read_datum`：跳过 trivia → 分派 → 列表/点对递归 → quote 缩写。

CR 必答：`12abc` 为什么必须报错而不是拆成 `12` + `abc`？`(a . b c)` 错在哪？`+.5` 合法吗？
`#t(` 合法吗？`"a\qb"` 怎么处理？`line_` 为什么记在 `CharStream`？

### Subtask 2 — Analyzer（20）

目标：设计 AST 节点（`ASTNodeBase` 子类 + `eval`），把 Datum 变成可执行结构，同时解析词法地址。

核心节点建议：`Literal`、`Variable{depth,index}`、`Quote`、`If`、`Begin`、`Define`、`Set`、
`Lambda`、`Call`。`define` 只允许顶层；`(define (f x) ...)` 脱糖成 `define f (lambda ...)`；
新名字在分析初始化式**之前**预留，失败则 `remove_last()` 回滚；重复定义报错；未绑定变量报错；
lambda 参数重复报错、无 body 报错；`quote`/`if`/`begin`/`set!` 形状检查。

CR 必答：为什么引用变量要存 `(depth,index)` 而不是字符串？内层同名怎么遮蔽？`(define x x)`
为什么能/不能分析？`(lambda (x x) x)` 错在哪一层？`(if #t 1)` 结果类型？

### Subtask 3 — Evaluator（20）

目标：实现 `Env`、闭包调用、原语、数值、谓词、输出。

要点：只有 `#f` 为假；`if` 只求值选中分支；`begin` 顺序；`define/set!` 返回 Void；
lambda 捕获定义时环境；调用时新建帧、参数按槽位填入；`ClosureProcedure::apply` 用捕获环境
建子帧，body 依次求值；原语做 arity/type 检查；有理数用 `int64` 交叉乘、结果约分、
分母 1 时可保持 `Rational`（`write` 输出 `2/1`？——注意 OurScheme 说"分母为 1 时结果可为整数"，
建议归一成 `Integer`，避免输出难看）；`eq?` 按值/身份、`equal?` 递归结构；`write` 不换行、
`newline` 换行；`display` 按 README 建议实现（OurScheme 说非必需，加了不扣分）。

CR 必答：闭包为什么能让 `(make-counter 0)` 的两个 `n` 互不影响？`Env::set` 为什么要能
"追加槽位"？`apply` 的 `Env&` 参数对闭包有用吗？`(eq? 1/2 1/2)` 结果？`(/ 1 0)` 在哪层报错？

### Subtask 4 — main 交互循环（5）

`main.cpp`：建 `CompileEnv` + 全局 `Env` + `Expander`；循环 `read_datum → expand（第 5 阶段后）
→ analyze → evaluate`；非 Void 用 `Datum::write` 打印并换行；单个表达式异常打印诊断后继续；
EOF 正常退出返回 0；Reader 错误后尽力恢复。

**上游 2026-12-19 新增要求（README「必看：交互模式与非交互模式」）**：REPL 要区分终端与管道/重定向：

- 交互终端（`_isatty(_fileno(stdin))` / `isatty(fileno(stdin))`，跨平台用 `#ifdef _WIN32`）：
  **先输出提示符并 `std::flush`，再 `peek()`**，否则阻塞时屏幕一片空白；
- 非交互输入：先检查 EOF 再决定是否打印提示符，或干脆不打印；结果写 `std::cout`、诊断写 `std::cerr`，
  出错后继续处理后续表达式，EOF 时返回 0。测试脚本会自动剥离行首 `scheme> ` 提示符。

### Subtask 5 — Expander（15）

派生形式：`let`（普通）、`letrec`（占位 `#f` + `set!`）、`cond`（`else`/test-only/`=>`）、
`and`/`or`（短路且返回原值）。宏：`define-syntax` + `syntax-rules`（literal、多条规则、
`_` 通配、`...` 重复/嵌套、dotted 模式）；定义段限制（首个普通表达式后禁止宏定义）；
卫生性（模板引入名唯一化 + 自由标识符 alias 到定义侧全局名）。

CR 必答：`(cond (test))` 为什么要临时变量？`=>` 的过程什么时候求值？`letrec` 为什么先绑 `#f`？
模板里的 `temporary` 为什么不会捕获调用处的 `temporary`？`...` 嵌套时模板怎么对齐重复次数？
为什么 literal 匹配按名字是"不完整卫生性"？

---

## 3. 本机环境结论

| 项 | 值 |
|---|---|
| CMake | 4.4.3（`D:\mingw64\bin`，要求 ≥4.2） |
| 编译器 | g++ 16.2.0（MinGW-w64 UCRT，支持 C++23） |
| 生成器 | **必须用 `-G "MinGW Makefiles"`**；Ninja 在本机会卡在 "Detecting CXX compiler ABI info"（本机 cmake+ninja 组合的问题，不是项目问题） |
| 构建 | `cmake -S . -B build -G "MinGW Makefiles"` 然后 `cmake --build build` |
| 产物 | `build/SCHEME_INT.exe`；根目录 `code.exe`（Linux 下为 `code`） |

> 换机器/换生成器时，用默认生成器即可；`.gitignore` 已忽略 `/build/` 和 `code`。

---

## 4. 测试与自测策略

**官方测试套件已随 2026-12-14 的远程更新进入仓库**（`test/`，共 5 个阶段）。它只用黑盒协议
（`./code` 的四种模式 + `./build/SCHEME_INT`），不依赖你的内部 AST 类名，所以可以直接当验收标准：

```powershell
python test\run_tests.py --stage reader --oj-exe ./code.exe -v        # 当前已完成
python test\run_tests.py --stage analyzer --oj-exe ./code.exe -v
python test\run_tests.py --stage evaluator --driver oj -v             # 未接 REPL 前
python test\run_tests.py --stage evaluator -v                         # 接 REPL 后
python test\run_tests.py -v                                           # 全量
```

用例边界可以看 `test/cases/`：reader 29 条、analyzer 5 条、evaluator 11 条、expander 8 条、
integration 4 条。OJ 隐藏测试比它更全，所以 CR 追问的边界（`12abc`、`(a . b c)`、`#tfoo`、
`1/-2`、`4/2`、`(cond)` 等）仍然要能自己解释。

---

## 5. CR 准备法（贯穿全程）

每完成一个阶段，写 5 条"设计决策卡"（在 `docs/` 里）：**做了什么选择 / 为什么不选另一种 /
它的失效边界 / 一个能演示的用例 / 如果重做会改什么**。
CR 时助教问的多半是"为什么这样设计"和"这个输入你输出什么"，而不是背 API。

---

## 6. 建议时间表（12/13–12/25）

| 日期 | 目标 |
|---|---|
| 12/13–12/14 | Reader 完成 + 自测；讲清 token 规则 |
| 12/15–12/16 | Analyzer 完成；能解释词法地址 |
| 12/17–12/18 | Evaluator 完成（不含 TCO）；跑通闭包/有理数 |
| 12/19 | REPL + OJ 四模式联调；错误恢复 |
| 12/20–12/21 | Expander 派生形式完成 |
| 12/22–12/23 | `syntax-rules` + 卫生性；边界测试 |
| 12/24 | Bonus（推荐 A 尾递归）+ CR 预演 |
| 12/25 | 缓冲/验收 |

## 7. Bonus 怎么选

- **A 尾递归（推荐）**：接口已留好（`tail_position` + `TailCall`）。只需 `evaluate`/`apply`
  对 `TailCall` 循环，并让 `if`/`begin`/body 最后一个表达式把尾位置传下去。移植成本低，
  可以自测 1,000,000 次自递归/互递归。
- **B 垃圾回收**：需要 Valgrind（Linux），本机 Windows 不方便验收；且要处理闭包-环境循环。
- **C 贡献 PR / D Git 历史**：非代码，但需要真实产出与说明，酌情。

---

## 8. 接下来我们怎么配合（待你确认）

三种模式：

1. **你写我审（推荐，学得最扎实）**：我讲需求与设计 → 你写 → 我看代码、指出问题、给测试。
2. **我写你读**：我写参考实现 + 逐行讲解 → 你必须回答我的检查问题，答不上来就回炉。
3. **混合**：骨架/样板我写，核心算法（token 扫描、模式匹配、TCO 循环）你写。

下一步默认从 **Reader 第 1 课：字符分类与 token 规则** 开始。
