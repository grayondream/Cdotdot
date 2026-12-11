# CDD 1.0 — 求值语义与静态分析规范

> 对应 TODO：**SEM-13 ~ SEM-18**、**FUN-07/10/13/14**、**GEN-06**
> 状态：`[impl]` 以 `src/sema/SemanticAnalyzer.cpp`、`src/ast/Symbol.cpp`、`src/ast/*.cpp` 为准；`[plan]` 为目标。
> 总原则：UB 清单对齐 C 标准（SEM-13）；**不引入**所有权/生命周期模型（NG-04）。
> 旁注（2026-12 迁移）：`string`/`string_view` 已移到 `std.string` 库，是普通手动管理类型；
> 赋值/传参是浅拷贝，深拷贝用 `clone()`，释放用 `destroy()`。编译器不再有 string 自动深拷贝/
> 自动清理或一般所有权模型；视图悬垂仍是用户责任。

## 1. 求值顺序与序列点（SEM-15）`[plan]`

- 现状 `[impl]`：codegen 按语法顺序**从左到右**求值；二元运算先左后右；函数实参从左到右。这是确定的*实现*行为，但尚未作为规范冻结。
- 目标 `[plan]`：与 C 标准一致（表达式/函数实参求值顺序为**未指定**，不得依赖）；同一标量对象的多次无序列修改为 UB。
- 序列点/UB 清单由 SEM-13 冻结，并由 ASan/UBSan 用例验证（TST-06/ACC-07）。

## 2. `defer` 语义（SEM-18 / FUN-10）`[impl]`（已冻结）

支持两种形式：

```c
defer expr;          // 表达式形式
defer { stmt; ... }  // 块形式
```

### 2.1 注册与作用域

1. `defer` 在执行到该语句时**注册**；分支未执行、switch case 未命中时不会注册。
   （实现用每个 defer 一个运行时布尔标志；条件注册不会误执行。）
2. defer 作用域是**词法块级**：每个 `{ ... }` 是一个 defer 作用域；`switch` 的整个
   case 体共享一个 switch 级 defer 作用域；函数体本身也是一个块。不是 Go 的函数级 defer。
3. 同一作用域内按**后进先出（LIFO）**执行；内层作用域先于外层作用域退出。
4. 延迟块内部可以再写 `defer`；内层 defer 在延迟块自己的作用域退出时执行，然后才继续
   执行外层更早注册的 defer。

### 2.2 求值时机（late evaluation）

表达式形式和块形式都在**作用域退出时**求值/执行，而不是在注册时保存参数：

```c
int32 x = 1;
defer add(x);
x = 2;                  // 退出时 add(2)，不是 add(1)
```

这与 Go 的“实参在 defer 时立即求值”不同，语义上更接近 Zig 的作用域 defer。注册点只决定
“是否执行”，不冻结值；块内的局部变量在块执行时创建，执行完销毁。

### 2.3 控制流交互

- `return`：先求值返回表达式，再执行所有待定 defer（内层到外层），最后 `ret`。返回表达式
  的值不会因 defer 对变量的修改而改变。
- `break` / `continue`：执行到对应循环/switch 边界为止的待定 defer，再跳转；外层作用域的
  defer 不执行。
- `switch`：case 组共享 switch 级作用域；fallthrough 不会在进入下一个 case 前提前执行上一个
  case 的 defer；`break`、正常结束、未命中 case 都通过同一切换清理路径，未注册的 defer 由
  运行时标志跳过。
- lambda：lambda 拥有独立的 defer 作用域栈；lambda 内 `return`/defer 不会触发外层函数的
  defer。
- `defer` 块内的 `return` 会在清理过程中重入清理链，sema 直接拒绝：
  `return is not allowed inside a defer block`。lambda 内的 `return` 属于 lambda，不受限制。
- **块级作用域不允许函数定义**。parser 仍按声明语法接受，sema 给出
  `block-scope function definitions are not supported; use a lambda or a file-scope function`；
  块内函数原型（包括 SG-02 的 `extern` 原型）保留；函数定义拒绝。需要局部可调用体时使用 lambda。
- 从 `defer` 块内 `break`/`continue` 到块外同样会重入清理链，sema 拒绝：
  `break cannot leave a defer block` / `continue cannot leave a defer block`。
  允许的只有 defer 块内自己声明的目标：循环的 `break`/`continue`、switch 的 `break`，以及
  `compile_time.repeat` 的 `break`/`continue`。switch 不提供 `continue` 目标；`continue` 穿过
  switch 仍会逃出 defer，因此被拒绝。
