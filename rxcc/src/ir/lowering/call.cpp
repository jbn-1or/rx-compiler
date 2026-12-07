// 按语义记录生成普通、点方法和内置调用，保持接收者与实参的求值顺序。
#include "ir/lowering.hpp"
#include "ast/ast.hpp"
#include "ir/builder.hpp"
#include <cstddef>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace rx {

// 把已按调用顺序求好的实参传给目标函数。
// 聚合返回先分配调用者 slot 并作为隐藏首参数；标量/引用结果直接使用返回值。
EmitResult
GenerationContext::emit_target_call(ir::IRFunctionId target,
                                    const std::vector<EmitResult> &prepared) {
    const auto &abi = module.function(target).abi;
    // 结果 slot 只是内部传递地址，不改变按值语义。
    std::optional<ir::Operand> result_slot;
    std::vector<ir::Operand> arguments;
    arguments.reserve(abi.parameters.size());
    if (abi.result_storage) {
        result_slot = allocate_storage_slot(*abi.result_storage);
        arguments.push_back(*result_slot);
    }
    // 聚合实参传独立存储地址；标量和引用直接传计算值。
    for (auto &argument : prepared) {
        if (const auto *aggregate = std::get_if<AggregateValue>(&argument))
            arguments.push_back(aggregate->address);
        else
            arguments.push_back(std::get<ir::Operand>(argument));
    }
    const auto value = builder.call(target, std::move(arguments));
    // 聚合结果已在调用者 slot 中；标量/引用结果使用直接返回值。
    if (result_slot)
        return AggregateValue{*result_slot};
    // 标量调用产生 SSA 值；unit 调用只有副作用。
    if (value)
        return EmitResult{*value};
    return EmitResult{UnitResult{}};
}

// 按语义记录生成用户函数或 I/O 调用，并返回值、unit 或已结束的路径。
EmitResult
GenerationContext::emit_call(const CallExpression &call) {
    // 普通调用和限定调用都只读取语义阶段保存的目标，不按源码拼写重新解析。
    return evaluate_arguments_and_call(call, semantics.ordinary_calls.at(&call),
                                       call.arguments, {});
}

// 点调用在 prepared 中带入接收者，但转换记录仍以普通实参的源码下标为准。
EmitResult GenerationContext::evaluate_arguments_and_call(
    const Expression &call, const CallTarget &target,
    const std::vector<std::shared_ptr<Expression>> &arguments,
    std::vector<EmitResult> prepared) {
    // 每个实参从左到右立即求值并固定快照；求值顺序与普通调用一致。
    prepared.reserve(prepared.size() + arguments.size());
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        auto argument = emit_prepared_value(*arguments[index],
                                            {&call, UseKind::Argument, index});
        if (path_ended(argument))
            return argument;
        prepared.push_back(std::move(argument));
    }

    if (const auto *function_id = std::get_if<FunctionId>(&target))
        return emit_target_call(functions[function_id->index], prepared);
    if (const auto *builtin = std::get_if<BuiltinIO>(&target)) {
        // builtin 使用语义阶段保存的签名，再映射到受控运行时符号。
        const char *name = nullptr;
        switch (*builtin) {
        case BuiltinIO::GetI32: name = "get_i32"; break;
        case BuiltinIO::PrintI32: name = "print_i32"; break;
        case BuiltinIO::PrintlnI32: name = "println_i32"; break;
        }
        ir::IRFunctionId ir_target;
        if (const auto *existing = module.find_function(name)) {
            ir_target = existing->id;
        } else {
            const auto &signature = semantics.builtin_signatures.at(*builtin);
            ir_target = module.add_function(name,
                {signature.return_type.is_unit() ? ir::Type::Void : ir::Type::I32,
                  std::vector<ir::Type>(signature.parameters.size(), ir::Type::I32)},
                ir::Linkage::External);
        }
        return emit_target_call(ir_target, prepared);
    }
    const auto &builtin = std::get<BuiltinCall>(target);
    switch (builtin.kind) {
    case BuiltinCallKind::Clone:
        return emit_clone(builtin.owner, std::get<ir::Operand>(prepared[0]));
    case BuiltinCallKind::BoxNew:
        return emit_box_new(builtin.owner, prepared[0]);
    case BuiltinCallKind::VecNew:
        return emit_vec_new();
    case BuiltinCallKind::ArrayLen:
        return ir::Operand::constant(ir::Type::I32, builtin.owner.length);
    case BuiltinCallKind::VecLen:
    case BuiltinCallKind::VecIsEmpty:
        return emit_vec_query(builtin.kind, std::get<ir::Operand>(prepared[0]));
    case BuiltinCallKind::VecPush:
        return emit_vec_push(builtin.owner, std::get<ir::Operand>(prepared[0]),
                             prepared[1]);
    case BuiltinCallKind::VecRemove:
        return emit_vec_remove(builtin.owner, std::get<ir::Operand>(prepared[0]),
                               std::get<ir::Operand>(prepared[1]));
    }
    throw UnsupportedLowering("此内置方法或容器构造器");
}

// 按已选 ReceiverAdjustment 准备接收者：
// 不需要借用/解引用时直接取值；需要地址时保持已有 place，值只物化一次；
// 需要解引用时先求出第一层目标指针，再逐层读取剩余引用或 Box 保存的指针。
EmitResult
GenerationContext::emit_receiver(const Expression &receiver,
                                 const ResolvedMethod &method) {
    using Borrow = ReceiverAdjustment::Borrow;
    const auto &record = semantics.expressions.at(&receiver);
    const auto borrow = method.receiver.borrow;

    // 零次解引用且不自动借用：接收者本身就是要传的值，
    // emit_value 会按 place 快照或引用读取的规则固定它。
    if (method.receiver.dereferences == 0 && borrow == Borrow::None)
        return emit_value(receiver);

    // 自动借用需要地址；已有 place 保持原地址，值表达式只物化一次。
    if (method.receiver.dereferences == 0) {
        auto place = emit_borrowed_place(receiver);
        if (path_ended(place))
            return PathEnded{};
        return std::get<Place>(place).address;
    }

    // 引用/Box 的值就是第一层目标指针，位置和值表达式都只求值一次。
    auto value = emit_value(receiver);
    if (path_ended(value))
        return value;
    Place current{std::get<ir::Operand>(value), record.type.inner.get()};
    // 第一层已由求值得到；剩余每层只读取一次该层保存的指针。
    for (std::size_t step = 1; step < method.receiver.dereferences; ++step) {
        current = Place{load_value(current.address, ir::Type::Ptr),
                        current.type->inner.get()};
    }
    // 候选是引用时传该层保存的指针；候选是按值类型时固定一份快照。
    if (borrow == Borrow::None)
        return read_stored_value(current.address, *current.type,
                                 StorageOrigin::SourcePlace);
    // 共享/可变借用传目标位置的地址，不在实参求值前读取方法体需要的内容。
    return EmitResult{current.address};
}

// 点方法调用：目标已由 sema 选定，生成阶段不再筛选候选。
EmitResult
GenerationContext::emit_method_call(const MethodCallExpression &call) {
    const auto &resolved = semantics.method_calls.at(&call);
    // 接收者先求值一次并固定，再从左到右求普通实参，最后发出调用。
    auto receiver = emit_receiver(*call.receiver, resolved);
    if (path_ended(receiver))
        return receiver;
    return evaluate_arguments_and_call(call, resolved.target, call.arguments, {receiver});
}

} // namespace rx
