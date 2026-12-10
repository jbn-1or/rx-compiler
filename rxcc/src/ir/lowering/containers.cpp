// 生成 Box 和 Vec 的分配、寻址和操作；调用方已按源码顺序求好实参。
#include "ir/lowering.hpp"
#include "ir/builder.hpp"
#include <algorithm>
#include <limits>
#include <utility>

namespace rx {

// 为 Box 的内容分配存储，并写入已经求好的值。
EmitResult GenerationContext::emit_box_new(const SemanticType &box_type,
                                          const EmitResult &value) {
    const auto &value_type = *box_type.inner;
    const auto layout = layout_service.layout(ir::storage_type_of(value_type));
    const auto allocated = allocate_heap_storage(
        ir::Operand::constant(ir::Type::I32, layout.size),
        ir::Operand::constant(ir::Type::I32, layout.alignment));
    store_prepared_value(allocated, value, value_type);
    return allocated;
}

// 首次使用时声明分配器，后续复用同一运行时符号。
ir::Operand GenerationContext::allocate_heap_storage(ir::Operand size, ir::Operand alignment) {
    const auto allocator = module.get_or_declare_external_function(
        "__rx_alloc", {ir::Type::Ptr, {ir::Type::I32, ir::Type::I32}});
    return builder.call(allocator, {std::move(size), std::move(alignment)}).value();
}

// 只计算 Vec 头的字段地址，不读取字段。
ir::Operand GenerationContext::vec_field_address(ir::Operand header, VecField field) {
    return builder.get_element_ptr(ir::StorageType::vec(), header,
        ir::Operand::constant(ir::Type::I32, static_cast<uint32_t>(field)));
}

// 零长度数组只描述缓冲区的元素步长，实际活动长度来自 Vec 头。
ir::Operand GenerationContext::vec_element_address(ir::Operand data,
    const SemanticType &element, ir::Operand index) {
    return builder.get_element_ptr(ir::StorageType::array_of(ir::storage_type_of(element), 0),
        data, index);
}

// 满容量时申请新缓冲区，浅搬运活动元素并更新头部的指针和容量。
void GenerationContext::grow_vec_buffer(const SemanticType &element_type, ir::Operand header,
                                        ir::Operand length, ir::Operand next_length) {
    const auto zero = ir::Operand::constant(ir::Type::I32, 0);
    const auto two = ir::Operand::constant(ir::Type::I32, 2);
    const auto data_field = vec_field_address(header, VecField::Data);
    const auto capacity_field = vec_field_address(header, VecField::Capacity);
    auto &function = builder.current_function();
    const auto element_layout = layout_service.layout(ir::storage_type_of(element_type));
    // 零大小元素仍可生成 IR；用 1 作除数只为计算容量上限，不改变实际元素大小。
    const auto element_stride = std::max(element_layout.size, uint32_t{1});
    const auto max_capacity = std::numeric_limits<uint32_t>::max() / element_stride;
    // 调用方只在长度等于容量时进入增长块。
    const auto has_capacity = builder.compare(ir::Comparison::NotEqual, length, zero);
    const auto doubled_size_fits = builder.compare(
        ir::Comparison::UnsignedLessThanOrEqual, length,
        ir::Operand::constant(ir::Type::I32, max_capacity / 2));
    const auto can_double = builder.binary(ir::BinaryOp::And, has_capacity, doubled_size_fits);
    // 默认只增加一个元素；已有缓冲区且翻倍不溢出时才覆盖默认值。
    const auto capacity_slot = allocate_slot(ir::Type::I32);
    builder.store(next_length, capacity_slot);
    const auto double_block = function.add_block();
    const auto allocate_block = function.add_block();
    builder.conditional_branch(can_double, double_block, allocate_block);
    builder.set_insert_point(double_block);
    const auto doubled = builder.binary(ir::BinaryOp::Multiply, length, two);
    builder.store(doubled, capacity_slot);
    builder.branch(allocate_block);

    builder.set_insert_point(allocate_block);
    const auto new_capacity = load_value(capacity_slot, ir::Type::I32);

    const auto bytes = builder.binary(
        ir::BinaryOp::Multiply, new_capacity,
        ir::Operand::constant(ir::Type::I32, element_layout.size));
    const auto new_data = allocate_heap_storage(
        bytes, ir::Operand::constant(ir::Type::I32, element_layout.alignment));
    const auto old_data = builder.load(ir::Type::Ptr, data_field);
    // 空缓冲区可能是 null；零大小元素也无需访问任何地址。
    if (element_layout.size != 0) {
        const auto copy_block = function.add_block();
        const auto copied_block = function.add_block();
        const auto has_elements = builder.compare(ir::Comparison::NotEqual, length, zero);
        builder.conditional_branch(has_elements, copy_block, copied_block);
        builder.set_insert_point(copy_block);
        const auto copy_bytes = builder.binary(
            ir::BinaryOp::Multiply, length,
            ir::Operand::constant(ir::Type::I32, element_layout.size));
        move_bytes(new_data, old_data, copy_bytes);
        builder.branch(copied_block);
        builder.set_insert_point(copied_block);
    }
    builder.store(new_data, data_field);
    builder.store(new_capacity, capacity_field);
}

// Vec::push 按当前头决定是否增长；增长只搬运活动元素，不做深克隆。
EmitResult GenerationContext::emit_vec_push(const SemanticType &vec_type,
                                           ir::Operand header, const EmitResult &element) {
    const auto &element_type = *vec_type.inner;
    const auto one = ir::Operand::constant(ir::Type::I32, 1);
    const auto length_field = vec_field_address(header, VecField::Length);
    const auto capacity_field = vec_field_address(header, VecField::Capacity);
    // 进入 push 后先读取此刻的头；实参在此之前已经求值完成。
    const auto length = builder.load(ir::Type::I32, length_field);
    const auto capacity = builder.load(ir::Type::I32, capacity_field);
    const auto next_length = builder.binary(ir::BinaryOp::Add, length, one);
    const auto is_full = builder.compare(ir::Comparison::Equal, length, capacity);

    auto &function = builder.current_function();
    const auto grow_block = function.add_block();
    const auto after_block = function.add_block();
    builder.conditional_branch(is_full, grow_block, after_block);

    builder.set_insert_point(grow_block);
    grow_vec_buffer(element_type, header, length, next_length);
    builder.branch(after_block);

    // 增长时头已更新；向当前缓冲区写入新元素后再增加长度。
    builder.set_insert_point(after_block);
    const auto data_field = vec_field_address(header, VecField::Data);
    const auto data = builder.load(ir::Type::Ptr, data_field);
    const auto element_address = vec_element_address(data, element_type, length);
    store_prepared_value(element_address, element, element_type);
    builder.store(next_length, length_field);
    return UnitResult{};
}

// 先固定被移除的值，再一次浅搬运可能重叠的后缀。
EmitResult GenerationContext::emit_vec_remove(const SemanticType &vec_type,
                                             ir::Operand header, ir::Operand index) {
    const auto &element_type = *vec_type.inner;
    const auto one = ir::Operand::constant(ir::Type::I32, 1);
    const auto data_field = vec_field_address(header, VecField::Data);
    const auto length_field = vec_field_address(header, VecField::Length);
    const auto data = builder.load(ir::Type::Ptr, data_field);
    const auto length = builder.load(ir::Type::I32, length_field);
    const auto removed_address = vec_element_address(data, element_type, index);
    auto removed = read_stored_value(removed_address, element_type, StorageOrigin::SourcePlace);

    const auto next_length = builder.binary(ir::BinaryOp::Subtract, length, one);
    const auto suffix_count = builder.binary(ir::BinaryOp::Subtract, next_length, index);
    const auto element_layout = layout_service.layout(ir::storage_type_of(element_type));
    if (element_layout.size != 0) {
        auto &function = builder.current_function();
        const auto shift_block = function.add_block();
        const auto done_block = function.add_block();
        const auto has_suffix = builder.compare(
            ir::Comparison::NotEqual, suffix_count, ir::Operand::constant(ir::Type::I32, 0));
        builder.conditional_branch(has_suffix, shift_block, done_block);
        // 空后缀不计算尾后源地址，也不调用 memmove。
        builder.set_insert_point(shift_block);
        const auto suffix_start = builder.binary(ir::BinaryOp::Add, index, one);
        const auto source = vec_element_address(data, element_type, suffix_start);
        const auto bytes = builder.binary(
            ir::BinaryOp::Multiply, suffix_count,
            ir::Operand::constant(ir::Type::I32, element_layout.size));
        move_bytes(removed_address, source, bytes);
        builder.branch(done_block);
        builder.set_insert_point(done_block);
    }

    builder.store(next_length, length_field);
    return removed;
}

// 空 Vec 只初始化头部，不分配零字节缓冲区。
EmitResult GenerationContext::emit_vec_new() {
    const auto address = allocate_storage_slot(ir::StorageType::vec());
    const auto zero = ir::Operand::constant(ir::Type::I32, 0);
    const auto data_address = vec_field_address(address, VecField::Data);
    builder.store(ir::Operand::constant(ir::Type::Ptr, 0), data_address);
    const auto length_address = vec_field_address(address, VecField::Length);
    builder.store(zero, length_address);
    const auto capacity_address = vec_field_address(address, VecField::Capacity);
    builder.store(zero, capacity_address);
    return AggregateValue{address};
}

// len 读取长度，is_empty 判断长度是否为零。
EmitResult GenerationContext::emit_vec_query(BuiltinCallKind kind, ir::Operand header) {
    const auto length_address = vec_field_address(header, VecField::Length);
    const auto length = builder.load(ir::Type::I32, length_address);
    if (kind == BuiltinCallKind::VecLen)
        return length;
    const auto zero = ir::Operand::constant(ir::Type::I32, 0);
    return builder.compare(ir::Comparison::Equal, length, zero);
}

} // namespace rx
