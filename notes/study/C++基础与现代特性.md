# C++ 基础与现代特性（C++11 → C++20）

> 对应学习路线：入门阶段第 1–2 周。
>
> 目标：具备阅读和修改 LLVM/MLIR/PyTorch/Triton 等 AI 编译器相关 C++ 代码的基础能力，理解 C++11 到 C++20 的关键新增特性及其在编译器代码中的常见用法。

---

## 1. C++ 基础速览（AI 编译器视角）

### 1.1 编译与链接

C++ 从源码到可执行文件通常经过：

```text
源文件 .cpp/.cc
  → 预处理（#include/#define/宏展开）
  → 编译（生成目标文件 .o/.obj）
  → 汇编（生成机器码目标文件）
  → 链接（合并目标文件和库，生成可执行文件/动态库/静态库）
```

关键概念：

- **翻译单元（Translation Unit）**：一个 `.cpp` 文件加上它包含的头文件，经过预处理后的整体。
- **声明与定义**：头文件放声明，`.cpp` 放定义；多个翻译单元重复定义同一符号会违反 ODR（One Definition Rule）。
- **头文件保护**：`#pragma once` 或 `#ifndef/#define/#endif`。
- **静态库与动态库**：静态库在链接时拷贝进产物，动态库在运行时加载。
- **编译与链接错误**：编译错误通常是语法/类型问题；链接错误通常是找不到符号或重复定义。

AI 编译器常见场景：

- LLVM/MLIR 工程中大量使用 CMake 组织库、工具和 TableGen 生成代码。
- 一个 Pass/方言通常是一个库 target，工具通过 `target_link_libraries` 链接它。
- 头文件尽量轻量，避免把重型实现依赖暴露给所有使用者。

### 1.2 类型、引用、const 与值类别

- `T`、`T&`、`const T&`、`T*`、`const T*`、`T* const` 的区别。
- 引用必须绑定到对象，指针可为空、可重新指向。
- `const` 成员函数、`const` 参数、`const` 返回值。
- 值类别：
  - **左值（lvalue）**：有名字、可取地址，如变量。
  - **右值（rvalue）**：临时对象、字面量等。
  - `std::move` 是转换，不移动任何东西；真正移动发生在移动构造/移动赋值中。
- 悬空引用/指针：返回局部变量引用、保存临时对象的引用、迭代器失效等是常见 bug。

```cpp
void print(const std::string& s);   // 避免拷贝
std::string make();                 // 返回值通常有 NRVO/移动
std::string s = make();
auto&& ref = make();                // 生命周期延长，但不要滥用
```

### 1.3 RAII、构造/析构、拷贝/移动

**RAII（Resource Acquisition Is Initialization）**：把资源生命周期绑定到对象生命周期，析构函数自动释放资源。

典型资源：内存、文件句柄、锁、GPU/设备资源、临时状态。

```cpp
class Buffer {
public:
  explicit Buffer(size_t n) : data_(new char[n]), size_(n) {}
  ~Buffer() { delete[] data_; }

  // 禁止拷贝
  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;

  // 允许移动
  Buffer(Buffer&& other) noexcept
      : data_(other.data_), size_(other.size_) {
    other.data_ = nullptr;
    other.size_ = 0;
  }

private:
  char* data_;
  size_t size_;
};
```

**Rule of 0/3/5**：

- Rule of 0：优先使用能自动管理资源的成员（如 `std::vector`、`std::unique_ptr`），不手写析构/拷贝/移动。
- Rule of 3：如果需要自定义析构函数，通常也需要拷贝构造和拷贝赋值。
- Rule of 5：再考虑移动构造和移动赋值。

### 1.4 智能指针

- `std::unique_ptr<T>`：独占所有权，不可拷贝，可移动，默认选择。
- `std::shared_ptr<T>`：共享所有权，引用计数，注意循环引用。
- `std::weak_ptr<T>`：观察 `shared_ptr` 但不增加引用计数，用于打破循环。
- `std::make_unique<T>(...)`（C++14）、`std::make_shared<T>(...)`。
- 避免裸 `new/delete`；接口中传递所有权时用 `unique_ptr`，只读观察用 `T*`/`T&`。

```cpp
auto buf = std::make_unique<Buffer>(1024);
auto shared = std::make_shared<std::vector<int>>(16);
std::weak_ptr<std::vector<int>> weak = shared;
```

### 1.5 STL 容器、迭代器与算法

- 序列容器：`std::vector`、`std::deque`、`std::array`（固定大小）、`std::list`。
- 关联容器：`std::map`、`std::set`、`std::unordered_map`、`std::unordered_set`。
- 适配器：`std::stack`、`std::queue`、`std::priority_queue`。
- 算法：`std::sort`、`std::find`、`std::transform`、`std::accumulate`、`std::any_of`、`std::copy` 等。
- 迭代器失效：`vector` 扩容后原有迭代器/引用失效；删除元素时注意迭代器用法。

