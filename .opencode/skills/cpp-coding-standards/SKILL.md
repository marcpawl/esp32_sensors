---
name: cpp-coding-standards
description: C++ coding standards based on the C++ Core Guidelines (isocpp.github.io). Use when writing, reviewing, or refactoring C++ code to enforce modern, safe, and idiomatic practices.
metadata:
  origin: ECC
---

# C++ Coding Standards (C++ Core Guidelines)

Coding standards for this repository's C++ (the firmware targets C++26): a
summary of the
[C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines)
plus this repository's own rules, which take precedence.

## Precedence

This file has two parts:

- **Repository conventions** — mandatory here, and they override the upstream
  guidelines wherever the two disagree.
- **Core Guidelines reference** — the upstream summary (C++17/20/23), used only
  where the repository conventions are silent.

Read the repository conventions first. The most important difference is that
this firmware is built **without exceptions or RTTI**, so the `E.*` guidance
and the `try`/`catch` examples do not apply.

## When to use this skill

- Writing new C++ code (classes, functions, templates)
- Reviewing or refactoring existing C++ code
- Making architectural decisions in C++ projects
- Enforcing consistent style across a C++ codebase
- Choosing between language features (e.g., `enum` vs `enum class`, raw pointer
  vs smart pointer)

## Repository conventions

These rules are this repository's additions to, and overrides of, the upstream
guidelines in the
[Core Guidelines reference](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines). Where the two
disagree, this section wins.

### Language and target

- Target **ESP-IDF v6.1** APIs only.
- Use **C++26** with GNU extensions (`-std=gnu++26`, the ESP-IDF v6.1 default
  for chip targets).
- Declare `app_main` with `extern "C"` linkage.

### Error handling: no exceptions

