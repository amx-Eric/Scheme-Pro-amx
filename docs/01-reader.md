# Subtask 1 — Reader 讲解与 CR 问答

> 代码：`src/Reader.cpp`；辅助声明：`include/Reader.h`（新增 `CharStream::line()`，去掉三个
> `Lexer` 函数的 `static`，原因见 §4）。
> 测试：`python test/run_tests.py --stage reader --oj-exe ./code.exe`（官方 29 条，全部通过）。

---

## 1. 契约

`Reader::read_datum(CharStream&)`：**消费一个 datum**，把字符流留在它之后的第一个字符上；
下一次调用继续读下一个。没有 datum（只有空白/注释）时抛 `Reader_Error`。

`CharStream` 是 `istream` 的薄封装：`peek()` 看、`get()` 消费、`line_` 在 `get()` 遇到 `\n` 时自增。
它**不做缓冲**，所以"回看一个字符"只能靠 `peek`，不能靠撤销。

## 2. 实现结构

```text
Lexer::CharSets::is_initial / is_digit / is_hex_digit / is_special_subsequent
    / is_delimiter / is_peculiar_identifier     字符分类，直接对应 OurScheme 的 regex 表
Lexer::validSymbol(token)                         IDENTIFIER | '+' | '-' | '...'
Lexer::validNumber(token)                         可选 radix → 符号位 → 数字体 → 可选 "/" 分母
Lexer::digit_check(radix, ch)                     数字是否属于该进制

Reader::read_datum        分派：'(' | ')' | '\'' | '"' | '#' | 其它(atom)
Reader::read_list         '(' 已消费；循环读元素，处理 dotted tail
Reader::read_string       '"' 已消费；处理 4 种转义
Reader::read_character    "#\" 已消费；读一个字符
Reader::read_sharp        '#' 已消费；#t/#f | #\ | #b/#o/#d/#x
Reader::read_atom         token → 先试数字，再试符号，否则报错
Reader::read_quoted       'x  →  (quote x)
skip_trivia               空白 + ';' 行注释
make_list / make_pair     右折叠构造 proper list
```

`read_list` 是本阶段唯一的"递归下降"点：元素本身就是 `read_datum`，所以嵌套列表、`'`
缩写、点对里的 tail 都自动成立。

## 3. 关键设计决策（CR 会问"为什么"）

| 决策 | 原因 | 代价/风险 |
|---|---|---|
| **delimiter 按修订后的 `DELIM`：空白、`(`、`)`、`"`、`;`、`'`、EOF** | 括号是结构必需（否则 `(a)` 的 `a` 会吃进 `)`）；修订版 OurScheme 已把这些写进 `DELIM` | 与旧版文档不一致；`'` 也算终止符，因此 `a'b` 被拆成 `a` + `'b` |
| **token 整体校验**，不做"读一部分就停" | `12abc` 必须整体拒绝；`validNumber` 只有在 `position == text.size()` 时成功 | 需要先扫完整 token，错误位置只能报"整 token 非法" |
| **数字用 `long long` 累积**，超过 `int` 范围返回 `nullopt` | 项目要求超范围报错，而不是溢出成垃圾值 | 边界：`-2147483648` 合法、`2147483648` 非法 |
| **有理数在 Reader 就约分到最简分数**（`6/8`→`3/4`，`-6/4`→`-3/2`），分母为 1 时返回整数 | 修订版 OurScheme §1.1 明确要求"读取有理数字面量时应将分子与分母约分"；`4/2` 存成 `2` 避免打印 `2/1` | 若 OJ 对 `4/2` 期望 `2/1`，会差一个用例（文档没给这种例子，判定为低风险） |
| **点号按"独立 token"判断**：`.` 后紧跟 delimiter 才是 dotted tail | 区分 `(a . b)` 和 `(a ...)`：`...` 是合法符号，不能因为以 `.` 开头就被当成点 | 需要 `peek` 下一个字符；`(.5)` 因此被当成非法 token（项目语法不支持 `.5`） |
| **`#t/#f` 后必须跟 delimiter** | 否则 `#tx` 会被读成 `#t` + `x`，静默吃掉错误 | `#t(` 合法（`(` 是 delimiter） |
| **字符字面量只读一个字符，并要求后面是 delimiter** | 项目不支持 `#\space`；`#\ab` 应报错而不是拆成两个 datum | `#\` 后直接 EOF 报错（官方用例 23）；`#\` + 换行符会被当成换行字符（少见） |
| **字符串只支持 `\n \t \\ \"`** | 与 OurScheme §1.3 表格一致；其他转义报错 | 不支持的转义不会静默保留 |
| **`quote` 缩写直接构造 `(quote x)`** | 后续 Analyzer 只需识别一种形状 | `''x` 自然得到 `(quote (quote x))` |
| **去掉头文件里的 `static`** | 头文件里的 `static` 声明是"每个 TU 一个内部函数"，在只 include 不定义的 TU（如 `oj_main.cpp`）里会触发 `-Wunused-function`，而且和 `Reader.cpp` 里的定义不是同一个实体 | 三个 helper 变成外部链接；全项目只有一个定义，安全 |

