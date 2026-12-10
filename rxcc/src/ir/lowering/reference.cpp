// 实现位置地址计算、借用、解引用以及按语义记录执行引用转换的 lowering。
#include "ir/lowering.hpp"
#include "ast/ast.hpp"
#include "ir/builder.hpp"

namespace rx {

// 计算位置表达式的地址：局部路径直接给出 slot 地址，
// 显式解引用先读出引用保存的指针，再把该指针当作目标位置。
PlaceResult
GenerationContext::emit_place(const Expression &expression) {
    if (const auto *path = dynamic_cast<const PathExpression *>(&expression)) {
        const auto &target = semantics.paths.at(path);
        // sema 只会把局部变量路径标记为 place，直接取 LocalId。
        const auto local_id = std::get<LocalId>(target);
        // 路径变量的地址就是它的 slot；引用变量的 slot 中保存的是目标指针。
        return PlaceResult{Place{
            local_addresses_.at(local_id), &semantics.locals[local_id.index].type}};
    }
    if (const auto *field = dynamic_cast<const FieldExpression *>(&expression))
        return emit_field_place(*field);
    if (const auto *index = dynamic_cast<const IndexExpression *>(&expression))
        return emit_index_place(*index);
    if (const auto *unary =
            dynamic_cast<const UnaryExpression *>(&expression)) {
        // sema 只会把显式解引用标记为 place，不再重复检查操作符。
        // 求值被解引用的引用本身；每个显式 * 只解一层。
        auto reference = emit_value(*unary->operand);
        if (path_ended(reference))
            return PathEnded{};
        const auto &type = semantics.expressions.at(unary->operand.get()).type;
        // 引用和 Box 的计算值都是指向目标的指针，一次 * 只投影一层。
        return Place{std::get<ir::Operand>(reference), type.inner.get()};
    }
    throw UnsupportedLowering("此 place 表达式");
}

// 引用/Box 基址先求值为指针，再沿剩余引用和 Box 层读取；
// 聚合 place 不得先复制。Box 的存储也是指针，自动解引用读取同一层指针。
PlaceResult
GenerationContext::emit_base_place(const Expression &expression) {
    const auto &base = semantics.expressions.at(&expression);
    const bool indirect = is_reference(base.type) ||
                          base.type.kind == SemanticType::Kind::Box;
    if (!indirect)
        return emit_borrowed_place(expression);

    auto value = emit_value(expression);
    if (path_ended(value))
        return PathEnded{};
    Place target{std::get<ir::Operand>(value), base.type.inner.get()};
    while (is_reference(*target.type) ||
           target.type->kind == SemanticType::Kind::Box) {
        target = Place{load_value(target.address, ir::Type::Ptr),
                       target.type->inner.get()};
    }
    return target;
}

// 在底层结构体位置上按声明序号投影字段。
PlaceResult
GenerationContext::emit_field_place(const FieldExpression &expression) {
    auto base = emit_base_place(*expression.base);
    if (path_ended(base))
        return base;
    const auto &base_place = std::get<Place>(base);
    const StructSymbol &structure = *base_place.type->struct_symbol;
    const auto &field_type = structure.field_types.at(expression.field);
    const auto field_index = field_declaration_index(structure, expression.field);
    const auto address = member_address(base_place.address, *base_place.type,
        ir::Operand::constant(ir::Type::I32, static_cast<uint32_t>(field_index)));
    return PlaceResult{Place{address, &field_type}};
}

// 先求基表达式再求一次下标；数组元素地址由显式数组存储类型的 GEP 得到。
PlaceResult
GenerationContext::emit_index_place(const IndexExpression &expression) {
    // 先固定容器位置，再求一次下标；只有两者都完成后才投影元素地址。
    auto base = emit_base_place(*expression.base);
    if (path_ended(base))
        return base;
    const auto &base_place = std::get<Place>(base);
    auto index = emit_value(*expression.index);
    if (path_ended(index))
        return PathEnded{};
    const auto index_operand = std::get<ir::Operand>(index);
    if (base_place.type->kind == SemanticType::Kind::Vec) {
        // Vec 头保存缓冲区指针；元素地址必须由该指针加下标得到，
        // 不能把头本身的地址当作元素缓冲区。
        const auto data_address = vec_field_address(base_place.address, VecField::Data);
        const auto data = builder.load(ir::Type::Ptr, data_address);
        const auto address = vec_element_address(data, *base_place.type->inner, index_operand);
        return PlaceResult{Place{address, base_place.type->inner.get()}};
    }
    // sema 已确认索引基址是 Vec 或数组。
    const auto address = member_address(base_place.address, *base_place.type, index_operand);
    return PlaceResult{Place{address, base_place.type->inner.get()}};
}

// 借用原位置以保留别名；聚合值已有独立存储，只有标量值需要临时槽。
PlaceResult
GenerationContext::emit_borrowed_place(const Expression &expression) {
    const auto &record = semantics.expressions.at(&expression);
    if (record.place.is_place)
        return emit_place(expression);
    auto value = emit_value(expression);
    if (path_ended(value))
        return PathEnded{};
    if (const auto *aggregate = std::get_if<AggregateValue>(&value))
        return Place{aggregate->address, &record.type};
    if (record.type.is_unit())
        throw UnsupportedLowering("为 unit 创建临时存储");
    return Place{materialize_value(std::get<ir::Operand>(value)), &record.type};
}

// 生成 & 或 &mut：两者的计算值都是目标位置的地址。
EmitResult
GenerationContext::emit_borrow(const UnaryExpression &expression) {
    auto place = emit_borrowed_place(*expression.operand);
    if (path_ended(place))
        return PathEnded{};
    return std::get<Place>(place).address;
}

// 每个引用/Box 调整步骤都只读取一层指针，不读取最终目标的值。
ir::Operand
GenerationContext::emit_coercion_at(const UseSite &site, ir::Operand value) {
    const auto pointer_load_count = semantics.pointer_load_counts.at(site);
    for (std::size_t step = 0; step < pointer_load_count; ++step)
        value = load_value(value, ir::Type::Ptr);
    return value;
}

} // namespace rx