```cpp
std::vector<int> v{3, 1, 2};
std::sort(v.begin(), v.end());
auto it = std::find(v.begin(), v.end(), 2);
int sum = std::accumulate(v.begin(), v.end(), 0);
```

AI 编译器代码中还会大量遇到 LLVM 自己的容器：

- `llvm::SmallVector<T, N>`：小容量栈内存储，超出后堆分配。
- `llvm::DenseMap` / `llvm::DenseSet`：高性能哈希表。
- `llvm::ArrayRef<T>` / `llvm::StringRef`：非拥有视图，生命周期要谨慎。
- `llvm::Twine`：临时字符串拼接。
- `llvm::Expected<T>`：不依赖异常的错误处理。

### 1.6 模板基础

- 函数模板、类模板、模板参数推导。
- 模板特化、偏特化。
- 可变参数模板（C++11）。
- `std::enable_if`、SFINAE、`std::is_same` 等 type traits。
- CRTP（奇异递归模板模式）与静态多态。
- 模板定义通常放在头文件中。

```cpp
template <typename T>
T maxValue(T a, T b) {
  return a > b ? a : b;
}

template <typename T, size_t N>
constexpr size_t arraySize(const T (&)[N]) {
  return N;
}
```

编译器代码中常见模板用途：IR/类型封装、访问者模式、Pattern 注册、类型转换、`SmallVector` 等基础设施。

### 1.7 多态、虚函数与运行时类型

- 静态多态：重载、模板、CRTP，编译期决定。
- 动态多态：`virtual` 函数、基类指针/引用、虚析构函数。
- 重写：C++11 起建议使用 `override`，禁止继续重写用 `final`。
- RTTI：`dynamic_cast`、`typeid`。LLVM/MLIR 通常关闭 RTTI 和异常，改用 `isa`、`dyn_cast`、`cast` 等自研设施。

```cpp
struct Base {
  virtual ~Base() = default;
  virtual void run() = 0;
};

struct Derived final : Base {
  void run() override {}
};
```

### 1.8 Lambda、函数对象与 std::function

- Lambda：`[capture](params) -> ret { body }`。
- 捕获方式：值捕获 `[=]`、引用捕获 `[&]`、显式捕获 `[x, &y]`、初始化捕获 `[p = std::move(ptr)]`（C++14）。
- `mutable` lambda 可以修改值捕获的副本。
- `std::function`：类型擦除的可调用对象，方便但可能有间接调用开销。
- 编译器中常使用 `llvm::function_ref`、`llvm::unique_function` 等替代 `std::function`。

```cpp
int factor = 2;
auto f = [factor](int x) { return x * factor; };

auto g = [p = std::make_unique<int>(42)]() { return *p; };
```

### 1.9 异常、错误处理与 UB

- 异常适合上层错误传播，但 LLVM/MLIR/Triton 等编译器核心通常禁用异常。
- 编译器内部更常用：
  - 返回值 + `bool`/`LogicalResult`
  - `std::optional<T>`
  - `llvm::Expected<T>` / `llvm::Error`
  - 断言 `assert`、致命错误 `llvm_unreachable`
- **Undefined Behavior（UB）**：越界访问、悬空指针、有符号整数溢出、未初始化读取、数据竞争等。开启 `-fsanitize=address,undefined` 或 MSVC ASan 帮助定位。

---

## 2. C++11：现代 C++ 的起点

C++11 是 C++ 历史上改动最大的一次标准更新，核心变化如下。

| 特性 | 作用 | 示例/备注 |
|---|---|---|
| `auto` | 自动类型推导 | `auto it = v.begin();` |
| 范围 for | 简化遍历 | `for (auto& x : v)` |
| `nullptr` | 安全的空指针字面量 | 替代 `NULL`/`0` |
| `enum class` | 强类型枚举，避免命名污染 | `enum class Kind { A, B };` |
| `override` / `final` | 显式标注重写与禁止重写 | 减少虚函数签名错误 |
| `= default` / `= delete` | 默认或禁用特殊成员函数 | 禁止拷贝、默认构造 |
| 右值引用与移动语义 | 避免不必要的深拷贝 | `T&&`、`std::move`、移动构造 |
| 完美转发 | 保留参数值类别 | `std::forward<T>(arg)` |
| 可变参数模板 | 类型安全的可变参数 | `template <typename... Args>` |
| lambda | 匿名函数对象 | 回调、局部算法 |
| `std::function` / `std::bind` | 可调用对象包装 | 注意调用开销 |
| 智能指针 | 自动内存管理 | `unique_ptr`、`shared_ptr`、`weak_ptr` |
| `constexpr` | 编译期计算 | 常量表达式函数/变量 |
| `static_assert` | 编译期断言 | 模板约束检查 |
| type traits | 类型特征与编译期分支 | `<type_traits>` |
| 线程库 | 标准并发支持 | `std::thread`、`std::mutex`、`std::atomic` |
| 统一初始化 | `{}` 初始化语法 | 注意 `initializer_list` 优先级 |
| `std::array` / `std::tuple` | 定长数组与多元组 | `<array>`、`<tuple>` |
| `std::chrono` | 时间库 | 计时、基准测试 |
| `noexcept` | 异常规范 | 移动构造常用 `noexcept` |
| `alignas` / `alignof` | 对齐控制与查询 | 底层/性能相关代码 |
| 别名模板 `using` | 简化模板类型 | `template<class T> using Vec = std::vector<T>;` |
| 委托/继承构造函数 | 构造函数复用 | `using Base::Base;` |
| 原始字符串字面量 | 避免转义 | `R"(...)"` |
| 用户自定义字面量 | 自定义后缀 | 如 `100_ms` |

