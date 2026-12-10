// 实现 let 绑定、return 以及普通和复合赋值的 lowering。
#include "ir/lowering.hpp"
#include "ast/ast.hpp"
#include "ir/builder.hpp"
#include <optional>
#include <variant>

namespace rx {
namespace {

// 把复合赋值运算符映射到对应的标量二元运算；普通 = 不在这里处理。
std::optional<BinaryOperator> compound_operator(AssignmentOperator operation) {
    switch (operation) {
    case AssignmentOperator::AddAssignment:
        return BinaryOperator::Add;
    case AssignmentOperator::SubtractAssignment:
        return BinaryOperator::Subtract;
    case AssignmentOperator::MultiplyAssignment:
        return BinaryOperator::Multiply;
    case AssignmentOperator::DivideAssignment:
        return BinaryOperator::Divide;
    case AssignmentOperator::RemainderAssignment:
        return BinaryOperator::Remainder;
    case AssignmentOperator::BitwiseAndAssignment:
        return BinaryOperator::BitwiseAnd;
    case AssignmentOperator::BitwiseXorAssignment:
        return BinaryOperator::BitwiseXor;
    case AssignmentOperator::BitwiseOrAssignment:
        return BinaryOperator::BitwiseOr;
    case AssignmentOperator::ShiftLeftAssignment:
        return BinaryOperator::ShiftLeft;
    case AssignmentOperator::ShiftRightAssignment:
        return BinaryOperator::ShiftRight;
    case AssignmentOperator::Assign:
        break;
    }
    return std::nullopt;
}

} // namespace

// 先求值初始化器，再登记新绑定；独立的聚合结果可以直接作为局部存储。
EmitResult
GenerationContext::emit_let(const LetStatement &statement) {
    // 先按旧绑定求值；只有显式标注才有固定目标转换。
    auto prepared = statement.type_annotation
        ? emit_prepared_value(*statement.initializer,
                              {&statement, UseKind::Initializer, 0})
        : emit_value(*statement.initializer);
    if (path_ended(prepared))
        return prepared;
    const auto binding = semantics.let_bindings.at(&statement);
    const auto &type = semantics.locals[binding.index].type;
    // 局部存储支持标量、引用链和按布局搬运的聚合值。
    if (!is_storable_value(type))
        throw UnsupportedLowering("局部绑定类型 " + type.toString());
    if (const auto *aggregate = std::get_if<AggregateValue>(&prepared)) {
        local_addresses_.emplace(binding, aggregate->address);
    } else {
        local_addresses_.emplace(binding, materialize_value(std::get<ir::Operand>(prepared)));
    }
    return UnitResult{};
}

// 函数尾部和显式 return 只在转换记录的位置上有别。
EmitResult
GenerationContext::emit_return(const ReturnExpression &expression) {
    return emit_return_value(expression.value.get(),
                             {&expression, UseKind::ReturnValue, 0});
}

// unit 只执行副作用；聚合写入调用者提供的地址，其他值直接返回。
EmitResult
GenerationContext::emit_return_value(const Expression *value, const UseSite &site) {
    if (!value) {
        builder.ret();
        return PathEnded{};
    }
    auto result = current_return_type_->is_unit()
        ? emit_discarded_expression(*value)
        : emit_prepared_value(*value, site);
    if (path_ended(result))
        return result;

    auto &function = builder.current_function();
    if (function.abi.result_storage)
        store_prepared_value(function.argument(0), result, *current_return_type_);
    if (const auto *operand = std::get_if<ir::Operand>(&result))
        builder.ret(*operand);
    else
        builder.ret();
    return PathEnded{};
}

// 生成普通或复合赋值。两种形式都先固定 RHS，再只求一次目标地址；
// 复合赋值在目标确定后才读取旧值，目标函数改变旧值时会读取改变后的内容。
EmitResult
GenerationContext::emit_assignment(const AssignmentExpression &expression) {
    // 普通赋值先完成目标类型转换；复合赋值只固定 RHS，不提前读取引用目标。
    const auto operation = compound_operator(expression.operation);
    auto right = operation ? emit_value(*expression.right)
                           : emit_prepared_value(*expression.right,
                                                 {&expression, UseKind::AssignmentValue, 0});
    if (path_ended(right))
        return right;

    auto target_result = emit_place(*expression.left);
    if (path_ended(target_result))
        return PathEnded{};
    const auto &target = std::get<Place>(target_result);
    if (!operation) {
        if (!is_storable_value(*target.type))
            throw UnsupportedLowering("赋值目标类型 " + target.type->toString());
        store_prepared_value(target.address, right, *target.type);
        return UnitResult{};
    }
    // 旧值必须在目标地址求值之后读取，不能复用检查阶段的任何缓存。
    const auto old_value = load_value(target.address, *target.type);
    // 直接标量 RHS 在求值时就已固定；共享引用此时才读取其目标。
    const auto &right_type = semantics.expressions.at(expression.right.get()).type;
    const auto right_scalar = read_scalar_operand(std::get<ir::Operand>(right), right_type);
    const auto result = emit_binary_operation(*operation, *target.type, old_value,
                                              right_scalar);
    store_value(result, target.address);
    return UnitResult{};
}

} // namespace rx