- switch case 组中声明的局部变量，在 switch 清理执行 deferred action 时仍按其声明作用域解析；
  实现会在函数/lambda codegen 结束前保留已退出的声明 Scope（不销毁 symbol 表），清理时临时进入该 Scope；
  该函数/lambda 结束后再释放这些 Scope。
- 没有花括号的 `for (... ) defer expr;` / `if (...) defer expr;` 的 defer 属于**外层块**，不是
  每次迭代/分支各一个作用域；该语句只注册一个 action（布尔标志），因此在外层块退出时执行一次。
  需要逐轮清理时请写 `for (...) { defer ...; }`。
- `compile_only` 函数不能使用 defer（无运行时执行环境）。

### 2.4 诊断与限制

- `defer expr;` 必须带分号；`defer { ... }` 块后不要求分号。
- 表达式形式接受任意表达式，结果丢弃；块形式可包含声明、循环、条件等普通语句。
- 块内的声明只在延迟块执行时存在，不泄漏到外层。

## 2.5 `if` 初始化语句与 range-for（SG-21）`[impl]`

- **if-init**：`if (init; condition) then [else ...]`。`init` 可为声明语句或表达式语句；它引入一个独立作用域，覆盖 `condition`、`then` 与 `else`，离开整个 `if` 后失效。`auto` 按普通局部变量规则从初始化器推断。`if (int32 x = f())`（无分号的条件声明）仍不在支持范围。
- **range-for**：`for (T x : range) body` / `for (T& x : range) body`。当前支持定长数组与 `T[]` Slice；库 `string`/`string_view` 用 `v.chars()` 或库循环。`auto` / `auto&` 由元素类型推断。`range` 表达式只求值一次，循环长度在进入循环时固定。
- **迭代变量**：按值绑定时每个元素复制到循环变量；`T&` 绑定元素地址，可写穿。迭代变量作用域仅覆盖循环体，离开循环后失效。
- **控制流**：`break` 退出循环，`continue` 进入下一次迭代；循环体内注册的 `defer` 按既有作用域规则执行。库 `string` 无自动清理，循环体内按需显式 `destroy()`/`clone()`。
- **限制**：暂不引入通用 `begin/end` 迭代器协议；`Vec` 等库容器需要先显式转成数组/Slice 视图，或等待后续容器扩展。

## 3. 重载解析（SEM-16 / FUN-07/13）`[impl → 待规范]`

`OverloadSet::resolve`（`src/ast/Symbol.cpp`）：

1. 逐个候选：参数个数在 `[minArgs, paramCount]` 区间内（`minArgs = paramCount - defaultArgCount`，可变参数允许实参 ≥ minArgs）。
2. 逐位计算 `conversionRank`（只对**已提供**的实参；任一位 `< 0` 则该候选不可行）。
3. 累加 rank 取得分；可变参数候选额外 `+1`（非变参优先）。
4. 取最低分候选；并列时**偏好少用默认参数的候选**（`defaultArgCount` 更小）；仍并列 → **歧义**，报错（返回 `nullptr`）。

> 默认参数（FUN-09）：`T name = const-expr` 仅尾随参数；默认值须编译期常量；调用点缺位时由 sema 折叠并暂存，codegen 补参。方法（含 `this`）同样区间判定。

**目标**：将以下规则写清并测试（SEM-16）：
- 精确匹配 > 提升 > 转换的偏序；
- 模板实例候选参与（GEN-06）；
- 运算符重载与 `to_string` 的同一套解析（FUN-08/FUN-14）；
- 歧义诊断包含候选列表。

## 4. 运算符重载（SEM-17 / FUN-08）`[impl]`

- 可重载集合（声明侧与调用侧**已收敛一致**）：`+ - * / % == != < > <= >= && || & | ^ << >> ~ ! ++ -- [] ()`。
- 仅对 struct/union/class（及 Optional/Result）类型的操作数触发查找；自由函数形式为主
  （`T operator+(T a, T b)`），内建路径在无匹配时照旧诊断。
- 一元：`operator- / operator+ / operator~ / operator!` 单参；前缀 `operator++ / --` 单参，
  后缀 `operator++ / --` 追加 `int32` 哑参（对齐 C++ 约定）——调用点 `v++` 只提交哑参 `0`，
  返回旧值语义由实现者负责。