### 2.1 关键示例：移动语义

```cpp
std::vector<int> v1 = {1, 2, 3};
std::vector<int> v2 = std::move(v1);  // 转移资源，v1 进入有效但未指定状态
```

在编译器中，`std::unique_ptr<Operation>`、`OwningOpRef`、`std::vector<Value>` 等类型都依赖移动语义进行所有权转移。

### 2.2 关键示例：lambda 与算法

```cpp
std::vector<int> values{1, 2, 3, 4};
auto evenCount = std::count_if(values.begin(), values.end(),
                                [](int x) { return x % 2 == 0; });
```

### 2.3 关键示例：thread / mutex

```cpp
#include <mutex>
#include <thread>

std::mutex m;
int counter = 0;

void addOne() {
  std::lock_guard<std::mutex> lock(m);
  ++counter;
}

// std::thread t1(addOne), t2(addOne); t1.join(); t2.join();
```

### 2.4 可立即替换的 C++11 特性：性能与可用性

C++11 相比 C++98/03，最大的变化是：移动语义、智能指针、`auto`、范围 for、lambda、`constexpr` 和标准并发库。其中一部分可以立即替换，并直接带来性能或可用性收益。

#### 立即替换清单

| 旧写法 | C++11 写法 | 收益 |
|---|---|---|
| `NULL` / `0` 当空指针 | `nullptr` | 类型安全，避免重载歧义 |
| `typedef` | `using` 别名 | 可读性更好，支持模板别名 |
| 手写 `for (i = 0; i < n; ++i)` | 范围 for 循环 | 简洁，自动适配容器 |
| `std::map`（不关心顺序） | `std::unordered_map` | 平均 O(1) 查找 |
| `std::set`（不关心顺序） | `std::unordered_set` | 平均 O(1) 查找 |
| 手写 functor 类 | lambda | 代码局部化，通常更容易内联 |
| `std::bind` | lambda | 更直观，通常也更易优化 |
| 裸 `new/delete` | `std::unique_ptr` / `std::shared_ptr` | 自动释放，避免泄漏 |
| `new T(...)` 转 `shared_ptr` | `std::make_shared<T>(...)` | 一次分配对象和控制块，减少分配次数 |
| `push_back(T(...))` | `emplace_back(...)` | 原地构造，减少临时对象或拷贝 |
| C 风格数组 | `std::array<T, N>` | 保留栈上连续存储，可获取大小，支持 STL 算法 |
| 宏常量 / 模板常量 | `constexpr`、`static_assert` | 类型安全，编译期计算与检查 |
| 手写拷贝构造、析构函数 | `= default` / `= delete` | 减少样板代码，规则清晰 |
| 手写线程/互斥量 API | `std::thread`、`std::mutex`、`std::atomic` | 跨平台、类型安全 |
| 平台计时代码 | `std::chrono` | 类型安全、跨平台计时 |
| 可变参数 `va_list` / `printf` 风格 | 可变参数模板 + 完美转发 | 类型安全，无运行期格式解析 |
| 枚举常量 | `enum class` | 强类型作用域，避免隐式整数转换 |

#### 性能提升最明显的特性

**1. 移动语义：减少不必要的拷贝**

C++11 前，临时对象、容器扩容、函数返回经常发生深拷贝；C++11 的右值引用和移动构造可以把资源“搬走”。

```cpp
// C++98/03 风格：const 引用 + 拷贝赋值
void setName(const std::string& name) {
    name_ = name;  // 拷贝
}

// C++11 风格：按值接收 + move，右值调用时可移动
void setName(std::string name) {
    name_ = std::move(name);
}
```

容器扩容时，如果元素有 `noexcept` 的移动构造，`std::vector` 会优先移动而不是拷贝：

```cpp
struct Buffer {
    Buffer(Buffer&& other) noexcept;             // 移动构造
    Buffer& operator=(Buffer&& other) noexcept;  // 移动赋值
};
```

关键点：移动构造只有标记 `noexcept`，容器扩容时才会优先使用移动。

**2. `emplace_back` 替代 `push_back(T(...))`**

```cpp
std::vector<std::string> v;

// 旧写法：构造临时 string，再移动或拷贝进 vector
v.push_back(std::string("hello"));

// 新写法：在 vector 内存中直接构造
v.emplace_back("hello");
```

