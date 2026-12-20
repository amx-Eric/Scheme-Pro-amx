# Subtask 4 — main 交互循环讲解

> 代码：`src/main.cpp`。测试：`python test\run_tests.py --stage evaluator --oj-exe ./code.exe --repl-exe ./build/SCHEME_INT.exe`（REPL 驱动 11/11；reader 29/29、analyzer 5/5 回归通过）。
> 尚未 commit（等确认）。

## 这一阶段做什么

把前三个阶段的零件装成一个能一直用的解释器：

```text
键盘/管道输入 ──► Reader 读一个 datum ──► Analyzer 分析 ──► Evaluator 求值
                       ▲                                              │
                       └──────── 下一个 datum（环境保留） ◄────────────┘
                              非 Void 结果用 Datum::write 打印 + 换行
```

关键点：**`CompileEnv` 和运行时 `Env` 只建一次，跨输入保留**。所以 `(define x 10)` 之后输入 `(+ x 1)` 能得到 11。
（README 说 Subtask 5 再把 Expander 接进来；本阶段是直接 Reader → Analyzer。）

## main.cpp 的结构

1. **判断交互模式**（README「必看：交互模式与非交互模式」）：

   - Windows：`_isatty(_fileno(stdin)) != 0`；其他系统：`isatty(fileno(stdin)) != 0`；
   - 交互终端：**先打印 `scheme> ` 并 `std::flush`，再 `peek()`**（否则阻塞时屏幕空白）；
   - 管道/重定向：先用 `skip_trivia` 跳到下一个 token，若 `peek() == -1` 就正常退出（返回 0），
     有内容时才打印提示符（测试脚本会自动剥掉行首的 `scheme> `）。

2. **初始化**：

   ```cpp
   Frame::CompileEnv compile_environment;
   const auto environment = Evaluator::make_global_environment(compile_environment);
   Reader::CharStream input(std::cin);
   ```

   两者是配套的：`make_global_environment` 一边给 `CompileEnv` 登记 24 个原语名，一边往全局
   `Env` 里按同样顺序放 24 个 `PrimitiveProcedure`——槽位顺序一致，之后 `define` 才能对齐。

3. **循环**：

   - `skip_trivia(input)` 跳过空白和 `;` 注释；到 EOF 就 `break`；
   - `Reader::read_datum(input)` 读一个 datum（Reader 出错时抛异常，被 catch）；
   - `Analyzer::analyze(source, compile_environment)` 分析，得到 AST；
   - `Evaluator::evaluate(*ast.get(), *environment, true)` 求值（顶层传 `tail_position = true`，与 OJ 驱动一致）；
   - 结果不是 `Void` 才 `value.base->write(std::cout); std::cout << '\n';`——所以 `define`/`set!`
     不打印，`(if #f 1)` 得到 Void 也不打印，而 `write`/`newline` 自己产生的输出不受影响。

4. **错误恢复**：

   ```cpp
   try { ... } catch (const std::exception& e) { std::cerr << "error: " << e.what() << '\n'; }
   ```

   正常结果走 `std::cout`，诊断走 `std::cerr`；单个表达式出错不会退出，循环继续读下一个 datum。
   整个进程在 EOF 时 `return 0`。

## 手动验证

```powershell
$in = "(define x 10)`n(+ x 1)`n(car 1)`n(+ x 2)`n(unbound-name)`n"
$in | .\build\SCHEME_INT.exe
```

stdout 会看到 `11`、`12`（前面带被测试脚本剥离的 `scheme> `），stderr 看到两行错误，退出码 0。
环境在 `define` 之后仍然保留——`(+ x 1)`、`(+ x 2)` 都能取到 x。

## CR 问答

1. **Q：为什么 `CompileEnv`/`Env` 要放在循环外面？**
   A：它们就是“解释器的状态”：已经定义的名字、每个变量的槽位、以及名字到 `(depth,index)` 的分配。
   放循环里每次输入就重置，`(define x 10)` 下一行的 `(+ x 1)` 就会找不到 x。

2. **Q：为什么交互模式要先打印提示符再 `peek`？**
   A：`peek()` 在输入缓冲为空时会阻塞等待键盘输入；先 `peek` 再打印的话，终端一直空白直到用户
   盲打输入。管道模式相反：先判断 EOF，避免在结尾多打印一个孤立提示符。

3. **Q：为什么诊断写 `cerr` 而结果写 `cout`？**
   A：README 的要求；测试脚本按 stdout 比对值、按 stderr 行数核对 @ERROR。混在一起会让正常输出
   和错误无法区分。

4. **Q：`Void` 不打印，那 `write` 和 `(newline)` 的输出怎么处理？**
   A：它们直接写 `std::cout`（在 `PrimitiveProcedure` 里），返回 Void 只影响“要不要再打印返回值”；
   `write` 本身不换行，`newline` 写 `\n`，而 REPL 对非 Void 结果才补换行。

5. **Q：Reader 错误后也能继续吗？**
   A：本实现 catch 后继续循环，尽力从当前位置读下一个 datum。若错误发生在读取中途（如未闭合
   字符串/括号已经吃到 EOF），后续可能直接 EOF 结束；README 也说明了“不能保证每种情况都精准同步”。
   OJ 的 READER 模式则是出错就结束，两者是不同驱动的约定。

## 下一步

Subtask 5（Expander）：在 main 循环里把 `Expander` 接在 Reader 之后、Analyzer 之前；
`expand_top_level` 返回 `nullopt` 时（宏定义）跳过分析/求值；`register_aliases` 在分析前调用。