- `operator[]`：`T operator[](T obj, Idx i)`（下标类型由声明决定）。
- `operator()`：`T operator()(T obj, Args...)`；调用点 `obj(args)` 走窄 operator 路径
  （不承诺默认参数折叠 / 显式模板实参）。
- **类内/类外形式**：二元与一元运算符支持自由函数、类内方法（调用点传 `this`）；
  类外定义 `T C::operator+(...)` 也已接入签名绑定。`operator[]` 可声明为 `T&`
  返回（语言已支持通用 `T&`），因此 `v[i] = x` 可直接写穿；值返回的
  `operator[]` 仍然不是左值，赋值会报 `expression is not assignable`。
- **`&&` / `||` 重载后不做短路**（两个实参都求值，对齐 C++）；内建 `&&`/`||` 保持短路。
- 参数类型/返回类型不做额外约束；mangle 使用原始操作数类型（既有约定；隐式转换的调用点
  不在本轮泛化）。

## 5. 扩展点：`to_string` / `to_hash` / `equals`（FUN-14 / STD-09/26）`[impl → 待规范]`

- 现状 `[impl]`：`to_string` 支持成员方法与自由函数两条路径，通过 `OverloadSet` 解析（见 `SemanticAnalyzer.cpp:665`）。
- 目标 `[plan]`：冻结精确签名（如 `str to_string(T)` / `u64 to_hash(T)` / `bool equals(T,T)`）、查找顺序与命名空间规则；供容器与格式化统一使用（STD-07/09/26）。

## 5.5 类型别名（PAR-24）`[impl]`

- 唯一形式：`using Name = type-id;`。
- `type-id` 支持基础类型与限定符、指针 `T*`、切片 `T[]`、optional `T?`、固定数组 `T[N]`（可多维，维度须整数字面量）、抽象函数指针 `Ret (*)(params)`、模板实例，以及内联/命名 struct/union/enum 定义。
- 别名在顶层、namespace、块内、class/struct/union 成员体均可用。块内别名是词法作用域：声明点至块尾，可遮蔽外层，块尾失效；嵌套块独立。成员别名在类内可用裸名，类外经 `C::T` 访问；class 内受 `public/private/protected` 控制，struct/union 恒 public；不继承到派生类。
- `using N = struct Node;` 隐式前向声明 `Node`；同名定义与占位合并，早先绑定的别名/指针在定义后看到字段。`*p` 对任意层指针别名透明。
- `using E = enum { A, B };` 的枚举量在别名所在作用域可见。
- `[[deprecated]]` 折叠到别名，使用点告警；`[[repr(C)]]` 等非别名目标注解报错。
- `typedef` 与 `type` 已移除：出现即报硬错误并提示改用 `using`，无兼容模式。内部 `TypeKind::Typedef` 仍是别名的实现表示。

## 6. 静态检查清单（SEM-01 ~ SEM-14）

| 编号 | 检查 | 状态 |
|---|---|---|
| SEM-01/02 | 变量/指针未初始化 | `[impl]` W3001 definite-assignment（见下） |
| SEM-03 | `[[nonnull]]` 空指针 | `[plan]` |
| SEM-04 | `public/private/protected` 访问控制 | `[impl]` class 默认 private / struct 默认 public；private 仅定义类内；**protected 定义类与派生类内可访问**（INH-06，2026-10-19 放宽），类外 E2009 |
| SEM-05 | 表达式/赋值/调用/返回/字段类型检查 | `[impl]` 基础版 |
| SEM-06 | 泛型实例化检查 | `[plan]` |
| SEM-07 | `compile_time` 条件与死代码 | `[plan]` |
| SEM-08 | 格式字符串类型检查 | `[plan]` |
| SEM-09 | 数组/Slice 边界检查 | 策略见 DEC-06 |
| SEM-10 | 整数溢出检查 | 策略见 DEC-07 |
| SEM-11 | 未使用变量/不可达/弃用/枚举穷尽 | `[impl]` W3002/W3003（见 6.2）；W3004 弃用与枚举穷尽 `[plan]` |
| SEM-12 | 位域语义检查 | `[plan]` |
| SEM-13 | UB 清单（对齐 C） | `[plan]` 基准文档 |
| SEM-14 | 诊断：错误码/位置/修复建议 | `[impl]` 基础版（INF-03/13） |