对 `std::vector<std::pair<std::string, int>>`、`std::map` 插入等场景，`emplace` 往往能省掉临时对象。

**3. `unique_ptr` 零额外开销，替代裸指针手动管理**

```cpp
// C++11 写法
std::unique_ptr<Widget> p(new Widget(...));

// C++14 才有 make_unique；C++11 可以自己封装一个
template <typename T, typename... Args>
std::unique_ptr<T> makeUnique(Args&&... args) {
    return std::unique_ptr<T>(new T(std::forward<Args>(args)...));
}
```

`unique_ptr` 通常和裸指针一样大，没有额外运行时开销，同时能自动释放资源。

`shared_ptr` 有引用计数开销，但能替代手写的引用计数；批量创建时优先使用 `make_shared`：

```cpp
auto p = std::make_shared<Widget>(arg1, arg2);
```

它只需一次堆分配，就能同时容纳对象和控制块。

**4. `std::unordered_map` / `std::unordered_set`**

不要求键有序时，平均复杂度为 O(1)，明显优于 `std::map` 的 O(log n)：

```cpp
std::unordered_map<std::string, int> table;
table.emplace("key", 42);
```

注意：哈希表在小数据规模、需要有序遍历或对内存敏感的场景下，未必比 `map` 快。

**5. `constexpr` 编译期计算**

```cpp
constexpr int square(int x) {
    return x * x;
}

static_assert(square(8) == 64, "compile-time check");
```

能放在常量表达式中的结果会在编译期完成，减少运行期计算；`static_assert` 还能提前暴露类型或模板错误。

**6. lambda 通常比 `std::function` / `std::bind` 更快**

```cpp
// 旧风格：手写 functor 类
struct Greater {
    bool operator()(int a, int b) const { return a > b; }
};
std::sort(v.begin(), v.end(), Greater{});

// C++11：lambda 直接内联到调用点
std::sort(v.begin(), v.end(), [](int a, int b) { return a > b; });
```

lambda 的类型是唯一的闭包类型，编译器更容易内联；`std::function` 是类型擦除，热路径上可能产生间接调用开销。

**7. `alignas` / `alignof` 控制内存对齐**

```cpp
alignas(64) float data[16];
static_assert(alignof(decltype(data)) == 64);
```

在做 SIMD、缓存行对齐、GPU/性能敏感代码时，可以替代编译器专属的 `__attribute__((aligned))` 或 `__declspec(align)`。

**8. `noexcept` 不只是标注，还会影响优化和容器行为**

```cpp
class Resource {
public:
    Resource(Resource&&) noexcept;
    Resource& operator=(Resource&&) noexcept;
};
```

- `std::vector` 扩容时，优先选择 `noexcept` 的移动构造
- 编译器可以进行更激进的优化
- 但如果函数真的会抛异常，标成 `noexcept` 会导致进程终止，因此不要滥用

#### 提升可用性和安全性的特性

**1. 范围 for 循环**

```cpp
// 旧写法
for (std::vector<int>::iterator it = v.begin(); it != v.end(); ++it) {
    std::cout << *it;
}

// C++11
for (const auto& x : v) {
    std::cout << x;
}
```

注意：`for (auto x : v)` 会发生拷贝，遍历大对象时用 `const auto&` 或 `auto&`。

**2. `auto` 减少冗长类型和意外拷贝**

```cpp
std::map<std::string, int> m;
for (auto it = m.begin(); it != m.end(); ++it) { ... }
```

注意：`auto` 会丢弃顶层 `const` 和引用，需要引用时写 `auto&` 或 `const auto&`。

**3. `override` / `final`**

```cpp
struct Base {
    virtual void run() const = 0;
};

struct Derived final : Base {
    void run() const override {}  // 如果签名写错，编译器直接报错
};
```

- `override`：检查是否真的重写了基类虚函数，避免隐藏 bug
- `final`：禁止继续重写，也能帮助编译器做去虚化优化

**4. `enum class`**

```cpp
enum class Color { Red, Green, Blue };
Color c = Color::Red;
```

- 不会隐式转换成 `int`
- 枚举值不会污染外层命名空间
- 需要强类型区分状态时优先使用

**5. `= default` / `= delete`**

```cpp
class NonCopyable {
public:
    NonCopyable(const NonCopyable&) = delete;
    NonCopyable& operator=(const NonCopyable&) = delete;

    NonCopyable() = default;
    ~NonCopyable() = default;
};
```

代替手写空实现或 `private` 声明，语义更清晰。

**6. 智能指针和 RAII**

```cpp
// 旧：容易忘记 delete，异常路径更容易泄漏
Widget* w = new Widget();
doSomething();
delete w;

// 新：离开作用域自动释放
auto w = std::unique_ptr<Widget>(new Widget());
doSomething();
```

