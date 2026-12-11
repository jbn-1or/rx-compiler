# Codegen 分阶段测试设计

对应[长版实现计划](../../../documents/codegen/codegen实现计划.md) C0–C9。先读正在实现的那一步，不必一次跑完。各阶段的 `TESTPOINTS.md` 记录测试编号、输入、断言和最早验收时点；写完本步后，回跑前面的样例。

| 阶段 | 测试设计 | 主要风险 |
| --- | --- | --- |
| C0 | [手写汇编与运行时](c00/TESTPOINTS.md) | 两套工具、字节输出、模拟退出码 |
| C1 | [CLI 与双入口](c01/TESTPOINTS.md) | 把空汇编当成功、入口混淆、覆盖旧文件 |
| C2 | [常量与结果槽](c02/TESTPOINTS.md) | 高位常量、返回值不落槽 |
| C3 | [对象、地址与访存](c03/TESTPOINTS.md) | 把值槽当对象、宽度错误、错误别名 |
| C4 | [寄存器形参与直接返回](c04/TESTPOINTS.md) | 参数序号、保存跨调用的值 |
| C5 | [标量指令选择](c05/TESTPOINTS.md) | 有无符号、移位、`i1`/`i8` 位宽 |
| C6 | [基本块和远跳](c06/TESTPOINTS.md) | 跳错分支、循环错误、距离限制 |
| C7 | [递归、栈参数和大偏移](c07/TESTPOINTS.md) | 调用双方所用栈坐标、立即数截断 |
| C8 | [GEP 与聚合调用](c08/TESTPOINTS.md) | 元素步长、字段对齐、隐藏结果指针 |
| C9 | [接线、资源与正式验收](c09/TESTPOINTS.md) | Rust 冒充 C++、runner 假通过、超资源 |

## 层次与状态

- **U**：直接构造自有 IR 或调用后端辅助函数，定位到具体契约。手造模型测试最终应接入 CTest，不能替代源码执行。
- **A**：Clang 22 集成汇编器用 `-c` 检查程序与运行时的原样 `.s`，产出的 `.o` 不用于 REIMU。
- **E**：`rxcc --stage codegen` 产生新的 `.s` → A → REIMU 同一份文本 → 字节比对和 profile 中唯一的 `Exit code: 0`。固定 256 MiB 内存和 1 MiB 栈。
- **C**：CLI、接线、故障注入、资源检查；检查进程退出与模拟程序退出是两项不同的断言。

**种子就绪**只表示 `.rx`/输入/预期输出或手写 `.s` 已落盘；**待接入**表示对应的结构或运行断言还需随实现接入。清单中的 `metadata.requires` 表示最早完整运行这条种子的步骤，`codegen_status: planned` 表示尚未通过自有后端验收，不会让 runner 跳过用例。一个种子跑对不表示同一编号下所有变体都已测。手写汇编和 Clang 从 `.ll` 出码都不计入 E。

## 现在怎样运行

命令从仓库根目录执行。C0 的手写汇编以及 C6 的手写远跳样例不依赖自有后端，可直接按各页的命令验证。`config.mk` 仍默认用 Rust 生成 codegen/optimization 的汇编；测试本目录不要直接套用这个默认值。

可先验证已登记的 Rx 种子输入和预期输出。`scripts/test.py` 从 `codegen` 条目派生 `ir` 条目，以下命令走 **C++ 前端 → Clang → REIMU 的参考链**，还未测试自有 Codegen：

```sh
cmake -S rxcc -B rxcc/build
cmake --build rxcc/build -j2
RX_TEST_IR='./rxcc/build/rxcc --stage ir {source} -o {output}' \
RX_TEST_BUILD='cp rxcc/runtime/runtime.s {runtime}' \
RX_TEST_RUN='xmake run -P vendor/REIMU reimu --memory=256M --stack=1M -f {output},{runtime} -o {stdout} -p {profile}' \
  python3 scripts/test.py --tests-dir rxcc/tests/codegen --stage ir
```

## 实现某步后怎样运行

每个小步先按该页直接运行最小夹具，不能提前跑包含下一小步功能的整个目录。阶段完成后，将下方的 `FILTER=c02` 换成对应目录；多个已经完成的目录可用逗号连接。C0 的手写汇编不走清单。

```sh
FILTER=c02 \
RX_TEST_CODEGEN='./rxcc/build/rxcc --stage codegen {source} -o {output}' \
RX_TEST_BUILD='cp rxcc/runtime/runtime.s {runtime}' \
RX_TEST_RUN='xmake run -P vendor/REIMU reimu --memory=256M --stack=1M -f {output},{runtime} -o {stdout} -p {profile}' \
  python3 scripts/test.py --tests-dir rxcc/tests/codegen --stage codegen
```

这在 C9 强化 runner **之前**只算行为冒烟：现有 `codegen` 分支没有 Clang 汇编检查和模拟退出码检查。按长计划 §4.1 额外核对原样汇编、profile 和实际命令，再计算 E。诊断类测试必须检查退出原因、退出码和输出状态；崩溃、缺工具、超时和复用旧产物均不是通过。

除确定性测试外，不锁定完整汇编、物理寄存器的任意选择或标签拼写。优先断言执行结果和 ABI；结构检查只针对明确依赖的约束，例如栈对齐、参数位置、字节访存和禁止短跳截断。引用已有 IR 夹具时，期望输出共用，但验收证据必须来自本目录使用的命令。

## 已有验证

首轮用 Clang 22.1.8、REIMU 1.0.1 核对了 31 个源码种子的 33 组输入输出：派生的 `--stage ir` 全部通过（日志 `target/tests/run-mtfcf0kb/`）。C0 的手写打印和 C6 的手写远调用/远跳也均输出 `42\n`、退出 0；远目标在对象符号表中的地址超过 1 MiB。以上只证明种子预期和汇编验证手段成立；自有后端 E、尚未实现的 U 断言和 C9 的严格 runner 仍待接入。
