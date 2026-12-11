# C0：验证目标工具链与运行时

先跑已知正确的汇编。此时不需要 `--stage codegen`；这些结果都**不计入 E**。

| 编号/步骤 | 输入或操作 | 必须断言 | 层次/依赖 | 状态 |
| --- | --- | --- | --- | --- |
| C0-01 / C0 | [hello.s](hello.s) 及仓库 `runtime.s`，各用 Clang 22 集成汇编 | 参数为 `riscv32-unknown-elf`/`rv32im`/`ilp32`；两份 `.s` 均汇编成功；执行时不用 `.o` | A；Clang 22 | 夹具就绪，手工命令 |
| C0-02 / C0 | 执行原样 `hello.s` 和一份 `runtime.s`，stdin 为空 | 只打印 `42\n`；profile 的退出码行恰为 `Exit code: 0`；使用 256 MiB/1 MiB | A/C；C0-01 与 REIMU | 夹具就绪，手工命令 |
| C0-03 / C0 | 故障对照：在临时样例把 `li a0, 0` 换成 `li a0, 7`；另将预期临时改成无换行的 `42` | 前者虽然 stdout 相同也不通过，后者字节比较不通过；记录哪个断言失败 | C；C0-02 | 变体待接入；自动化见 C9 |

```sh
work=$(mktemp -d)
runtime="$PWD/rxcc/runtime/runtime.s"
program="$PWD/rxcc/tests/codegen/c00/hello.s"
clang-22 --target=riscv32-unknown-elf -march=rv32im -mabi=ilp32 \
  -c "$runtime" -o "$work/runtime.o" &&
clang-22 --target=riscv32-unknown-elf -march=rv32im -mabi=ilp32 \
  -c "$program" -o "$work/hello.o" &&
xmake run -P vendor/REIMU reimu --memory=256M --stack=1M \
  -f "$program,$runtime" -o "$work/hello.out" -p "$work/hello.profile" </dev/null &&
cmp rxcc/tests/ir/p03/println_42.out "$work/hello.out" &&
test "$(grep '^Exit code:' "$work/hello.profile")" = 'Exit code: 0'
```

`work` 留着复查。缺工具、汇编报错、退出码/profile 不对或字节不一致，先处理这一项，不用调编译器源码。