`shared_ptr` 适合共享所有权，注意循环引用导致泄漏，必要时用 `weak_ptr` 打破循环。

**7. 标准并发库**

```cpp
std::thread t([] { work(); });
std::mutex m;
{
    std::lock_guard<std::mutex> lock(m);
    ++counter;
}
std::atomic<int> flag{0};
```

替代平台相关的 `CreateThread`、`pthread`、`Interlocked` 等 API，可移植性和可读性明显更好。

**8. 统一初始化**

```cpp
std::vector<int> v{1, 2, 3};
struct Point { int x; int y; };
Point p{1, 2};
```

可以防止窄化转换（如 `int` 转 `char` 报错），也提供一致的初始化语法；但注意 `std::initializer_list` 构造函数可能带来意外行为，例如 `std::vector<int> v(10)` 和 `v{10}` 的区别。

**9. 可变参数模板和完美转发**

```cpp
template <typename F, typename... Args>
auto call(F&& f, Args&&... args) -> decltype(std::forward<F>(f)(std::forward<Args>(args)...)) {
    return std::forward<F>(f)(std::forward<Args>(args)...);
}
```

用于通用工厂、`make_shared`、`emplace`、包装器、日志等场景，替代不安全的 `va_list` 和重复重载。

#### 实际迁移建议

可以按下面顺序逐步替换：

1. 用 `nullptr`、`override`、`enum class`、`=delete`、`using` 清理旧语法。
2. 用范围 for、`auto`、lambda 简化循环和回调。
3. 用 `unique_ptr`、`shared_ptr`、`make_shared` 替代裸 `new/delete`。
4. 给资源管理类补上移动构造和移动赋值，并尽量标记 `noexcept`。
5. 用 `emplace_back` 替代明显的 `push_back(T(...))`。
6. 不要求有序的 `map` / `set` 换成 `unordered_map` / `unordered_set`。
7. 用 `constexpr`、`static_assert` 替代宏常量和编译期检查。
8. 用 `std::thread` / `std::mutex` / `std::atomic` 替代平台线程 API。

#### 不要盲目替换的地方

- `std::move` 只是类型转换，不保证真的发生移动；移动后的对象处于“有效但未指定状态”，不要继续读取它的值。
- `noexcept` 只能标在确实不会抛异常的函数上，否则会触发 `std::terminate`。
- `std::shared_ptr` 有引用计数和线程安全开销，能独占就优先 `std::unique_ptr`。
- `std::function` 有类型擦除和间接调用开销，热路径优先用 lambda 模板参数。
- `emplace_back` 在存在隐式转换或 `initializer_list` 时可能产生语义差异，必要时仍用 `push_back`。
- `std::unordered_map` 不保证顺序，`map` 的稳定顺序和范围查询仍有价值。
- `auto` 不会保留引用和 `const`，遍历或绑定返回值时要写 `auto&` / `const auto&` / `const auto`。
- `constexpr` 函数不一定在编译期执行，只有在常量表达式上下文中才强制编译期求值。

---

## 3. C++14：易用性增强

C++14 是 C++11 的增量增强，重点在简化写法与补全能力。

| 特性 | 作用 | 示例/备注 |
|---|---|---|
| 泛型 lambda | lambda 参数使用 `auto` | `[](auto x) { return x + 1; }` |
| 函数返回值类型推导 | 普通函数可省略返回类型 | `auto add(int a, int b) { return a + b; }` |
| `decltype(auto)` | 保留引用/值类别的自动推导 | 转发函数常用 |
| `std::make_unique` | 安全创建 `unique_ptr` | 替代 `unique_ptr<T>(new T)` |
| 变量模板 | 模板化常量/变量 | `template<class T> constexpr T pi = ...;` |
| 初始化捕获 | lambda 捕获时创建新变量 | `[p = std::move(ptr)]` |
| 放宽的 `constexpr` | 允许循环、局部变量等 | 编译期计算更强 |
| 二进制字面量 / 数字分隔符 | 可读性提升 | `0b1010`、`1'000'000` |
| `std::exchange` | 赋值旧值返回 | 实现状态更新 |
| `std::shared_mutex` | 读写锁 | 读共享、写独占 |
| `[[deprecated]]` | 标记废弃接口 | 编译警告 |
| `std::integer_sequence` | 编译期整数序列 | 模板元编程工具 |
| sized deallocation | 带大小的 `operator delete` | 分配器优化 |

```cpp
auto add = [](auto a, auto b) { return a + b; };
auto ptr = std::make_unique<int>(42);
auto lam = [p = std::move(ptr)]() { return *p; };
```

---

## 4. C++17：工程常用特性大扩展

C++17 是当前大量编译器/基础设施项目常用的重要基线之一，AI 编译器代码中会频繁出现以下特性。