## 4. 逐段走查（用例子串起来）

### `42` → `IntegerDatum(42)`
`read_datum` → 不是特殊起始字符 → `read_atom` → `read_token` 读到 EOF（EOF 不是字符，
循环条件 `peek()!=-1` 结束）→ `validNumber("42")`：无 radix、无符号、`42` 每位都是十进制数字、
无 `/`、`position==size` → 返回 `int(42)`。

### `#x2a` → `IntegerDatum(42)`
`read_datum` 看到 `#`，`get` 掉，`read_sharp`：`peek` 是 `x`（radix），于是
`token = "#" + 'x' + read_token(...)` → `"#x2a"` → `validNumber`：radix=16，数字体 `2a`
（`digit_check(16,'a')` 为真）→ `2*16+10=42`。

### `12abc` → `Invalid_Token`
`read_token` 不会在字母处停下（`a` 不是 delimiter），token 是 `12abc`；
`validNumber` 在数字体 `12` 后遇到 `a`（不合法数字）、且没有 `/`、`position != size` → `nullopt`；
`validSymbol("12abc")` 首字符是数字 → `false`；于是报错。
**这就是"token 整体校验"的价值**：如果读数字遇到非法字符就返回 12，错误会被静默吞掉，
`(+ 12abc 1)` 这种输入就会变成另一个程序。

### `(a . b)` vs `(a ...)`
`read_list` 循环里看到 `.`：
- 若 `.` 的下一个字符是 delimiter/EOF → 这是 dotted 分隔点。要求 `elements` 非空、
  点后恰好一个 datum、之后必须是 `)`；满足则返回 `make_list(elements, tail)`。
- 否则 → 这是一个以 `.` 开头的 token（如 `...`），把 `.` 加回 token 继续扫，再走
  `validSymbol`。
`(a . b c)` 在读完 tail `b` 后 `skip_trivia`，`peek` 是 `c` 而不是 `)` → 报
"dotted list must end with ')'"，不会静默丢掉 `c`。

### `'x` → `(quote x)`
`read_datum` 消费 `'`，递归 `read_datum` 得 `x`，再 `make_list({quote, x}, nil)`。

## 5. 已知边界与未实现项（主动说明，避免 CR 被问倒）

