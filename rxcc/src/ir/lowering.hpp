// 声明函数体 lowering 共用的结果、place 和生成上下文；成员实现按职责分在 lowering/。
// lowering.cpp 保留分派和函数体入口，crate 级编排仍由 generator.cpp 负责。
#pragma once

#include "ir/lowering/value.hpp"
#include "ir/model.hpp"
#include "sema/result.hpp"
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace rx {

struct FunctionSymbol;
struct IfExpression;
struct ArrayExpression;
struct StructExpression;
struct FieldExpression;
struct IndexExpression;
struct StructSymbol;
struct LoopExpression;
struct WhileExpression;
struct BreakExpression;
struct ContinueExpression;
struct MethodCallExpression;

namespace ir {
class IRBuilder;
class Module;
} // namespace ir

// 已经求得的独立聚合值，内容保存在 address 指向的存储中。
// 这块存储可以是当前函数分配的槽，也可以是调用者提供的结果位置。
struct AggregateValue {
    ir::Operand address; // 聚合值存储地址，IR 类型必须为 ptr。
};
// UnitResult 表示正常完成但没有数据值，例如 ()；外层还可以继续。
struct UnitResult {};
// 当前路径不再正常继续，例如 return、break、continue 或无出口循环；
// 外层不能沿该路径再生成指令。
struct PathEnded {};
// 每种结果都表示生成成功；无法生成时由 generate_ir 统一报告错误。
using EmitResult =
    std::variant<ir::Operand, AggregateValue, UnitResult, PathEnded>;

// slot（槽）是一块用来存值的存储；Place 则记录某个位置的地址和源类型，
// 它可以指向变量、字段或数组元素，不一定是单独分配的槽。
// 引用变量自身的 slot 保存指针；读取 slot 与读取目标内容是两次不同的 load。
struct Place {
    ir::Operand address; // 位置地址，IR 类型必须为 ptr。
    const SemanticType *type; // 位置中保存的源类型，决定后续如何读取。
};
// place 求值结果；路径已经结束时不再产生地址。
using PlaceResult = std::variant<Place, PathEnded>;

// 语义检查已通过，但生成器不支持该操作；与 IR 构建错误分开报告。
class UnsupportedLowering : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// 判断一次生成结果是否已经结束当前路径。
bool path_ended(const EmitResult &result);
// 判断一次 place 生成是否已经结束当前路径。
bool path_ended(const PlaceResult &result);

// 保存 lowering 环境；局部地址表按函数维护，词法作用域已由 sema 解析。
class GenerationContext {
public:
    // 保存这次生成使用的引用，不拥有任何对象。
    GenerationContext(const SemanticResult &semantics,
                      const std::vector<ir::IRFunctionId> &functions,
                      ir::Module &module, ir::IRBuilder &builder);

    // 生成一个完整函数体：参数写入各自 slot，再按语句和尾表达式生成并正常返回。
    void emit_function_body(const FunctionSymbol &function, ir::IRFunctionId id);
    // 生成所有已登记但还没有函数体的辅助函数，供生成器在函数体之后调用。
    void emit_pending_helpers();

private:
    enum class ResultUse { Value, Discard }; // 调用方是否消费表达式的数据结果。

    // 无标签跳转只会进入最近的循环，使用栈顶循环帧。
    struct LoopFrame {
        ir::BlockId continue_target; // while 回到条件块，loop 回到循环体块。
        std::optional<ir::BlockId> break_target; // 退出块；loop 在首次 break 时创建。
        std::optional<Place> result; // 仅在调用方需要 break 的值时保存结果位置。
    };

    // 辅助函数的不同操作；同一具体类型可以分别需要 clone 和相等实现。
    enum class HelperKind {
        Clone,    // void clone_T(ptr destination, ptr source)
        Equality, // i1 eq_T(ptr left, ptr right)
    };

    // 一个按“操作种类 + 完整具体类型”登记的辅助函数。
    // 先登记身份和签名；函数体按登记顺序生成一次。
    struct Helper {
        HelperKind kind = HelperKind::Clone; // 这个辅助函数执行哪种操作。
        ir::IRFunctionId function; // 分配好的 IR 函数身份。
        SemanticType type; // 该辅助函数处理的完整具体类型。
    };

    // lowering.cpp：表达式和语句分派。
    // 生成一条 let 或表达式语句。
    EmitResult emit_statement(const Statement &statement);
    // 按顺序生成块内语句，路径结束后不再生成后续语句。
    EmitResult emit_statements(const BlockExpression &block);
    // 统一分派；destination 只能是尚未交给源程序的聚合结果地址。
    // 例如 let b = if ... 可用预先准备的结果位置，不能使用已有赋值左侧的位置。
    EmitResult emit_expression(const Expression &expression, ResultUse use = ResultUse::Value,
                               std::optional<ir::Operand> destination = std::nullopt);
    // 按语义类型求值，保留副作用与控制流，但丢弃正常结果。
    EmitResult emit_discarded_expression(const Expression &expression);

    // lowering/aggregate.cpp：聚合构造、值快照和存储搬运。
    // 查找字段在声明列表中的序号；sema 已保证字段存在。
    std::size_t field_declaration_index(const StructSymbol &structure,
                                        const std::string &name) const;
    // 按源码顺序构造结构体或数组；使用提供的结果位置，或分配新位置。
    EmitResult emit_struct(const StructExpression &expression,
                           std::optional<ir::Operand> destination);
    EmitResult emit_array(const ArrayExpression &expression,
                          std::optional<ir::Operand> destination);
    // 按 sema 的记录准备值；提供私有目标时直接写入该位置。
    EmitResult emit_prepared_value(const Expression &expression, const UseSite &site,
                                   const std::optional<Place> &destination = std::nullopt);
    // 把已准备好的标量或聚合值写入目标存储。
    void store_prepared_value(const ir::Operand &destination,
                              const EmitResult &prepared,
                              const SemanticType &type);
    // 按布局浅搬运聚合，允许重叠；Vec 只搬运头。
    void copy_aggregate(const ir::Operand &destination, const ir::Operand &source,
                        const SemanticType &type);
    // 搬运已知非空的连续字节，允许源和目标重叠。
    void move_bytes(const ir::Operand &destination, const ir::Operand &source,
                    ir::Operand size);
    // 源位置可能被后续表达式修改，私有结果槽则已经是独立的值。
    enum class StorageOrigin { SourcePlace, PrivateSlot };
    EmitResult read_stored_value(
        const ir::Operand &address, const SemanticType &type,
        StorageOrigin origin, std::optional<ir::Operand> destination = std::nullopt);
    // 取得数组元素地址，或按声明序号取得结构体字段地址。
    ir::Operand member_address(const ir::Operand &address,
                               const SemanticType &type, ir::Operand index);
    // 将同一个已求好的值通过循环写入每个数组元素。
    void fill_array(const ir::Operand &address, const SemanticType &type,
                    const EmitResult &value);

    // lowering/control_flow.cpp：if 的分块、跳转和正常边汇合。
    // 根据使用方式创建或复用 if/loop 的私有结果位置。
    std::optional<Place> make_control_result(const ExpressionResult &record, ResultUse use,
                                             std::optional<ir::Operand> destination,
                                             const char *kind);
    // 需要数据结果时创建或复用结果位置，供正常分支写入并在汇合块读回。
    EmitResult emit_if(const IfExpression &expression, ResultUse use,
                       std::optional<ir::Operand> destination);
    // 生成 && / ||：先求左操作数，只有需要时再求右操作数。
    EmitResult emit_logical(const BinaryExpression &expression, ResultUse use);
    // 生成 while：cond 每轮重新求值，body 正常结束回到 cond，false 边进入 exit。
    EmitResult emit_while(const WhileExpression &expression);
    // 生成 loop：body 正常结束跳回自身；有结果时 break 写结果位置，exit 读回。
    EmitResult emit_loop(const LoopExpression &expression, ResultUse use,
                         std::optional<ir::Operand> destination);
    // 生成 break/continue，使用栈顶循环帧中的目标块。
    EmitResult emit_break(const BreakExpression &expression);
    EmitResult emit_continue();

    // lowering/value.cpp：基础值、存储表示和固定临时 slot。
    // 复用私有目标，否则按存储类型和布局分配入口 slot。
    ir::Operand allocate_storage_slot(const ir::StorageType &storage_type,
                                     std::optional<ir::Operand> destination = std::nullopt);
    // 按标量的 RV32 存储类型和对齐要求分配入口 slot。
    ir::Operand allocate_slot(ir::Type value_type);
    // 计算常量路径，不读取局部变量。
    ir::Operand emit_constant(const PathExpression &path);
    // 从存储单元读回普通值；bool 读取 i8 后再截断成 i1，引用读取 ptr，整数读取 i32。
    ir::Operand load_value(const ir::Operand &address,
                           const SemanticType &type);
    ir::Operand load_value(const ir::Operand &address, ir::Type value_type);
    // 把普通值写入它的存储单元；bool 先扩展成 i8，引用写 ptr，整数写 i32。
    void store_value(const ir::Operand &value, const ir::Operand &address);
    // 把值物化到入口分配的临时 slot；初始化 store 留在当前求值位置。
    ir::Operand materialize_value(ir::Operand value);

    // lowering/reference.cpp：地址投影、借用、解引用和使用位置转换。
    // 计算位置表达式的地址；引用本身不在这里读取目标内容。
    PlaceResult emit_place(const Expression &expression);
    // 求值字段/索引的基表达式，沿引用取得底层聚合的原位置或临时存储。
    PlaceResult emit_base_place(const Expression &expression);
    // 沿已确认的引用自动解引用后，用 GEP 投影字段或数组元素。
    PlaceResult emit_field_place(const FieldExpression &expression);
    PlaceResult emit_index_place(const IndexExpression &expression);
    // 借用已有位置，或为值表达式准备一次临时存储。
    PlaceResult emit_borrowed_place(const Expression &expression);
    // 生成 & / &mut，返回借用位置的地址。
    EmitResult emit_borrow(const UnaryExpression &expression);
    // 按语义记录读取指定层数的指针。
    ir::Operand emit_coercion_at(const UseSite &site, ir::Operand value);

    // lowering/operators.cpp：操作数读取时机和标量运算。
    // 先求值左操作数，再求值右操作数，最后按源类型选择二元指令。
    EmitResult emit_binary(const BinaryExpression &expression, ResultUse use);
    // 生成一元取负或按位取反；共享引用操作数在求值后读取目标。
    EmitResult emit_unary(const UnaryExpression &expression);
    // 生成 as 转换：整数换源类型，bool 到整数先零扩展。
    EmitResult emit_cast(const CastExpression &expression);
    // 只接收已求好的标量操作数，按源类型选择 add/sdiv/udiv/icmp/移位等指令。
    ir::Operand emit_binary_operation(BinaryOperator operation,
                                      const SemanticType &operand_type,
                                      ir::Operand left, ir::Operand right);
    // 完成标量操作数：直接标量已可用；沿语义阶段允许的引用层逐层读取目标。
    ir::Operand read_scalar_operand(ir::Operand value,
                                    const SemanticType &type);

    // lowering/statements.cpp：绑定、写入和返回。
    // 先生成初始化器，再登记新绑定的存储地址。
    EmitResult emit_let(const LetStatement &statement);
    // 显式 return 与函数尾返回共用发射逻辑；site 标识各自的语义转换记录。
    EmitResult emit_return_value(const Expression *value, const UseSite &site);
    // 生成普通或复合赋值：RHS 优先，目标地址只求一次，最后写入。
    EmitResult emit_assignment(const AssignmentExpression &expression);

    // lowering/call.cpp：普通调用、点方法调用与 builtin 调用。
    // 按 ReceiverAdjustment 把接收者准备成声明的接收者值或地址。
    EmitResult emit_receiver(const Expression &receiver, const ResolvedMethod &method);
    // 接收者（若有）已准备好；按源码下标求其余实参，再按语义目标分派。
    EmitResult evaluate_arguments_and_call(
        const Expression &call, const CallTarget &target,
        const std::vector<std::shared_ptr<Expression>> &arguments,
        std::vector<EmitResult> prepared, std::optional<ir::Operand> destination);
    // 把已经按调用顺序求好的实参传给目标函数，并按 ABI 处理聚合结果。
    EmitResult emit_target_call(ir::IRFunctionId target,
                                const std::vector<EmitResult> &arguments,
                                std::optional<ir::Operand> destination);

    // lowering/containers.cpp：Box/Vec 的分配、寻址和操作。
    // Box::<T>::new：申请 T 的存储并把已求好的值复制/移动到新分配。
    EmitResult emit_box_new(const SemanticType &box_type, const EmitResult &value);
    // Vec::<T>::new：生成 {null, 0, 0} 头，不申请零字节缓冲区。
    EmitResult emit_vec_new();
    enum class VecField { Data, Length, Capacity };
    ir::Operand vec_field_address(ir::Operand header, VecField field);
    ir::Operand vec_element_address(ir::Operand data, const SemanticType &element,
                                    ir::Operand index);
    // Vec 的 len/is_empty：从真实头的长度字段读取，header 必须指向 {ptr,i32,i32}。
    EmitResult emit_vec_query(BuiltinCallKind kind, ir::Operand header);
    // Vec::push：按当前头决定是否增长，搬运活动元素后写入新元素并更新 len。
    EmitResult emit_vec_push(const SemanticType &vec_type, ir::Operand header,
                             const EmitResult &element);
    // 满容量时增长缓冲区并浅搬运活动元素，完成后停在增长路径的末尾。
    void grow_vec_buffer(const SemanticType &element_type, ir::Operand header,
                         ir::Operand length, ir::Operand next_length);
    // Vec::remove：先保存被移除值，再把后缀左移一位并更新 len。
    EmitResult emit_vec_remove(const SemanticType &vec_type, ir::Operand header,
                               ir::Operand index);

    // lowering/clone.cpp：按具体类型执行深克隆并登记辅助函数。
    // 从保存 T 的 source 地址克隆，返回 T 的计算值或独立聚合存储。
    EmitResult emit_clone(const SemanticType &type, ir::Operand source);
    // 在 destination 中生成 T 的深克隆；复合类型内部按成员继续分派。
    void emit_clone_into(const ir::Operand &destination,
                         const ir::Operand &source,
                         const SemanticType &type);
    // 克隆一个字段或元素：复合类型调用自己的辅助函数，标量/引用直接复制。
    void emit_clone_member(const ir::Operand &destination,
                           const ir::Operand &source,
                           const SemanticType &type);

    // lowering/equality.cpp：按内容比较两个同源类型操作数。
    // 比较 left/right 地址中的 T，返回 i1；复合类型内部按字段/元素分派。
    ir::Operand compare_stored_values(const ir::Operand &left,
                                   const ir::Operand &right,
                                   const SemanticType &type);
    // 比较一个嵌套字段或元素；复合类型调用自己的辅助函数，标量直接比较。
    ir::Operand emit_equality_member(const ir::Operand &left,
                                      const ir::Operand &right,
                                      const SemanticType &type);
    // 比较一对成员，将结果与槽中已经累计的相等结果合并。
    void accumulate_equality(const ir::Operand &result_slot,
                             const ir::Operand &left, const ir::Operand &right,
                             const SemanticType &type);

    // 调用 __rx_alloc，首次使用时声明外部 C ABI，后续复用。
    ir::Operand allocate_heap_storage(ir::Operand size, ir::Operand alignment);
    // 保存生成计数循环后半部分所需的位置和下标。
    struct RuntimeLoop {
        ir::Operand index; // 循环体使用的当前下标。
        ir::Operand index_slot; // 保存下轮下标的存储位置。
        ir::BlockId condition_block; // 每轮检查下标是否小于元素数量的块。
        ir::BlockId exit_block; // 循环结束后的插入位置。
    };
    // 生成从 0 到 count（不含）的循环入口，并把插入点移到循环体。
    RuntimeLoop begin_runtime_loop(ir::Operand count);
    // 在调用方生成循环体后，递增下标、跳回条件块，再切换到出口。
    void end_runtime_loop(const RuntimeLoop &loop);

    const SemanticResult &semantics; // 语义分析结果，提供表达式、路径和调用的记录。
    const std::vector<ir::IRFunctionId> &functions; // 源 FunctionId 下标到已登记 IRFunctionId 的映射。
    ir::Module &module; // 正在构建的 IR 模块。
    ir::LayoutService layout_service; // 提供存储对齐和元素步长，复用结构体布局。
    ir::IRBuilder &builder; // 向当前基本块添加指令的构建器。
    std::map<LocalId, ir::Operand> local_addresses_; // 当前函数各局部绑定的存储地址。
    // 当前正在生成的循环帧，栈顶是最内层循环。
    std::vector<LoopFrame> loop_frames_;
    // 查找或首次登记某个操作/具体类型的辅助函数；返回可立即调用的身份。
    ir::IRFunctionId request_helper(HelperKind kind, const SemanticType &type);
    // 按请求顺序保存全部辅助函数；函数体在主函数体之后统一生成。
    std::vector<Helper> helpers_;
    const SemanticType *current_return_type_ = nullptr; // 当前函数的源返回类型。
};

} // namespace rx
