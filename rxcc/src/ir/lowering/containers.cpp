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
    ir::IRFunctionId allocator;
    if (const auto *existing = module.find_function("__rx_alloc")) {
        allocator = existing->id;
    } else {
        allocator = module.add_function(
            "__rx_alloc",
            {ir::Type::Ptr, {ir::Type::I32, ir::Type::I32}},
            ir::Linkage::External);
    }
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

// Vec::push 按当前头决定是否增长；增长只搬运活动元素，不做深克隆。
EmitResult GenerationContext::emit_vec_push(const SemanticType &vec_type,
                                           ir::Operand header, const EmitResult &element) {
    const auto &element_type = *vec_type.inner;
    const auto zero = ir::Operand::constant(ir::Type::I32, 0);
    const auto one = ir::Operand::constant(ir::Type::I32, 1);
    const auto two = ir::Operand::constant(ir::Type::I32, 2);
    const auto data_field = vec_field_address(header, VecField::Data);
    const auto length_field = vec_field_address(header, VecField::Length);
    const auto capacity_field = vec_field_address(header, VecField::Capacity);
    // 进入 push 后先读取此刻的头；实参在此之前已经求值完成。
    const auto length = builder.load(ir::Type::I32, length_field, 4);
    const auto capacity = builder.load(ir::Type::I32, capacity_field, 4);
    const auto next_length = builder.binary(ir::BinaryOp::Add, length, one);
    const auto is_full = builder.compare(ir::Comparison::Equal, length, capacity);

    const auto insertion = builder.insert_point();
    auto &function = module.function(insertion->function);
    const auto grow_block = function.add_block();
    const auto after_block = function.add_block();
    builder.conditional_branch(is_full, grow_block, after_block);

    // 增长路径：选择新容量，申请存储，搬运已有活动元素，再更新头。
    builder.set_insert_point(grow_block);
    const auto element_layout = layout_service.layout(ir::storage_type_of(element_type));
    // 零大小元素仍可生成 IR；用 1 作除数只为计算容量上限，不改变实际元素大小。
    const auto element_stride = std::max(element_layout.size, uint32_t{1});
    const auto max_capacity = std::numeric_limits<uint32_t>::max() / element_stride;
    const auto has_capacity = builder.compare(ir::Comparison::NotEqual, capacity, zero);
    const auto doubled_size_fits = builder.compare(
        ir::Comparison::UnsignedLessThanOrEqual, capacity,
        ir::Operand::constant(ir::Type::I32, max_capacity / 2));
    const auto can_double = builder.binary(ir::BinaryOp::And, has_capacity, doubled_size_fits);
    // 默认只增加一个元素；已有缓冲区且翻倍不溢出时才覆盖默认值。
    const auto capacity_slot = allocate_slot(ir::Type::I32);
    builder.store(next_length, capacity_slot, 4);
    const auto double_block = function.add_block();
    const auto allocate_block = function.add_block();
    builder.conditional_branch(can_double, double_block, allocate_block);
    builder.set_insert_point(double_block);
    const auto doubled = builder.binary(ir::BinaryOp::Multiply, capacity, two);
    builder.store(doubled, capacity_slot, 4);
    builder.branch(allocate_block);

    builder.set_insert_point(allocate_block);
    const auto new_capacity = load_value(capacity_slot, ir::Type::I32);

    const auto bytes = builder.binary(
        ir::BinaryOp::Multiply, new_capacity,
        ir::Operand::constant(ir::Type::I32, element_layout.size));
    const auto new_data = allocate_heap_storage(
        bytes, ir::Operand::constant(ir::Type::I32, element_layout.alignment));
    const auto old_data = builder.load(ir::Type::Ptr, data_field, 4);
    const auto copy_loop = begin_runtime_loop(length);
    const auto source = vec_element_address(old_data, element_type, copy_loop.index);
    const auto destination = vec_element_address(new_data, element_type, copy_loop.index);
    copy_value(destination, source, element_type);
    end_runtime_loop(copy_loop);
    builder.store(new_data, data_field, 4);
    builder.store(new_capacity, capacity_field, 4);
    builder.branch(after_block);

    // 增长时头已更新；向当前缓冲区写入新元素后再增加长度。
    builder.set_insert_point(after_block);
    const auto data = builder.load(ir::Type::Ptr, data_field, 4);
    const auto element_address = vec_element_address(data, element_type, length);
    store_prepared_value(element_address, element, element_type);
    builder.store(next_length, length_field, 4);
    return UnitResult{};
}

// 先固定被移除的值，再从前往后搬运后缀，避免覆盖尚未读取的元素。
EmitResult GenerationContext::emit_vec_remove(const SemanticType &vec_type,
                                             ir::Operand header, ir::Operand index) {
    const auto &element_type = *vec_type.inner;
    const auto one = ir::Operand::constant(ir::Type::I32, 1);
    const auto data_field = vec_field_address(header, VecField::Data);
    const auto length_field = vec_field_address(header, VecField::Length);
    const auto data = builder.load(ir::Type::Ptr, data_field, 4);
    const auto length = builder.load(ir::Type::I32, length_field, 4);
    const auto removed_address = vec_element_address(data, element_type, index);
    auto removed = read_stored_value(removed_address, element_type, StorageOrigin::SourcePlace);

    const auto next_length = builder.binary(ir::BinaryOp::Subtract, length, one);
    const auto suffix_start = builder.binary(ir::BinaryOp::Add, index, one);
    const auto suffix_count = builder.binary(ir::BinaryOp::Subtract, next_length, index);
    const auto shift_loop = begin_runtime_loop(suffix_count);
    const auto source_index = builder.binary(ir::BinaryOp::Add, suffix_start, shift_loop.index);
    const auto destination_index = builder.binary(ir::BinaryOp::Add, index, shift_loop.index);
    const auto source = vec_element_address(data, element_type, source_index);
    const auto destination = vec_element_address(data, element_type, destination_index);
    copy_value(destination, source, element_type);
    end_runtime_loop(shift_loop);

    builder.store(next_length, length_field, 4);
    return removed;
}

// 空 Vec 只初始化头部，不分配零字节缓冲区。
EmitResult GenerationContext::emit_vec_new() {
    const auto address = allocate_storage_slot(ir::StorageType::vec());
    const auto zero = ir::Operand::constant(ir::Type::I32, 0);
    const auto data_address = vec_field_address(address, VecField::Data);
    builder.store(ir::Operand::constant(ir::Type::Ptr, 0), data_address, 4);
    const auto length_address = vec_field_address(address, VecField::Length);
    builder.store(zero, length_address, 4);
    const auto capacity_address = vec_field_address(address, VecField::Capacity);
    builder.store(zero, capacity_address, 4);
    return AggregateValue{address};
}

// len 读取长度，is_empty 判断长度是否为零。
EmitResult GenerationContext::emit_vec_query(BuiltinCallKind kind, ir::Operand header) {
    const auto length_address = vec_field_address(header, VecField::Length);
    const auto length = builder.load(ir::Type::I32, length_address, 4);
    if (kind == BuiltinCallKind::VecLen)
        return length;
    const auto zero = ir::Operand::constant(ir::Type::I32, 0);
    return builder.compare(ir::Comparison::Equal, length, zero);
}

} // namespace rx