### 6.1 确定赋值分析（SEM-01/02）`[impl]`

对每个函数体做保守的 definite-assignment 数据流分析，产出 `W3001`（经 `getWarnings()`，永不导致编译失败，除非 `-Werror`）：

- 参数、全局、带初始化器的局部变量视为已赋值；裸声明视为未赋值。
- 直接赋值 / 复合赋值 / `++`/`--` / 取址（假定可能被写）标记为已赋值。
- `if/else` 在汇合点取两条路径已赋值集合的**交集**；无 `else` 时以入口集合为 else 路径。
- `while`/`for` 循环体可能执行零次，出口取入口集合；`do-while` 体至少执行一次。
- `switch` 保守取入口集合；`?:` 对两分支取交集。
- 每个变量只报告一次。实现：`SemanticAnalyzer::checkInitialization`。

### 6.2 未使用变量与不可达代码（SEM-11）`[impl]`

- `W3002` **未使用变量**：局部变量/局部数组在 `exitScope` 时若从未被引用则告警；参数、全局变量、函数不检查。任一引用（含仅赋值、取址、读）都算“使用”，即 GCC `-Wunused-variable` 语义（set-but-not-read 不告警）。实现：`Symbol::checkUnused`/`isUsed` + `SemanticAnalyzer::exitScope`。
- `W3003` **不可达代码**：同一 `{}` 块中，`return`/`break`/`continue`（含两分支都转移的 `if/else`）之后的语句告警，每块至多一次；`defer` 语句不受影响（仍在作用域退出时执行）。实现：`stmtAlwaysTransfers` + `visit(CompoundStmtAST)`。
- `W3004` 弃用 API 与枚举穷尽性属 `[plan]`：前者依赖注解系统（ANN-05），后者依赖 **DEC-13**（警告还是错误）。
- 所有分析警告经 `getWarnings()`，不导致编译失败，除非 `-Werror`。

## 7. 编译期求值边界（CT-14 / DEC-05）

- `constexpr` 已删除（CT-27）；`compile_time` 修饰可在编译期求值/运行期调用的函数与隐式只读变量，`compile_only` 修饰仅编译期存在、无运行期符号的自由函数（CT-23/24）。
- `if compile_time { ... } else { ... }` 在 `compile_time` 函数中 CT 选 then、运行期只出 else；在 `compile_only` 中只走 then；普通运行期函数中使用报错（CT-26）。
- `compile_only` 调用只允许进入 CT 上下文；运行期可达路径（如 `main -> f -> build_dfa`）按完整链诊断。
- `compile_time` 必须 **零运行时开销**（ACC-04），求值结果以 LLVM 常量落地（CT-12）。
- 沙箱：限制文件/网络/系统访问（CT-11）。

## 7.5 Lambda（PAR-11/CG-11/DEC-10）`[impl]`

- 语法 `[captures](params) -> Ret { body }`；捕获列表：
  - `[]`：不捕获；`[=]`：body 实际引用的外层自动局部/参数按值捕获；
  - `[&]`：同样集合按引用捕获；
  - `[a, &b]`：显式按值/按引用；
  - `[=, &x]` / `[&, x]`：默认模式 + 显式覆盖，显式项优先（允许 `[=, x]` 这类冗余写法，不额外诊断）；
  - `[x = expr]`：按值捕获初始化；`[&x = expr]`：按引用捕获初始化（`expr` 必须是左值）；
  - `[this]`：显式捕获当前对象（按值存指针）。
