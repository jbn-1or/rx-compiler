// 将已通过语义检查的程序编排为 IR 模块：检查支持范围、登记函数签名、
// 逐函数调用 lowering，并生成机器入口 main。lowering 把已查好的源代码含义写成 IR 指令。
// ABI 约定参数和结果怎么传：例如按值传数组时，传的是独立数组存储的地址。
// 函数体入口由 lowering.cpp 编排，表达式、引用、语句和调用按职责在 lowering/ 实现。
// 这里只构建模块；IRArtifact::verified_text 先校验模块，再通过 printer 输出 LLVM 文本。
#include "ir/generator.hpp"
#include "ir/builder.hpp"
#include "ir/lowering.hpp"
#include "ir/lowering/value.hpp"
#include "sema/result.hpp"
#include <ostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace rx {
namespace {

// 把一个源参数或 self 追加到 ABI；按值聚合传 ptr 快照，其余参数直接传值。
void append_parameter(ir::FunctionABI &abi, const FunctionSymbol &function,
                      const SemanticType &type) {
    if (!is_storable_value(type))
        throw UnsupportedLowering("函数 " + function.name + " 的参数类型 " + type.toString());
    abi.parameters.push_back(is_aggregate_value(type) ? ir::Type::Ptr : lower_value_type(type));
}

// 把源函数签名降级成共享 ABI：按值聚合参数用 ptr 快照，聚合返回用隐藏首参数。
ir::FunctionABI make_function_abi(const FunctionSymbol &function) {
    ir::FunctionABI abi;
    if (function.return_type.is_unit()) {
        abi.result = ir::Type::Void;
    } else if (!is_storable_value(function.return_type)) {
        throw UnsupportedLowering("函数 " + function.name + " 的返回类型 " +
                                  function.return_type.toString());
    } else if (is_aggregate_value(function.return_type)) {
        abi.result_storage = ir::storage_type_of(function.return_type);
        abi.parameters.push_back(ir::Type::Ptr);
    } else {
        abi.result = lower_value_type(function.return_type);
    }
    // 接收者先于普通形参；聚合返回的隐藏指针仍在最前面。
    if (function.receiver)
        append_parameter(abi, function, function.receiver->type);
    for (const auto &parameter : function.parameters)
        append_parameter(abi, function, parameter.type);
    return abi;
}

} // namespace

// 根据源函数的编号生成内部名称，避免与机器入口 main 或运行时函数同名。
std::string source_function_name(FunctionId id) {
    return "__rx_fn_" + std::to_string(id.index);
}

// 生成源函数和机器入口 main；遇到不支持的代码或内部构建错误时返回空值。
std::optional<IRArtifact> generate_ir(const SemanticResult &semantics,
                                      std::ostream &diagnostics) {
    try {
        IRArtifact artifact;
        auto &module = artifact.module();
        ir::IRBuilder builder(module);
        // functions[源 FunctionId.index] 保存对应的 IRFunctionId，不混用两种 ID。
        std::vector<ir::IRFunctionId> functions;
        // 字段类型只记录 StructId，不查询布局，因此可引用稍后添加的结构体。
        for (const auto &structure : semantics.structs) {
            std::vector<ir::StorageType> fields;
            fields.reserve(structure->fields.size());
            for (const auto &field : structure->fields)
                fields.push_back(ir::storage_type_of(
                    structure->field_types.at(field.name)));
            module.add_named_type("__rx_struct_" + std::to_string(structure->id.index),
                                  std::move(fields));
        }
        // 先登记所有函数的 ABI，使前向调用可以直接按 FunctionId 解析。
        functions.reserve(semantics.functions.size());
        for (const auto &source : semantics.functions)
            functions.push_back(module.add_function(
                source_function_name(source->id), make_function_abi(*source), ir::Linkage::Internal));
        // 按源码顺序生成所有函数体，包括未被调用的函数。
        GenerationContext context(semantics, functions, module, builder);
        for (const auto &source : semantics.functions)
            context.emit_function_body(*source, functions[source->id.index]);
        // 源 main 返回 unit，对应内部 void 函数；机器入口按 C 调用约定调用它后返回 0。
        const auto entry = module.add_function("main", {ir::Type::I32, {}},
                                               ir::Linkage::External);
        builder.set_insert_point(module.function(entry).add_block());
        builder.call(functions[semantics.main_function->index]);
        builder.ret(ir::Operand::constant(ir::Type::I32, 0));
        // clone 和相等辅助函数在源函数体之后统一补全，确保内部函数都有定义。
        context.emit_pending_helpers();
        // 完整模块仍可被调用方修改；在输出边界统一做结构和布局校验。
        return artifact;
    } catch (const UnsupportedLowering &error) {
        diagnostics << "IR 生成尚未支持：" << error.what() << '\n';
    } catch (const std::logic_error &error) {
        // IR 构建失败属于编译器内部错误，不是源程序没有通过类型检查。
        diagnostics << "IR 内部错误：" << error.what() << '\n';
    }
    return std::nullopt;
}

} // namespace rx
