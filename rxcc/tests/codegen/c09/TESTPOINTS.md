# C9：接线、严格验收与切换

U=手造 IR/单元结构，A=Clang -c，E=自有 .s 在 REIMU 字节及退出码，C=CLI/接线/资源。所有未来后端及 runner 断言待接入；清单的 P11 种子仅供当前派生 IR 参考路径和未来自有后端分别执行。metadata 不会跳过测试；不以 Rust 默认 CODEGEN 或 Clang 从 IR 出码作为 E。

| 编号 | 子步 | 源/操作 | 预期/关键断言 | 层次/最早依赖 | 状态 |
| --- | --- | --- | --- | --- | --- |
| C9-01 | C9.1 | 计划中的显式 CODEGEN 覆盖及 NEEDS_RUNTIME=codegen，先 builtin-io | 保存 compile.command、原始 program.s、run profile；确认实际 rxcc codegen，输出字节匹配且模拟程序退出 0 | C/A/E；C9.1 | 待接入 |
| C9-02 | C9.2 | fake 编译器输出非法 .s 但退出 0 | 新鲜文件存在仍须 Clang -c 失败；不得运行旧文件或判通过 | C/A；C9.2 | 待接入 |
| C9-03 | C9.2 | fake RUN 写正确 stdout，profile 为非零机器退出 | 外层进程即使返回 0 也必须失败；缺失、重复、非零 Exit code 均失败 | C；C9.2 | 待接入 |
| C9-04 | C9.2 | fake RUN 不创建 stdout 或 profile；空预期输出 | 缺文件必失败，不能预创建 stdout；非空和空输出均逐字节比较，换行差异失败 | C；C9.2 | 待接入 |
| C9-05 | C9.2 | 有/无运行用例，程序及运行时原样汇编 | Clang -c 检查原始 program.s 与一次运行时；REIMU 接收相同原始文本，不使用 .o，不由 runner 修正程序集 | C/A；C9.2 | 待接入 |
| C9-06 | C9.2 | optimization fake profile | 同样检查 stdout 和机器退出；唯一 Total cycles 正确记录，缺失/重复/格式错误失败 | C；C9.2 | 待接入 |
| C9-07 | C9.3 | 固定 256MiB 内存、1MiB 栈：p11/loop_storage、recursive_frames，大帧+深递归 | 保留帧大小、输出、profile 和失败日志；资源不够时定位实际栈浪费，不调大资源、不筛选失败 | C/A/E；C9.3 | 种子，断言待接入 |
| C9-08 | C9.3 | p11/mixed_pipeline，短路、源 main、Box/Vec/clone/相等、大数组、远跳、多参数 | 完整 codegen 与 optimization 使用显式 C++ 覆盖，各组记录用例数和 I/O 数；每次新生成 .s，输出和退出正确 | C/A/E；C9.3 | 种子，断言待接入 |
| C9-09 | C9.3 | 切换默认配置并检查命令日志 | 默认 codegen/optimization 与无 STAGE 均复制 runtime；不依赖 Rust 参考或 BUILD_REFERENCE；显式参考不得重复链接运行时 | C；C9.3 | 待接入 |
| C9-10 | C9.3 | 无 LLVM API 环境的编译器和后端构建/运行 | 不依赖 LLVM API；Clang 等工具仅存在本地/CI 验证路径，不能塞进提交的 BUILD/CODEGEN/rxcc | C；C9.3 | 待接入 |
| C9-11 | C9.3 | 生成/校验失败及输出打开、写、关闭失败 | 生成或校验失败不打开目标；实际 I/O 失败退出 2 并诊断，不承诺原子替换 | C；C9.3 | 待接入 |
| C9-12 | C9.3 | 全套 cmake、ctest、semantic、ir、codegen、optimization、IR 官方回归 | 逐命令记录范围与结果；最后 IR 官方回归不计后端通过数；不新增官方 manifest | C/A/E；C9.3 | 待接入 |

显式覆盖和最终命令以 `documents/codegen/codegen实现计划.md` C9 为准。当前 `config.mk` 仍用 Rust 生成 codegen；当前 `scripts/test.py` 的 codegen 路径尚不具备本表全部严格检查，不能将其当前成功等同于 C9.2 验收。
