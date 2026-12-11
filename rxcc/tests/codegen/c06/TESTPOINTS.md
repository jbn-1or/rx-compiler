# C6：基本块和远跳

U=手造 IR/单元结构，A=Clang -c，E=自有 .s 在 REIMU 字节及退出码，C=CLI/接线/资源。后端断言均待接入；种子可经 runner 派生 IR 参考测试，但参考汇编不算 E。手写汇编即使在 REIMU 执行也只算 A/C。

| 编号 | 子步 | 源/操作 | 预期/关键断言 | 层次/最早依赖 | 状态 |
| --- | --- | --- | --- | --- | --- |
| C6-01 | C6.1 | [unconditional.rx](unconditional.rx)、手造乱序块 | `loop { break; }` 后仍输出 `42\n`；这一例不需要 `ConditionalBranch`；每块明确跳到目标，不靠排版顺序 | U/A/E；C6.1 | 种子，断言待接入 |
| C6-02 | C6.1 | 手造不同函数含有值/Unit 的 return，并让块编号重复 | 各返回汇至本函数公共尾声；有值入 `a0`；绝对跳 `jalr zero` 不改 `ra` | U/A；C6.1 | 待接入 |
| C6-03 | C6.2 | branch_input.rx 输入 0、1；手造常量和值槽条件 | 分别 10、20；短条件跳只到唯一近标签，两个真实目标均远跳，标签不冲突 | U/A/E；C6.2 | 种子，断言待接入 |
| C6-04 | C6.2 | `p06/loop_control.rx`、`while_condition.rx`、`short_circuit.rx` | `break`、`continue`、后向边、退出条件和短路副作用正确；不引入 `phi` | U/A/E；C6.2 | 种子，断言待接入 |
| C6-05 | C6.1–6.2 | [far_jump.s](far_jump.s)：近条件边、超过 1 MiB 的远块和远调用 | Clang 接受；REIMU 调用远函数返回并打印 `42\n`，再实际跳到远块；模拟程序退出 0 | A/C；只依赖 C0，手写不计 E | 夹具已提供，实际结果见执行日志 |
| C6-06 | C6.1–6.2 | 手造大 IR：在跳过的块中重复无结果 `call`，使代码跨度超过 1 MiB | 实际执行远条件目标、远块、远尾声和远调用；检查实际距离分别超过 4 KiB / 1 MiB，远 `call` 不退化成短 `jal` | U/A；C6.2，另用 REIMU 执行模型探针 | 待接入 |

根目录执行（对象不用于运行）：

```sh
work=$(mktemp -d)
program="$PWD/rxcc/tests/codegen/c06/far_jump.s"
runtime="$PWD/rxcc/runtime/runtime.s"
clang-22 --target=riscv32-unknown-elf -march=rv32im -mabi=ilp32 \
  -c "$program" -o "$work/far.o" &&
xmake run -P vendor/REIMU reimu --memory=256M --stack=1M \
  -f "$program,$runtime" -o "$work/far.out" -p "$work/far.profile" </dev/null &&
cmp rxcc/tests/ir/p03/println_42.out "$work/far.out" &&
test "$(grep '^Exit code:' "$work/far.profile")" = 'Exit code: 0'
```

核对输出 `42\n` 和 profile 唯一 `Exit code: 0`；`.zero` 总计 1052672 字节，超 1MiB，不能只检查文件文本长度。