- **捕获初始化**：`expr` 在外层作用域求值，于 lambda 创建点只求值一次，结果存入闭包字段；`[x = x]` 的 RHS 是外层 `x`，LHS 是新捕获名。按值初始化支持标量/聚合/定长数组的整值拷贝。`void` 表达式的初始化器（`[x = g()]` 且 `g` 返回 `void`）诊断为 `capture initializer for 'x' must have a value type`，不生成 `void` 闭包字段。
- **捕获发现范围**：`[=]`/`[&]` 的隐式捕获扫描覆盖 body 中的语句/声明形式，包括 `switch`（条件、case 标签、case 体）、`defer`、`compile_time.if`、`compile_time.repeat`，以及 `int32 a = x, b = y;` 这类多变量声明中的每个初始化器；嵌套 lambda 的捕获名与初始化器也计入外层发现。显式 init-capture 的 LHS 是新变量，不作为外层引用。
- **`this` 与隐式成员**：实例方法内裸字段名优先脱糖为 `this->field`（普通方法与 `[this]` lambda 一致；静态方法不注入 `this`，访问控制沿用方法上下文）；
- **`main` 入口**：顶层 `main` 必须返回整数类型；`void main` 被拒绝。`int main()`（以及项目测试使用的更宽整数 `main`）在函数体自然结束时按返回类型隐式返回 0。`main` 形参只允许无参或 `(int32 argc, char** argv)`。
- **引用**：`T&` 可用于局部变量、形参、字段、别名、返回类型与 range-for 迭代变量；写穿语义按引用绑定规则处理，不把引用静默降级成值拷贝。`[=]`/`[&]` 在 body 使用 `this` 或裸字段时自动按值捕获 `this`。`[]` 内不解糖，两种情况诊断不同：写 `this->field` 时报告 `variable 'this' is not captured by lambda`；直接写裸字段名时因未找到该符号报告 E2001 `use of undeclared identifier 'field'`。非方法或静态方法中的 `[this]`、`[&this]`、`[this = expr]` 均诊断。显式捕获名在 lambda body 最外层块被同名声明的局部重定义时报 `redeclaration of lambda capture 'x'`（嵌套块仍可正常遮蔽）。
- **未捕获诊断**：body 引用的外层自动局部必须已被本层 lambda 捕获；嵌套 lambda 还须被每个中间 lambda 捕获。违反时报 `variable 'x' is not captured by lambda`（跨越中间 lambda 时为 `... not captured by an enclosing lambda`），绝不进入 codegen。body 内块级局部遮蔽捕获名时，该局部按普通词法作用域解析，不读写闭包字段。
- **全局/静态存储不捕获**：全局/模块作用域变量、函数、枚举，以及函数内 `static`/`thread_local`/块级 `extern` 直接访问，不进入闭包字段；`[=]` 不会为它们生成副本（有意修正旧行为）。名字优先级：块级 `static`/`thread_local`/`extern` 局部与普通局部一样优先于同名字段；在捕获 `this` 的 lambda 中，裸名命中当前类字段且没有局部符号时，字段优先于命名空间作用域枚举（`enum { Red }; ... return Red;` 取字段）。块级 `static` 数组的存储类仍沿用既有存储类缺口（本轮未扩展 `ArrayDeclAST`）。
- **返回类型推断**：显式 `-> Ret` 权威；省略时在 body 分析中惰性推断——首个带值 `return` 决定类型（`if`/`switch`/循环内均覆盖），可引用 body 内先声明的局部或 `auto` 闭包；无带值 `return` 为 `void`。推断到的数组返回类型按普通数组返回规则 decay 为指向首元素的指针。若后续带值 `return` 使 lambda 非 `void`，此前所有无值 `return` 逐个诊断。嵌套 lambda 独立推断。
- **`auto` 返回类型推断**：运行期自由函数与实例方法可写 `auto f(...) { ... }`；首个带值 `return` 决定返回类型，数组返回按普通规则 decay，后续带值 `return` 必须兼容；只有 `return;` 或无 `return` 时为 `void`。先出现 `return;`、后出现带值 return 会诊断。签名在 body 分析后注册，因此 `auto` 函数必须先定义后调用；递归、互递归以及调用尚未定义的后置 `auto` 函数不支持。类内 `auto` 实例方法可先声明、后类外定义；无定义的声明在整单元分析结束时报 `must have a body`。无 body 的自由函数 `auto` 原型、静态方法上的 `auto` 返回、`compile_time`/`compile_only` 函数上的 `auto` 返回均报诊断。
- **无捕获 → 函数指针**（零开销）：可赋给 `int32 (*)(int32)`、作回调实参（qsort）、直接调用。
- **有捕获 → 匿名闭包 struct + 调用函数**：按值捕获拷贝、按引用捕获存指针（body 内写穿原对象）；`auto` 可保存闭包并反复调用，也支持立即调用 `[...](...){...}(args)`。按值捕获的字段保存创建点拷贝；每次调用把字段加载进本次调用的局部 alloca，写入只影响该次调用的副本，既不回写原对象也不跨调用保留。本语言无 `mutable`，也没有只读诊断。
- **闭包逃逸与生命周期**：`auto` 返回函数可以返回按值捕获的闭包；返回时复制闭包 struct，调用方持有独立副本，创建栈帧退出后仍可调用。按引用捕获的闭包、以及捕获 `this` 的闭包返回不再硬性拒绝：返回同样复制闭包 struct 中的原始指针，并发出 `W3006`（`returned closure contains by-reference captures; captured storage must outlive the closure` / `returned closure captures 'this'; the object must outlive the closure`）。闭包不延长被引用局部或对象的生命周期；调用方负责保证捕获存储在闭包使用期间有效，这与语言既有裸指针模型一致。逃逸标志会沿按值捕获的闭包/闭包数组递归传播，因此外层闭包捕获了带引用/`this` 的嵌套闭包时同样告警。每个 lambda 表达式生成名义匿名闭包类型；即使字段/参数/返回类型相同，不同 lambda 表达式也不是同一类型，因此两个 `return` 分支应返回同一个闭包变量，而不是各自新建 lambda 字面量。`auto` 返回与声明返回一样执行悬垂检查：返回数组/slice 复合字面量、栈上 slice 字面量、把局部数组作为 slice 视图返回均诊断。文件作用域初始化器中的有捕获 lambda 仍被 sema 拒绝（`lambda with captures cannot be used in a global initializer` / `capture initializer requires an enclosing function scope`）。
- **闭包类型命名、存储与调用**：`decltype(expr)` 是类型查询，只分析表达式类型、不求值；它可用于 `using`、结构体字段、数组元素、普通参数、局部变量、返回类型、`sizeof`/cast/复合字面量等 type-id 位置。闭包类型仍是名义类型，`decltype` 只是给既有匿名类型一个可写名字，不合并不同 lambda 字面量。`auto name[] = { ... }` / `auto name[N] = { ... }` 从首个 brace 初始化器推导元素类型，其余元素须兼容；这允许保存同一 lambda 类型、不同捕获值的闭包数组。字段/数组元素/返回的闭包可直接调用：`obj.field(args)`、`arr[i](args)`、`make()(args)` 均由 sema 记录闭包签名，codegen 对左值取字段/元素地址，对右值闭包先存入临时 alloca 再传入隐藏环境指针。无 type erasure、堆提升或引用计数；不同 lambda 字面量仍不能混入同一 auto 数组。
- 设计：`docs/superpowers/specs/2026-10-17-lambda-design.md`、`docs/superpowers/specs/2026-11-04-lambda-gaps-design.md`、`docs/superpowers/specs/2026-11-11-closure-escape-design.md`、`docs/superpowers/specs/2026-11-12-closure-first-class-design.md`。