| 特性 | 作用 | 示例/备注 |
|---|---|---|
| 结构化绑定 | 解包 tuple/struct/array | `auto [x, y] = getPoint();` |
| `if constexpr` | 编译期分支，简化模板 | 按类型选择实现 |
| `inline` 变量 | 头文件中定义全局变量/静态成员 | 避免 ODR 问题 |
| 嵌套命名空间 | `namespace a::b::c {}` | 简化命名空间 |
| CTAD | 类模板实参推导 | `std::pair p{1, 2.0};` |
| `std::optional` | 可能不存在的值 | 替代魔法值/空指针 |
| `std::variant` | 类型安全的联合体 | 访问用 `std::visit` |
| `std::any` | 任意类型存储 | 慎用，类型擦除开销 |
| `std::string_view` | 非拥有字符串视图 | 注意生命周期，不能返回临时串的 view |
| `std::filesystem` | 文件/路径操作 | `path`、目录遍历 |
| 折叠表达式 | 可变参数模板展开 | `(args + ...)` |
| `auto` 非类型模板参数 | 模板参数自动推导 | `template <auto N>` |
| 保证拷贝消除 | 返回值直接构造 | 减少移动/拷贝 |
| if/switch 初始化语句 | 限制变量作用域 | `if (auto it = m.find(k); it != m.end())` |
| `[[nodiscard]]` | 警告忽略返回值 | 重要错误码/结果 |
| `[[maybe_unused]]` | 消除未使用警告 | 条件编译参数 |
| `[[fallthrough]]` | switch 贯穿意图 | 减少警告 |
| `std::apply` / `std::invoke` | 通用调用工具 | tuple 解包调用 |
| 并行算法 | STL 算法并行执行 | `<execution>` |
| `std::clamp` | 夹取范围 | `std::clamp(x, lo, hi)` |
| `std::byte` | 字节类型 | 底层内存操作 |
| `std::scoped_lock` | 多锁同时加锁 | 避免死锁 |
| `std::pmr` | 多态内存资源 | 自定义分配器 |
| 数学特殊函数 | `gcd`、`lcm` 等 | `<numeric>` |

### 4.1 结构化绑定

```cpp
std::map<std::string, int> table{{"a", 1}};
for (const auto& [key, value] : table) {
  // key, value 直接绑定到元素成员
}
```

编译器代码中常用于遍历 `DenseMap`、`SmallVector<std::pair<...>>`、返回值拆包等。

### 4.2 `std::optional` / `std::variant`

```cpp
std::optional<int> findIndex(const std::vector<int>& v, int target) {
  for (int i = 0; i < static_cast<int>(v.size()); ++i)
    if (v[i] == target) return i;
  return std::nullopt;
}

std::variant<int, std::string> value = 42;
```

在 MLIR/LLVM 中类似思想常用于“可能失败/可能为空”的返回值和类型分支表示。

### 4.3 `if constexpr`

```cpp
template <typename T>
void dump(const T& value) {
  if constexpr (std::is_integral_v<T>) {
    // 整数分支
  } else {
    // 其他类型分支
  }
}
```

### 4.4 `std::string_view` 的生命周期陷阱

```cpp
std::string_view bad() {
  std::string s = "temporary";
  return s;  // 危险：返回后 s 已销毁，string_view 悬空
}
```

LLVM 的 `StringRef` 同样是非拥有视图，规则相同：确保被引用字符串的生命周期覆盖视图使用期。

---

## 5. C++20：概念、范围、协程与模块

C++20 是继 C++11 后又一次重大更新，现代编译器项目逐步采用。

| 特性 | 作用 | 示例/备注 |
|---|---|---|
| Concepts / `requires` | 模板约束与更清晰报错 | `template <std::integral T>` |
| Ranges | 范围算法与视图 | `std::ranges::sort`、`v \| std::views::filter(...)` |
| Coroutines | 协程 | `co_await`、`co_yield`、`co_return` |
| Modules | 模块化编译 | `import`/`export`，替代部分头文件 |
| 三路比较 `<=>` | 自动生成比较运算符 | `auto operator<=>(const T&) const = default;` |
| 指定初始化器 | 按成员名初始化聚合体 | `Point{.x = 1, .y = 2}` |
| `consteval` | 立即函数，必须编译期执行 | 编译期校验 |
| `constinit` | 强制静态初始化 | 避免静态初始化顺序问题 |
| `constexpr` 增强 | 更多编译期能力 | 虚函数、动态分配等支持增强 |
| `std::span` | 连续内存视图 | 类似 `ArrayRef`，非拥有 |
| `std::jthread` | 可自动 join 的线程 | 支持 `stop_token` |
| `std::stop_token` | 协作式取消 | 与 `jthread` 配合 |
| `std::atomic_ref` | 对普通对象的原子访问 | 无需改变类型 |
| `std::bit_cast` | 按位重新解释 | 比 `memcpy` 更清晰安全 |
| `std::endian` | 字节序查询 | 跨平台 |
| `std::format` | 现代格式化 | `<format>` |
| `std::erase` / `std::erase_if` | 容器便捷删除 | 替代 erase-remove |
| `<bit>` 位操作 | `popcount`、`countr_zero` 等 | 位运算工具 |
| `[[likely]]` / `[[unlikely]]` | 分支概率提示 | 性能优化提示 |
| `[[no_unique_address]]` | 空成员优化 | 降低对象大小 |
| 缩写函数模板 | 简化模板写法 | `void f(auto x);` |
| `using enum` | 引入枚举成员 | `using enum Color;` |
| `std::midpoint` / `std::lerp` | 中点与插值 | 数值工具 |
| `std::source_location` | 源码位置信息 | 日志/断言 |
| `std::ssize` | 有符号大小 | 避免 unsigned 陷阱 |
| `make_shared<T[]>` | 动态数组共享指针 | 支持数组类型 |

