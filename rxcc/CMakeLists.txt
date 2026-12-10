# rxcc — Rx compiler (C++). Build:
#
#   cmake -S rxcc -B rxcc/build
#   cmake --build rxcc/build -j
#   ./rxcc/build/rxcc --dump-tree rxcc/examples/hello.rx
# LLVM 22 command-line tools are used only by the external IR tests.
# Building rxcc does not require LLVM headers or libraries.
#
# Generated parser sources and the matching ANTLR runtime are committed so normal
# builds work offline, without Java or the local dev/antlr toolchain.
cmake_minimum_required(VERSION 3.16)
project(rxcc LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../vendor/antlr4-runtime"
                 "${CMAKE_CURRENT_BINARY_DIR}/antlr4-runtime")

# --- Pre-generated parser from the official grammars -------------------------
# After editing grammar/*.g4, run scripts/gen_antlr.sh with ANTLR 4.13.2 and
# commit the updated gen/*.cpp and gen/*.h files alongside the grammar changes.
set(GEN_DIR    "${CMAKE_CURRENT_SOURCE_DIR}/gen")

set(GENERATED_SOURCES
  "${GEN_DIR}/RxLexer.cpp"
  "${GEN_DIR}/RxParser.cpp"
  "${GEN_DIR}/RxParserBaseVisitor.cpp"
  "${GEN_DIR}/RxParserVisitor.cpp")

# --- Frontend shared by the driver and semantic invariant tests ---------------
add_library(rxcc_frontend STATIC
  src/ast/ast.cpp
  src/ast/dump.cpp
  src/ast_builder.cpp
  # Semantic pipeline entry and crate-level declaration checks.
  src/sema/sema.cpp
  src/sema/type.cpp
  src/sema/declarations/collect.cpp
  src/sema/declarations/constants.cpp
  src/sema/declarations/resolve_type.cpp
  src/sema/declarations/validate.cpp
  # Recursive body driver, expression rules and shared conversions.
  src/sema/body/checker.cpp
  src/sema/body/values.cpp
  src/sema/body/operators.cpp
  src/sema/body/aggregate.cpp
  src/sema/body/control_flow.cpp
  src/sema/body/conversions.cpp
  # Ordinary/qualified calls and dot-method receiver adjustment.
  src/sema/body/calls/call.cpp
  src/sema/body/calls/builtins.cpp
  src/sema/body/calls/method.cpp
  ${GENERATED_SOURCES})

# ANTLR 运行时头按 SYSTEM 引入：第三方头不按本项目告警纪律维护，
# -Wall -Wextra 只约束本项目源码。
target_include_directories(rxcc_frontend PUBLIC "${GEN_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(rxcc_frontend PUBLIC rxcc_antlr_runtime Threads::Threads)

# 本项目源码按 -Wall -Wextra 纪律维护；ANTLR 生成代码不在此列，关掉告警。
target_compile_options(rxcc_frontend PRIVATE -Wall -Wextra)
# 生成的解析器在 Release 下使用 -O1，减少评测环境的冷构建时间。
set_source_files_properties(${GENERATED_SOURCES} PROPERTIES
  COMPILE_OPTIONS "-w;$<$<CONFIG:Release>:-O1>")

# 自有 LLVM IR 子集、构建/检查/文本输出；不链接 LLVM 开发库。
add_library(rxcc_ir STATIC
  src/ir/model.cpp src/ir/builder.cpp src/ir/check.cpp src/ir/printer.cpp
  src/ir/artifact.cpp src/ir/lowering.cpp src/ir/generator.cpp
  src/ir/layout.cpp
  src/ir/lowering/value.cpp src/ir/lowering/operators.cpp
  src/ir/lowering/aggregate.cpp
  src/ir/lowering/reference.cpp src/ir/lowering/statements.cpp
  src/ir/lowering/control_flow.cpp src/ir/lowering/call.cpp src/ir/lowering/containers.cpp
  src/ir/lowering/clone.cpp src/ir/lowering/equality.cpp
  src/ir/lowering/helpers.cpp)
target_include_directories(rxcc_ir PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(rxcc_ir PRIVATE -Wall -Wextra)

add_executable(rxcc src/main.cpp)
target_link_libraries(rxcc PRIVATE rxcc_frontend rxcc_ir)
target_compile_options(rxcc PRIVATE -Wall -Wextra)

include(CTest)
if(BUILD_TESTING)
  add_executable(semantic_invariants tests/semantic_invariants.cpp)
  target_link_libraries(semantic_invariants PRIVATE rxcc_frontend)
  target_compile_options(semantic_invariants PRIVATE -Wall -Wextra)
  add_test(NAME semantic_invariants COMMAND semantic_invariants)
  # 共享字段类型的回归样例应在线性规模内完成。
  set_tests_properties(semantic_invariants PROPERTIES TIMEOUT 60)

  add_executable(ir_model_smoke tests/ir/model_test.cpp)
  target_link_libraries(ir_model_smoke PRIVATE rxcc_ir)
  target_compile_options(ir_model_smoke PRIVATE -Wall -Wextra)
  add_test(NAME ir_model_invariants COMMAND ir_model_smoke --test)
  add_test(NAME ir_model_smoke COMMAND ir_model_smoke)

  add_executable(ir_entry_test tests/ir/entry_test.cpp)
  target_link_libraries(ir_entry_test PRIVATE rxcc_frontend rxcc_ir)
  target_compile_options(ir_entry_test PRIVATE -Wall -Wextra)
  add_test(NAME ir_entry_test COMMAND ir_entry_test)
  add_test(NAME ir_vec_capacity_boundary COMMAND ir_entry_test --test-vec-capacity)

  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME ir_cli_smoke
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ir.py"
      --compiler "$<TARGET_FILE:rxcc>" --ir-test "$<TARGET_FILE:ir_entry_test>"
      --model-test "$<TARGET_FILE:ir_model_smoke>")
  set_tests_properties(ir_cli_smoke PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.." TIMEOUT 180)
endif()