## 7.6 字面量与模板值的存储语义（PAR-08 / GEN-02）`[impl]`

- **复合字面量 `(T){...}`**：块作用域为栈上临时对象（自动存储）；文件作用域为静态常量。
  **直接转义**（`&` 取址、`return` 该表达式、数组/slice 形式直赋全局）属悬垂，sema 拒绝；
  **by-value** 标量/struct 拷贝到全局允许；副本转义不追踪（用户责任）。
  `T[]` 是 slice：`(T[N]){...}` 为定长数组复合字面量，`(T[]){...}` 为 slice 复合字面量。
- **slice 字面量 `T[] s = {1,2,3};`**：底层为栈上匿名数组 + `{ptr,len}` 视图；长度 = 元素个数；
  `return s` 属悬垂转义，sema 拒绝。
- **前缀字符串字面量**：`u8/u16/u32"..."` 类型为 `char8/16/32[]`（逐字节存储，不做 Unicode
  转码），可退化为对应指针；无前缀 `"..."` 类型为 `const char*`（NUL 结尾）。
- **非类型模板参数作为值**：实例化时把表达式中的参数名替换为整型常量（`return N`、算术、
  数组维度均可用）。模板体内声明与值参数同名的局部变量/形参将被拒绝（防 name-only 替换误捕获）。

## 8. 参考实现位置

- 语义检查：`src/sema/SemanticAnalyzer.cpp`
- 符号/重载：`src/ast/Symbol.cpp`（`conversionRank` / `OverloadSet::resolve`）
- defer：`src/codegen/CodegenContext.cpp`（`emitDefersFrom` / `popDeferScope`）、`src/ast/Stmt.cpp`
- 表达式 codegen：`src/ast/Expr.cpp`