### 5.1 Concepts 与 `requires`

```cpp
#include <concepts>

template <std::integral T>
T add(T a, T b) {
  return a + b;
}

template <typename T>
concept HasSize = requires(T t) {
  { t.size() } -> std::convertible_to<std::size_t>;
};

template <HasSize T>
std::size_t length(const T& t) {
  return t.size();
}
```

### 5.2 Ranges

```cpp
#include <ranges>
#include <vector>

std::vector<int> v{1, 2, 3, 4, 5};
auto even = v | std::views::filter([](int x) { return x % 2 == 0; });
```

### 5.3 `std::span`

```cpp
void process(std::span<const int> data) {
  for (int x : data) {
    // 只读访问连续内存
  }
}
```

`std::span` 和 LLVM 的 `ArrayRef` 类似，都是非拥有视图，必须保证底层内存存活。

### 5.4 三路比较

```cpp
#include <compare>

struct Point {
  int x;
  int y;
  auto operator<=>(const Point&) const = default;
};
```

### 5.5 协程基础概念

```cpp
// 伪代码：协程函数体内可使用 co_await / co_yield / co_return
```

协程在编译器/运行时中常用于异步调度、生成器、流式处理和大模型推理调度；入门阶段先理解概念，不必立即手写复杂协程框架。

---

## 6. 标准演进对比与选型建议

### 6.1 按需求选择特性

| 需求 | 推荐特性 | 最低标准 |
|---|---|---|
| 简化遍历/类型推导 | `auto`、范围 for、结构化绑定 | C++11 / C++17 |
| 显示可能为空 | `std::optional` | C++17 |
| 多类型分支 | `std::variant` + `std::visit` | C++17 |
| 非拥有字符串/数组视图 | `std::string_view`、`std::span` | C++17 / C++20 |
| 模板约束 | `static_assert`、type traits → concepts | C++11 → C++20 |
| 编译期分支 | `if constexpr` | C++17 |
| 资源管理 | RAII、智能指针 | C++11 |
| 移动语义 | 右值引用、`std::move` | C++11 |
| 泛型 lambda | `auto` 参数 | C++14 |
| 并发 | `std::thread`、`mutex`、`atomic`、`jthread` | C++11 / C++20 |
| 文件系统 | `std::filesystem` | C++17 |
| 编译期计算 | `constexpr`、`consteval` | C++11 / C++20 |

### 6.2 AI 编译器项目常见使用情况

- 大量头部项目以 **C++17** 为常见基线，部分新代码使用 **C++20** 特性（如 concepts、ranges、`std::span`）。
- 具体标准版本以项目的 `CMakeLists.txt` 和编译选项为准，例如：
  - `set(CMAKE_CXX_STANDARD 17)`
  - `set(CMAKE_CXX_STANDARD_REQUIRED ON)`
  - `set(CMAKE_CXX_EXTENSIONS OFF)`
- 阅读 LLVM/MLIR 源码时，既要认识标准 C++ 特性，也要认识 LLVM 自定义基础设施：
  - `llvm::SmallVector`
  - `llvm::ArrayRef` / `llvm::StringRef`
  - `llvm::DenseMap` / `llvm::DenseSet`
  - `llvm::Expected` / `llvm::Error`
  - `llvm::cast` / `llvm::dyn_cast` / `llvm::isa`
  - `llvm::function_ref` / `llvm::unique_function`
  - `mlir::Value`、`mlir::Operation`、`mlir::Type`、`mlir::Attribute`

### 6.3 LLVM/MLIR 的编译特点

- LLVM 通常关闭 RTTI 和异常（`-fno-rtti -fno-exceptions`），所以不要假设可以使用 `dynamic_cast` 或 `try/catch`。
- 错误传播常使用：
  - 返回 `LogicalResult` / `bool`
  - 输出参数 + 返回值
  - `llvm::Expected<T>` / `llvm::Error`
  - `diagnose`/`emitError` 生成诊断信息
- 断言常用于内部不变量检查，发布构建可能关闭部分断言，因此重要输入检查仍需显式验证。
- 性能敏感代码常用自定义分配器、栈上小容器、位压缩表示。

---

## 7. 常见坑与调试清单

### 7.1 生命周期与内存