- 不支持 `#\space`/`#\newline` 等命名字符（OurScheme 明说不支持）。
- 不支持 `.5`、`1e3`、`+inf.0` 等数字形式（项目语法只有整数/有理数）。
- 不支持 `#;` datum 注释、`#(...)` 向量、方括号。
- `#X`（大写 radix）、`#T`（大写布尔）都报错：项目只接受小写前缀。
- 字符串 `write` 不转义内部引号/反斜线（`Datum` 给定行为），因此 `"a\"b"` 打印后不能原样读回。
- Reader 出错后**字符流位置不一定可恢复**（例如未闭合字符串已经吃到 EOF）；OJ 的 READER
  模式在错误后直接结束，REPL 阶段我们只能"尽力恢复"。

## 6. CR 问答（自测）

1. **Q：为什么 `read_datum` 里还要 `skip_trivia`？OJ 的 `read_next` 不是已经跳过了吗？**
   A：`read_datum` 是公开 API，必须自己保证"从任意位置开始都能读一个 datum"（`read_list`
   递归调用、`read_quoted` 递归调用都依赖它）。OJ 里的 `skip_trivia` 只是为了让"是否 EOF"
   的判断准确，多跳一次是幂等的。

2. **Q：`1/0` 在哪一步被拒绝？**
   A：`validNumber` 里 `parse_digits` 得到分母 0 后显式 `return nullopt`；不是除零崩溃。

3. **Q：`-2147483648` 为什么能读进来？**
   A：符号位单独处理，`parse_digits` 对负数用 `kIntMax + 1` 作为上限；最后转 `int` 时正好是
   `INT_MIN`。正数上限是 `INT_MAX`，所以 `2147483648` 报错。

4. **Q：`#\a` 后面紧跟 `b` 为什么报错，而 `#\a` 后面紧跟 `)` 不报错？**
   A：字符字面量要求一个字符 + delimiter；`)` 是 delimiter（也是列表结构的一部分），`b` 不是。

5. **Q：为什么不把 `is_delimiter` 写成只判断空白和 `;`？**
   A：见 §3 第一行。`(a)` 无法解析；修订版 `DELIM` 已明确包含括号、`"` 和 `'`。

6. **Q：`read_token` 遇到 `"` 会停，那 `abc"def"` 怎么读？**
   A：读成符号 `abc`，再读一个字符串 `"def"`。`"` 是 delimiter，所以这是两个 datum；
   项目没有把"token 之间必须有空白"作为额外约束。

7. **Q：`(a . b . c)` 是怎么被拒的？**
   A：第一个 `.` 进入 dotted 分支；读完 tail `b` 后要求下一个非空白字符是 `)`，但看到 `.`，
   抛 `Unexpected_Token`。这样也顺带拒绝了 `(a . b c)`。

8. **Q：为什么 `(alpha.beta)` 是一个符号而不是点对？**
   A：点号只在"`. ` 后紧跟 delimiter"时才是分隔点；`alpha.beta` 中间没有独立点，
   整个 token 走 `validSymbol`，`.` 是 `SPECIAL_SUBSEQUENT`。

9. **Q：`6/8` 为什么输出 `3/4`？`4/2` 呢？**
   A：修订版 §1.1 要求 Reader 读取有理数字面量时约分到最简分数，所以 `validNumber` 在
   `parse_digits` 之后做一次 `std::gcd`，符号留在分子；分母为 1 时直接返回 `int`，
   `4/2` 输出 `2`。算术阶段会复用同样的归一规则（Evaluator 阶段实现）。

10. **Q：`#\` 后面直接 EOF 为什么报错，而 `#\(` 合法？**
    A：`read_character` 先 `get()` 一个字符：EOF 时返回 -1 → 报错；`(` 是一个真实字符，
    读完后再要求下一个字符是 delimiter（这里是换行/EOF），所以 `#\(` 合法；`#\ab` 则因 `b`
    不是 delimiter 而报错。

## 7. 怎么验证

```powershell
cmake --build build
python test\run_tests.py --stage reader --oj-exe ./code.exe   # 29/29
```

也可以手动：

```powershell
"READER`n#x2a" | .\code.exe        # 42
"READER`n12abc" | .\code.exe       # ERROR
```