The firmware builds with `CONFIG_COMPILER_CXX_EXCEPTIONS=n` and
`CONFIG_COMPILER_CXX_RTTI=n` (`mcgowan/sdkconfig.defaults`). There is nothing
to throw or catch and no `dynamic_cast`; failures take the `assert()`/`abort()`
path described in [Fail loudly](#fail-loudly). Treat the upstream `E.*` rules
and the `try`/`catch` examples as reference only.

### Error handling: no in-band signaling

An API this repository owns must not report failure in-band. Never overload a
valid result, and never return a sentinel such as `0`, `-1`, `""`, a default
value, or an empty container to mean "failed": a caller cannot tell that apart
from success, so the error is silently dropped.

Return an out-of-band result instead, normally `std::expected<T, E>`, with an
error type that carries the cause. When a function can only fail, return the
error type directly rather than a `std::expected` with an unused value. Reserve
`assert()` for violated preconditions per [Fail loudly](#fail-loudly).

Third-party APIs are exempt: adapt their in-band signaling at the boundary and
translate it before it reaches our own interface. ESP-IDF returns `esp_err_t`
beside outputs, and Unity reports with `TEST_ASSERT_*`; wrap those in our
types rather than propagating the sentinel.

### Product contracts

- Treat RTC-memory structures carefully: they must be **trivially copyable /
  POD-like** with stable layout and `RTC_DATA_ATTR` placement, and must survive
  both deep sleep and reboots.
- Conform payload format, LED semantics, and RTC memory layout exactly to
  `Specification.md`.
- Keep power draw within the hourly budget defined in the spec (batch uploads,
  deep sleep between samples).

### Fail loudly

When a precondition or capacity limit is violated, `assert()` (or `abort()`)
instead of silently truncating, clamping, or dropping data. Silent fallbacks
hide bugs; `assert()` in this firmware is fatal and makes the contract
explicit. Use a bounded/tolerant path (a `try_*` API, or an explicit early
`return`) only when the recovery is deliberate and the caller is expected to
handle it.

### Assert tests

A class tested on linux that asserts must have a test that the assert fires:

- The test is a stand-alone program whose name ends with `_assert`.
- It takes the test case name as its only command-line argument.
- With no argument, or an unknown name, it exits with status 0.
- The test case forks and execs that program with the case name, waits for the
  child, and confirms that it was aborted.

### Include blocks

Every C++ source (`.cpp`) and header (`.hpp`) file's include block follows this
order, separated into the groups below:

1. **The file's own header**, outside the wrapper (a `.cpp`'s own header, or a
   `.hpp` that includes itself by name) — parsed before the suppression scope
   so its diagnostics are never masked. Test sources, whose first include is
   `unity.h`, have no own header and start at step 2.
2. **Turn off clang-tidy** for the block (`// NOLINTBEGIN`).
3. **`#pragma GCC diagnostic push`**, then (only if needed) disable the
   warnings that come from FreeRTOS/ESP-IDF headers, so third-party warnings
   never leak into our build. Name the exact warning the compiler prints; see
   "Compiler, ESP-IDF and third-party diagnostics" below. The list is
   deliberately empty today: the ESP-IDF headers in use are warning-clean at
   the build's warning level, and inventing flags for warnings that do not fire
   only adds noise. Add an ignore here when a new ESP-IDF header actually trips
   a diagnostic.
4. **`#include` the FreeRTOS and ESP-IDF "C" headers**, in quotes.
5. **`#pragma GCC diagnostic pop`** — restore warnings.
6. **Turn clang-tidy back on** (`// NOLINTEND`).
7. **Standard and system headers, in angle brackets** — C++ standard-library
   headers first (`<cstdint>`, `<string>`), then C and system headers
   (`<cstring>`, `<sys/types.h>`).
8. **`#include`s from files this project defines** — this repository's
   components and the vendored `third_party/` code, in quotes.

Keep each group separated by a blank line. `clang-format` (`SortIncludes:
CaseSensitive`, `IncludeBlocks: Preserve`) sorts each group but does not
reorder across the blank lines, so the groups must be laid out by hand. Write
includes fully qualified (`"esp_log.h"`, `"freertos/FreeRTOS.h"`,
`"hal_board/switch.hpp"`) so the group is unambiguous:

```cpp
#include "sensor.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <cstring>
#include <sys/types.h>

#include "hal_board/switch.hpp"
```

clang-format inserts the blank line after `#pragma GCC diagnostic pop` unless
another pragma follows it; run `scripts/dev.py format` after editing an include
block.

The wrapper holds ESP-IDF C headers only. A C or C++ standard header belongs in
step 7, never inside it.

### clang-tidy NOLINT

Suppress a finding only when the analyzer is right but the code must stay as it
is. Then follow these three rules:

- **Name the check**, so the suppression cannot hide a different finding on the
  same line: `// NOLINTNEXTLINE(performance-no-int-to-ptr)`.
- **Explain why**, in a comment next to the suppression: what makes the
  alternative worse (an API contract, a hardware requirement, a test fixture).
  A later reader must be able to re-check the judgement.
- **Pick the smallest scope.** `NOLINTNEXTLINE` suppresses the next line, a
  trailing `NOLINT` the same line, and `NOLINTBEGIN` … `NOLINTEND` a range. A
  wrapped function signature usually needs the range form: clang-tidy reports
  the parameter line, not the line carrying the function name, so a
  `NOLINTNEXTLINE` above the signature misses.

**Wrapper exception.** An `#include` block of ESP-IDF C headers is turned off
wholesale, without per-check names, because those diagnostics are not ours to
fix. A `third_party/` header that trips a diagnostic uses the same form, inside
the project group:

```cpp
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#pragma GCC diagnostic pop
// NOLINTEND
```

### Compiler, ESP-IDF and third-party diagnostics

A compiler diagnostic (including `-fanalyzer`) can point into code we do not
own:

- the compiler's standard library (`libstdc++`, `libc`);
- ESP-IDF headers;
- `third_party/` (for example `nlohmann/json`).

There is nothing to fix in those files, but the warning must not be turned off
for the whole translation unit either: our code must stay under analysis. Wrap
the **point in our source that reveals the diagnostic** — usually the
`#include` that pulls the header in, sometimes the statement the analyzer names
— in a diagnostic pragma that names the exact warning the compiler printed.

A `third_party/` header gets its own small wrapper in the project group,
because the ESP-IDF wrapper ends before that group:

```cpp
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic ignored "-Wanalyzer-malloc-leak"
#include "nlohmann/json.hpp"
#pragma GCC diagnostic pop
// NOLINTEND
```

A diagnostic revealed at a call site is wrapped there instead:

```cpp
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wanalyzer-null-dereference"
read();
#pragma GCC diagnostic pop
```

- Name the exact warning. GCC has no wildcard form, and a bare `-Wno-...`
  would also hide findings in our own code.
- Keep the scope as small as possible: `pop` before our own code resumes, so a
  real finding still fails the build.
- Add a comment naming the responsible library and saying why the code is
  correct.
- Prefer this local pragma to a global flag in `CMakeLists.txt`; a global flag
  cannot tell our code from the library's.

`// NOLINTBEGIN` and `// NOLINTEND` around the block keep clang-tidy quiet
about the pragma itself, as in the wrapper exception above.

### Inline function bodies

Define a member function outside its class when the body exceeds five lines.

- Put a non-template function longer than five lines in a `.cpp` file.
- Keep a template in the header, defined outside its class when the body is
  longer than five lines.

### constexpr functions defined in a `.cpp`

`constexpr` implies `inline`, so a `constexpr` function must be defined in
every translation unit that uses it. Do not declare a function `constexpr` in
a header and define it in a `.cpp`: the declaration compiles, but callers
cannot evaluate it at compile time, and GCC reports "inline function used but
never defined".

When a member function can be `constexpr`:

- Move its body out of the class declaration and into the `.hpp`, defined at
  namespace scope:

  ```cpp
  constexpr ReturnType Class::method(Args... args) noexcept
  {
      ...
  }
  ```

- Remove the definition from the `.cpp`.
- Do not move it when the body needs a header that would drag ESP-IDF,
  FreeRTOS, or logging into a public header. Leave it non-`constexpr` in the
  `.cpp` instead.

This overrides "Put a non-template function longer than five lines in a `.cpp`
file" for functions that can be `constexpr`.

### Booleans in interfaces

New code must not store or pass a `bool`: no member variable, no parameter.
Use a named enumeration instead, with the negative value first and assigned
`0`.

A function may return `bool` only when the value answers a question:

- a predicate, such as `empty()`, `full()`, or `has_cycle(state)`;
- a `try_*` function reporting whether the operation succeeded;
- a comparison, or a callback that tests a condition.

A returned value that describes a state, rather than answering a question, is
an enumeration.

DON'T:

```cpp
struct A {
    bool blamo(bool do_it);
    bool doing_it_;
};
```

DO:

```cpp
struct A {
    enum class Active : std::uint8_t { inactive = 0, active };

    Active blamo(Active do_it);
    Active doing_it_;
};
```

Allowed, because each value answers a question:

```cpp
[[nodiscard]] constexpr bool empty() const noexcept;
[[nodiscard]] constexpr bool try_push_back(T const& value) noexcept;
constexpr bool operator==(Reading const& lhs, Reading const& rhs) noexcept;
```

### Prefer STL algorithms to index loops

Try not to have a loop that iterates through a collection
by using an index.

DON'T

```cpp
std::string to_string_truncated(std::uint8_t const* data, std::size_t maximum)
{
    std::size_t length = 0;
    while (length < maximum && data[length] != '\0') {
        ++length;
    }
    return std::string{reinterpret_cast<char const*>(data), length};
}
```

DO

```cpp
std::string to_string_truncated(std::uint8_t const* data, std::size_t maximum)
{
    auto const* begin = reinterpret_cast<char const*>(data);
    auto const* end = std::find(begin, begin + maximum, '\0');
    return std::string(begin, end);
}
```


### ESP guidelines

Avoid the heap.

- `#include "utility/static_vector.hpp"` — use `utility::static_vector`
  instead of `std::vector`.
- `#include "utility/static_string.hpp"` — use `utility::static_string`
  instead of `std::string`.

## Core Guidelines reference

### Cross-Cutting Principles

These themes recur across the entire guidelines and form the foundation:

1. **RAII everywhere** (P.8, R.1, E.6, CP.20): Bind resource lifetime to object
   lifetime
2. **Immutability by default** (P.10, Con.1-5, ES.25): Start with
   `const`/`constexpr`; mutability is the exception
3. **Type safety** (P.4, I.4, ES.46-49, Enum.3): Use the type system to prevent
   errors at compile time
4. **Express intent** (P.3, F.1, NL.1-2, T.10): Names, types, and concepts
   should communicate purpose
5. **Minimize complexity** (F.2-3, ES.5, Per.4-5): Simple code is correct code
6. **Value semantics over pointer semantics** (C.10, R.3-5, F.20, CP.31):
   Prefer returning by value and scoped objects

### Philosophy & Interfaces (P.*, I.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **P.1** | Express ideas directly in code |
| **P.3** | Express intent |
| **P.4** | Ideally, a program should be statically type safe |
| **P.5** | Prefer compile-time checking to run-time checking |
| **P.8** | Don't leak any resources |
| **P.10** | Prefer immutable data to mutable data |
| **I.1** | Make interfaces explicit |
| **I.2** | Avoid non-const global variables |
| **I.4** | Make interfaces precisely and strongly typed |
| **I.11** | Never transfer ownership by a raw pointer or reference |
| **I.23** | Keep the number of function arguments low |

#### DO

```cpp
// P.10 + I.4: Immutable, strongly typed interface
struct Temperature {
    double kelvin;
};

Temperature boil(const Temperature& water);
```

#### DON'T

```cpp
// Weak interface: unclear ownership, unclear units
double boil(double* temp);

// Non-const global variable
int g_counter = 0;  // I.2 violation
```

### Functions (F.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **F.1** | Package meaningful operations as carefully named functions |
| **F.2** | A function should perform a single logical operation |
| **F.3** | Keep functions short and simple |
| **F.4** | If a function might be evaluated at compile time, declare it `constexpr` |
| **F.6** | If your function must not throw, declare it `noexcept` |
| **F.8** | Prefer pure functions |
| **F.16** | For "in" parameters, pass cheaply-copied types by value and others by `const&` |
| **F.20** | For "out" values, prefer return values to output parameters |
| **F.21** | To return multiple "out" values, prefer returning a struct |
| **F.43** | Never return a pointer or reference to a local object |

#### Parameter Passing

```cpp
// F.16: Cheap types by value, others by const&
void print(int x);                           // cheap: by value
void analyze(const std::string& data);       // expensive: by const&
void transform(std::string s);               // sink: by value (will move)

// F.20 + F.21: Return values, not output parameters
struct ParseResult {
    std::string token;
    int position;
};

ParseResult parse(std::string_view input);   // GOOD: return struct

// BAD: output parameters
void parse(std::string_view input,
           std::string& token, int& pos);    // avoid this
```

#### Pure Functions and constexpr

```cpp
// F.4 + F.8: Pure, constexpr where possible
constexpr int factorial(int n) noexcept {
    return (n <= 1) ? 1 : n * factorial(n - 1);
}

static_assert(factorial(5) == 120);
```

#### Anti-Patterns

- Returning `T&&` from functions (F.45)
- Using `va_arg` / C-style variadics (F.55)
- Capturing by reference in lambdas passed to other threads (F.53)
- Returning `const T` which inhibits move semantics (F.49)

### Classes & Class Hierarchies (C.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **C.2** | Use `class` if invariant exists; `struct` if data members vary independently |
| **C.9** | Minimize exposure of members |
| **C.20** | If you can avoid defining default operations, do (Rule of Zero) |
| **C.21** | If you define or `=delete` any copy/move/destructor, handle them all (Rule of Five) |
| **C.35** | Base class destructor: public virtual or protected non-virtual |
| **C.41** | A constructor should create a fully initialized object |
| **C.46** | Declare single-argument constructors `explicit` |
| **C.67** | A polymorphic class should suppress public copy/move |
| **C.128** | Virtual functions: specify exactly one of `virtual`, `override`, or `final` |

#### Rule of Zero

```cpp
// C.20: Let the compiler generate special members
struct Employee {
    std::string name;
    std::string department;
    int id;
    // No destructor, copy/move constructors, or assignment operators needed
};
```

#### Rule of Five

```cpp
// C.21: If you must manage a resource, define all five
class Buffer {
public:
    explicit Buffer(std::size_t size)
        : data_(std::make_unique<char[]>(size)), size_(size) {}

    ~Buffer() = default;

    Buffer(const Buffer& other)
        : data_(std::make_unique<char[]>(other.size_)), size_(other.size_) {
        std::copy_n(other.data_.get(), size_, data_.get());
    }

    Buffer& operator=(const Buffer& other) {
        if (this != &other) {
            auto new_data = std::make_unique<char[]>(other.size_);
            std::copy_n(other.data_.get(), other.size_, new_data.get());
            data_ = std::move(new_data);
            size_ = other.size_;
        }
        return *this;
    }

    Buffer(Buffer&&) noexcept = default;
    Buffer& operator=(Buffer&&) noexcept = default;

private:
    std::unique_ptr<char[]> data_;
    std::size_t size_;
};
```

#### Class Hierarchy

```cpp
// C.35 + C.128: Virtual destructor, use override
class Shape {
public:
    virtual ~Shape() = default;
    virtual double area() const = 0;  // C.121: pure interface
};

class Circle : public Shape {
public:
    explicit Circle(double r) : radius_(r) {}
    double area() const override { return 3.14159 * radius_ * radius_; }

private:
    double radius_;
};
```

#### Anti-Patterns

- Calling virtual functions in constructors/destructors (C.82)
- Using `memset`/`memcpy` on non-trivial types (C.90)
- Providing different default arguments for virtual function and overrider
  (C.140)
- Making data members `const` or references, which suppresses move/copy (C.12)

### Resource Management (R.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **R.1** | Manage resources automatically using RAII |
| **R.3** | A raw pointer (`T*`) is non-owning |
| **R.5** | Prefer scoped objects; don't heap-allocate unnecessarily |
| **R.10** | Avoid `malloc()`/`free()` |
| **R.11** | Avoid calling `new` and `delete` explicitly |
| **R.20** | Use `unique_ptr` or `shared_ptr` to represent ownership |
| **R.21** | Prefer `unique_ptr` over `shared_ptr` unless sharing ownership |
| **R.22** | Use `make_shared()` to make `shared_ptr`s |

#### Smart Pointer Usage

```cpp
// R.11 + R.20 + R.21: RAII with smart pointers
auto widget = std::make_unique<Widget>("config");  // unique ownership
auto cache  = std::make_shared<Cache>(1024);        // shared ownership

// R.3: Raw pointer = non-owning observer
void render(const Widget* w) {  // does NOT own w
    if (w) w->draw();
}

render(widget.get());
```

#### RAII Pattern

```cpp
// R.1: Resource acquisition is initialization
class FileHandle {
public:
    explicit FileHandle(const std::string& path)
        : handle_(std::fopen(path.c_str(), "r")) {
        if (!handle_) throw std::runtime_error("Failed to open: " + path);
    }

    ~FileHandle() {
        if (handle_) std::fclose(handle_);
    }

    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    FileHandle(FileHandle&& other) noexcept
        : handle_(std::exchange(other.handle_, nullptr)) {}
    FileHandle& operator=(FileHandle&& other) noexcept {
        if (this != &other) {
            if (handle_) std::fclose(handle_);
            handle_ = std::exchange(other.handle_, nullptr);
        }
        return *this;
    }

private:
    std::FILE* handle_;
};
```

#### Anti-Patterns

- Naked `new`/`delete` (R.11)
- `malloc()`/`free()` in C++ code (R.10)
- Multiple resource allocations in a single expression (R.13 -- exception
  safety hazard)
- `shared_ptr` where `unique_ptr` suffices (R.21)

### Expressions & Statements (ES.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **ES.5** | Keep scopes small |
| **ES.20** | Always initialize an object |
| **ES.23** | Prefer `{}` initializer syntax |
| **ES.25** | Declare objects `const` or `constexpr` unless modification is intended |
| **ES.28** | Use lambdas for complex initialization of `const` variables |
| **ES.45** | Avoid magic constants; use symbolic constants |
| **ES.46** | Avoid narrowing/lossy arithmetic conversions |
| **ES.47** | Use `nullptr` rather than `0` or `NULL` |
| **ES.48** | Avoid casts |
| **ES.50** | Don't cast away `const` |

#### Initialization

```cpp
// ES.20 + ES.23 + ES.25: Always initialize, prefer {}, default to const
const int max_retries{3};
const std::string name{"widget"};
const std::vector<int> primes{2, 3, 5, 7, 11};

// ES.28: Lambda for complex const initialization
const auto config = [&] {
    Config c;
    c.timeout = std::chrono::seconds{30};
    c.retries = max_retries;
    c.verbose = debug_mode;
    return c;
}();
```

#### Anti-Patterns

- Uninitialized variables (ES.20)
- Using `0` or `NULL` as pointer (ES.47 -- use `nullptr`)
- C-style casts (ES.48 -- use `static_cast`, `const_cast`, etc.)
- Casting away `const` (ES.50)
- Magic numbers without named constants (ES.45)
- Mixing signed and unsigned arithmetic (ES.100)
- Reusing names in nested scopes (ES.12)

### Error Handling (E.*)

> Not used in this firmware: exceptions and RTTI are disabled — see
> [Error handling: no exceptions](#error-handling-no-exceptions).

#### Key Rules

| Rule | Summary |
|------|---------|
| **E.1** | Develop an error-handling strategy early in a design |
| **E.2** | Throw an exception to signal that a function can't perform its assigned task |
| **E.6** | Use RAII to prevent leaks |
| **E.12** | Use `noexcept` when throwing is impossible or unacceptable |
| **E.14** | Use purpose-designed user-defined types as exceptions |
| **E.15** | Throw by value, catch by reference |
| **E.16** | Destructors, deallocation, and swap must never fail |
| **E.17** | Don't try to catch every exception in every function |

#### Exception Hierarchy

```cpp
// E.14 + E.15: Custom exception types, throw by value, catch by reference
class AppError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class NetworkError : public AppError {
public:
    NetworkError(const std::string& msg, int code)
        : AppError(msg), status_code(code) {}
    int status_code;
};

void fetch_data(const std::string& url) {
    // E.2: Throw to signal failure
    throw NetworkError("connection refused", 503);
}

void run() {
    try {
        fetch_data("https://api.example.com");
    } catch (const NetworkError& e) {
        log_error(e.what(), e.status_code);
    } catch (const AppError& e) {
        log_error(e.what());
    }
    // E.17: Don't catch everything here -- let unexpected errors propagate
}
```

#### Anti-Patterns

- Throwing built-in types like `int` or string literals (E.14)
- Catching by value (slicing risk) (E.15)
- Empty catch blocks that silently swallow errors
- Using exceptions for flow control (E.3)
- Error handling based on global state like `errno` (E.28)

### Constants & Immutability (Con.*)

#### All Rules

| Rule | Summary |
|------|---------|
| **Con.1** | By default, make objects immutable |
| **Con.2** | By default, make member functions `const` |
| **Con.3** | By default, pass pointers and references to `const` |
| **Con.4** | Use `const` for values that don't change after construction |
| **Con.5** | Use `constexpr` for values computable at compile time |

```cpp
// Con.1 through Con.5: Immutability by default
class Sensor {
public:
    explicit Sensor(std::string id) : id_(std::move(id)) {}

    // Con.2: const member functions by default
    const std::string& id() const { return id_; }
    double last_reading() const { return reading_; }

    // Only non-const when mutation is required
    void record(double value) { reading_ = value; }

private:
    const std::string id_;  // Con.4: never changes after construction
    double reading_{0.0};
};

// Con.3: Pass by const reference
void display(const Sensor& s) {
    std::cout << s.id() << ": " << s.last_reading() << '\n';
}

// Con.5: Compile-time constants
constexpr double PI = 3.14159265358979;
constexpr int MAX_SENSORS = 256;
```

### Concurrency & Parallelism (CP.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **CP.2** | Avoid data races |
| **CP.3** | Minimize explicit sharing of writable data |
| **CP.4** | Think in terms of tasks, rather than threads |
| **CP.8** | Don't use `volatile` for synchronization |
| **CP.20** | Use RAII, never plain `lock()`/`unlock()` |
| **CP.21** | Use `std::scoped_lock` to acquire multiple mutexes |
| **CP.22** | Never call unknown code while holding a lock |
| **CP.42** | Don't wait without a condition |
| **CP.44** | Remember to name your `lock_guard`s and `unique_lock`s |
| **CP.100** | Don't use lock-free programming unless you absolutely have to |

#### Safe Locking

```cpp
// CP.20 + CP.44: RAII locks, always named
class ThreadSafeQueue {
public:
    void push(int value) {
        std::lock_guard<std::mutex> lock(mutex_);  // CP.44: named!
        queue_.push(value);
        cv_.notify_one();
    }

    int pop() {
        std::unique_lock<std::mutex> lock(mutex_);
        // CP.42: Always wait with a condition
        cv_.wait(lock, [this] { return !queue_.empty(); });
        const int value = queue_.front();
        queue_.pop();
        return value;
    }

private:
    std::mutex mutex_;             // CP.50: mutex with its data
    std::condition_variable cv_;
    std::queue<int> queue_;
};
```

#### Multiple Mutexes

```cpp
// CP.21: std::scoped_lock for multiple mutexes (deadlock-free)
void transfer(Account& from, Account& to, double amount) {
    std::scoped_lock lock(from.mutex_, to.mutex_);
    from.balance_ -= amount;
    to.balance_ += amount;
}
```

#### Anti-Patterns

- `volatile` for synchronization (CP.8 -- it's for hardware I/O only)
- Detaching threads (CP.26 -- lifetime management becomes nearly impossible)
- Unnamed lock guards: `std::lock_guard<std::mutex>(m);` destroys immediately
  (CP.44)
- Holding locks while calling callbacks (CP.22 -- deadlock risk)
- Lock-free programming without deep expertise (CP.100)

### Templates & Generic Programming (T.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **T.1** | Use templates to raise the level of abstraction |
| **T.2** | Use templates to express algorithms for many argument types |
| **T.10** | Specify concepts for all template arguments |
| **T.11** | Use standard concepts whenever possible |
| **T.13** | Prefer shorthand notation for simple concepts |
| **T.43** | Prefer `using` over `typedef` |
| **T.120** | Use template metaprogramming only when you really need to |
| **T.144** | Don't specialize function templates (overload instead) |

#### Concepts (C++20)

```cpp
#include <concepts>

// T.10 + T.11: Constrain templates with standard concepts
template<std::integral T>
T gcd(T a, T b) {
    while (b != 0) {
        a = std::exchange(b, a % b);
    }
    return a;
}

// T.13: Shorthand concept syntax
void sort(std::ranges::random_access_range auto& range) {
    std::ranges::sort(range);
}

// Custom concept for domain-specific constraints
template<typename T>
concept Serializable = requires(const T& t) {
    { t.serialize() } -> std::convertible_to<std::string>;
};

template<Serializable T>
void save(const T& obj, const std::string& path);
```

#### Anti-Patterns

- Unconstrained templates in visible namespaces (T.47)
- Specializing function templates instead of overloading (T.144)
- Template metaprogramming where `constexpr` suffices (T.120)
- `typedef` instead of `using` (T.43)

### Standard Library (SL.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **SL.1** | Use libraries wherever possible |
| **SL.2** | Prefer the standard library to other libraries |
| **SL.con.1** | Prefer `std::array` or `std::vector` over C arrays |
| **SL.con.2** | Prefer `std::vector` by default |
| **SL.str.1** | Use `std::string` to own character sequences |
| **SL.str.2** | Use `std::string_view` to refer to character sequences |
| **SL.io.50** | Avoid `endl` (use `'\n'` -- `endl` forces a flush) |

```cpp
// SL.con.1 + SL.con.2: Prefer vector/array over C arrays
const std::array<int, 4> fixed_data{1, 2, 3, 4};
std::vector<std::string> dynamic_data;

// SL.str.1 + SL.str.2: string owns, string_view observes
std::string build_greeting(std::string_view name) {
    return "Hello, " + std::string(name) + "!";
}

// SL.io.50: Use '\n' not endl
std::cout << "result: " << value << '\n';
```

### Enumerations (Enum.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **Enum.1** | Prefer enumerations over macros |
| **Enum.3** | Prefer `enum class` over plain `enum` |
| **Enum.5** | Don't use ALL_CAPS for enumerators |
| **Enum.6** | Avoid unnamed enumerations |

```cpp
// Enum.3 + Enum.5: Scoped enum, no ALL_CAPS
enum class Color { red, green, blue };
enum class LogLevel { debug, info, warning, error };

// BAD: plain enum leaks names, ALL_CAPS clashes with macros
enum { RED, GREEN, BLUE };           // Enum.3 + Enum.5 + Enum.6 violation
#define MAX_SIZE 100                  // Enum.1 violation -- use constexpr
```

### Source Files & Naming (SF.*, NL.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **SF.1** | Use `.cpp` for code files and `.hpp` for interface files (overridden — see below) |
| **SF.7** | Don't write `using namespace` at global scope in a header |
| **SF.11** | Header files should be self-contained |
| **NL.5** | Avoid encoding type information in names (no Hungarian notation) |
| **NL.8** | Use a consistent naming style |
| **NL.9** | Use ALL_CAPS for macro names only |
| **NL.10** | Prefer `underscore_style` names |

> **SF.1 is deliberately overridden.** Upstream SF.1 asks for `.h` interface
> files; this repository uses `.hpp` for every C++ header so a header is never
> mistaken for a C header. Wherever the upstream rules say `.h`, read `.hpp`.

#### Header Guard

This repository does not use `#ifndef` include guards, so upstream SF.8 is
dropped: a header starts with `#pragma once` instead.

```cpp
#pragma once

// SF.11: Self-contained -- include everything this header needs
#include <string>
#include <vector>

namespace project::module {

class Widget {
public:
    explicit Widget(std::string name);
    const std::string& name() const;

private:
    std::string name_;
};

}  // namespace project::module
```

#### Naming Conventions

```cpp
// NL.8 + NL.10: Consistent underscore_style
namespace my_project {

constexpr int max_buffer_size = 4096;  // NL.9: not ALL_CAPS (it's not a macro)

class tcp_connection {                 // underscore_style class
public:
    void send_message(std::string_view msg);
    bool is_connected() const;

private:
    std::string host_;                 // trailing underscore for members
    int port_;
};

}  // namespace my_project
```

#### Anti-Patterns

- `using namespace std;` in a header at global scope (SF.7)
- Headers that depend on inclusion order (SF.10, SF.11)
- Hungarian notation like `strName`, `iCount` (NL.5)
- ALL_CAPS for anything other than macros (NL.9)

### Performance (Per.*)

#### Key Rules

| Rule | Summary |
|------|---------|
| **Per.1** | Don't optimize without reason |
| **Per.2** | Don't optimize prematurely |
| **Per.6** | Don't make claims about performance without measurements |
| **Per.7** | Design to enable optimization |
| **Per.10** | Rely on the static type system |
| **Per.11** | Move computation from run time to compile time |
| **Per.19** | Access memory predictably |

#### Guidelines

```cpp
// Per.11: Compile-time computation where possible
constexpr auto lookup_table = [] {
    std::array<int, 256> table{};
    for (int i = 0; i < 256; ++i) {
        table[i] = i * i;
    }
    return table;
}();

// Per.19: Prefer contiguous data for cache-friendliness
std::vector<Point> points;           // GOOD: contiguous
std::vector<std::unique_ptr<Point>> indirect_points; // BAD: pointer chasing
```

#### Anti-Patterns

- Optimizing without profiling data (Per.1, Per.6)
- Choosing "clever" low-level code over clear abstractions (Per.4, Per.5)
- Ignoring data layout and cache behavior (Per.19)

### Quick Reference Checklist

Before marking C++ work complete:

- [ ] No raw `new`/`delete` -- use smart pointers or RAII (R.11)
- [ ] Objects initialized at declaration (ES.20)
- [ ] Variables are `const`/`constexpr` by default (Con.1, ES.25)
- [ ] Member functions are `const` where possible (Con.2)
- [ ] `enum class` instead of plain `enum` (Enum.3)
- [ ] `nullptr` instead of `0`/`NULL` (ES.47)
- [ ] No narrowing conversions (ES.46)
- [ ] No C-style casts (ES.48)
- [ ] Single-argument constructors are `explicit` (C.46)
- [ ] Rule of Zero or Rule of Five applied (C.20, C.21)
- [ ] Base class destructors are public virtual or protected non-virtual (C.35)
- [ ] Templates are constrained with concepts (T.10)
- [ ] No `using namespace` in headers at global scope (SF.7)
- [ ] Headers start with `#pragma once` and are self-contained (SF.11)
- [ ] Locks use RAII (`scoped_lock`/`lock_guard`) (CP.20)
- [ ] Exceptions are custom types, thrown by value, caught by reference (E.14,
  E.15) — reference only, this firmware disables exceptions
- [ ] `'\n'` instead of `std::endl` (SL.io.50)
- [ ] No magic numbers (ES.45)
- [ ] No `bool` stored or passed — return one only from a predicate or a
  `try_*` — repository rule
- [ ] Include blocks follow the group order, with the ESP-IDF C wrapper —
  repository rule
- [ ] No heap containers — use `utility::static_vector` and
  `utility::static_string` — repository rule
- [ ] An asserting class has a `*_assert` program and a test that it aborts —
  repository rule