- 返回局部变量引用/指针。
- 保存临时对象引用（尤其是 `const T&` 绑定临时对象后继续使用）。
- `std::string_view`/`StringRef`/`ArrayRef` 指向已经销毁的字符串或容器。
- `shared_ptr` 循环引用导致泄漏。
- 悬空 `this`、异步任务捕获局部变量引用。
- 迭代器失效：`vector` 扩容、`erase`、`map` 删除等。

### 7.2 移动语义

- 移动后继续假设源对象内容仍有效（标准只保证有效但未指定状态）。
- 移动构造忘记处理自我赋值或未清空源对象。
- 在需要拷贝的地方误用 `std::move`，导致对象被掏空。
- 移动构造未声明 `noexcept`，导致容器扩容时退化为拷贝。

### 7.3 UB 与整数

- 有符号整数溢出是 UB；需要回绕时使用无符号类型或明确检查。
- 除零、移位位数过大、数组越界、未初始化读取。
- 符号/无符号混用导致条件判断错误，尤其注意 `size()` 返回 `size_t`。
- 使用 `-fsanitize=address,undefined`、MSVC ASan、`/W4` 等工具排查。

### 7.4 编译/链接

- 头文件中定义非 `inline` 函数/全局变量导致重复定义。
- 只声明未定义，链接时报 unresolved external symbol。
- 模板实现放在 `.cpp` 中导致其他翻译单元无法实例化。
- ODR 违规：不同翻译单元看到同名类/函数的不同定义。
- 静态初始化顺序问题：跨翻译单元全局对象初始化顺序未定义；考虑 `constinit`、函数局部静态或延迟初始化。

### 7.5 性能与可维护性

- 不必要的大对象拷贝，函数参数优先 `const T&` 或合理使用移动。
- `std::function` 在热路径上带来间接调用开销，可考虑模板或 `function_ref`。
- `shared_ptr` 的原子引用计数开销；优先 `unique_ptr`。
- 滥用 `auto` 导致类型不清晰或意外拷贝（如 `auto` 丢失引用）。
- 不必要地禁用编译器优化或忽略警告。

---

## 8. 动手实践任务

1. 使用 CMake 创建 C++17 项目，实现一个 `Tensor` 类：
   - 支持 shape/stride、数据存储、`clone`、移动语义；
   - 禁用不必要的拷贝或实现 Rule of 5；
   - 编写单元测试。
2. 使用 `std::optional` 实现函数：在容器中查找目标并返回下标或空。
3. 使用 `std::variant` 实现一个简单的 `Value` 类型，可存储 `int`、`double`、`std::string`，并用 `std::visit` 输出。
4. 用 C++11 lambda 与 C++20 ranges 各实现一次过滤+求和，比较可读性。
5. 编写一个会返回悬空 `std::string_view` 的小例子，使用 ASan 或人工分析找出问题并修复。
6. 编写一个模板函数，用 `if constexpr` 区分整数和浮点类型，再用 C++20 `concept` 做约束，观察编译错误信息差异。
7. 使用 `std::thread` + `std::mutex` + `std::atomic` 写一个多线程计数器，理解数据竞争与锁的作用。

---

## 9. 验收标准

- [ ] 能解释编译、链接、翻译单元、ODR、静态库/动态库。
- [ ] 能说明 RAII、Rule of 0/3/5、移动语义和完美转发的基本原理。
- [ ] 能说出 C++11/14/17/20 各自至少 5 个重要特性，并能在代码中正确使用。
- [ ] 能识别常见悬空引用、迭代器失效、整数溢出和 UB 问题。
- [ ] 能使用 `std::optional`、`std::variant`、结构化绑定、lambda、智能指针编写清晰代码。
- [ ] 能看懂 LLVM/MLIR 源码中常见的 `SmallVector`、`ArrayRef`、`StringRef`、`Expected`、`isa/cast/dyn_cast` 用法。

---

## 10. 速查表

```cpp
// 自动类型推导
auto x = 42;
const auto& ref = makeObject();

// 结构化绑定（C++17）
auto [it, inserted] = map.emplace(key, value);

// 可选值（C++17）
std::optional<int> v = maybeFind();
if (v) use(*v);

// 多类型（C++17）
std::variant<int, float> val = 1.0f;
std::visit([](auto x) { /* ... */ }, val);

// Lambda（C++11/14）
auto cmp = [](const auto& a, const auto& b) { return a < b; };
auto captured = [p = std::move(ptr)]() { return p.get(); };

// 移动（C++11）
std::vector<int> dst = std::move(src);

// 编译期分支（C++17）
if constexpr (std::is_pointer_v<T>) { /* ... */ }

// 约束（C++20）
template <std::integral T>
T square(T x) { return x * x; }

// 范围（C++20）
auto result = data | std::views::filter(pred) | std::views::transform(fn);
```

> 相关笔记：[CMake 知识库](CMake知识库.md) · [AI 编译器工程师学习路线](AI编译器工程师学习路线.md)
