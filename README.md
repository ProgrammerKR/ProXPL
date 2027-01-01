<div align="center"><h1> ProXPL - ProX Programming Language  </h1></div>

<p align="center">
  <b>A Modern, High-Performance Programming Language</b>
</p>

<div align="center">

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![ProXPL CI](https://github.com/ProgrammerKR/ProXPL/actions/workflows/build.yml/badge.svg)](https://github.com/ProgrammerKR/ProXPL/actions/workflows/build.yml)
[![Tests](https://img.shields.io/badge/tests-54%20passing-blue.svg)](tests/CMakeLists.txt)
[![Version](https://img.shields.io/badge/version-1.7.0-green.svg)](https://github.com/ProgrammerKR/ProXPL/releases)
[![PRM Registry](https://img.shields.io/badge/PRM-Registry%20v1.0-orange.svg)](registry/REGISTRY_SPEC.md)
[![Platform](https://img.shields.io/badge/platform-win%20%7C%20linux%20%7C%20macos-lightgrey.svg)]()


**Clean Syntax • Static Typing • Stack-Based VM • C-Level Performance**

[Quick Start](#-quick-start) •
[Installation](#-installation) •
[Documentation](#-documentation) •
[Architecture](#-architecture-overview) •
[Contributing](#-contributing)

</div>

---

## 📖 Introduction

**ProXPL** (ProX Programming Language) is a modern, statically-typed **multi-paradigm systems programming language** that seamlessly integrates **Object-Oriented**, **Intent-Oriented**, and **Context-Oriented** features for **clarity, performance, and reliability**. Born from a vision to combine Python's readability with C's execution speed, ProXPL features a professional **compiler architecture**, a custom **stack-based bytecode VM**, a robust **static type system**, and an integrated **package manager (PRM)**.

ProXPL is implemented entirely in **C/C++** with zero runtime dependencies, making it ideal for **high-performance systems**, **embedded applications**, **game development**, and **backend services**. It serves as an excellent reference for learning **compiler design** and **interpreter implementation**.

### Why ProXPL?

- **🎯 Familiar Syntax**: Clean, expressive syntax inspired by JavaScript and Python
- **⚡ True Performance**: Bytecode compilation to a stack-based VM with LLVM backend for AOT compilation
- **🛡️ Type Safety**: Static typing with intelligent type inference prevents entire classes of runtime errors
- **🔧 Batteries Included**: 75+ built-in standard library functions covering I/O, math, strings, collections, and system operations
- **📦 Integrated Tooling**: Built-in package manager (PRM), CLI tools, and LSP support
- **🏗️ Professional Architecture**: Clean separation between lexer, parser, type checker, compiler, and VM

---

## ✨ Key Features & Implementation Status

| Feature | Category | Status | Notes |
|---------|----------|--------|-------|
| 🔤 **Modern Syntax** | Core Language | ✅ **Production** | JavaScript-like syntax with curly braces, familiar control flow |
| 🛡️ **Static Type System** | Core Language | ✅ **Production** | Compile-time type checking with intelligent type inference |
| ⚡ **Stack-Based VM** | Runtime | ✅ **Production** | Custom bytecode interpreter executing 100+ optimized opcodes |
| 🎯 **Mark-Sweep GC** | Runtime | ✅ **Production** | Automatic memory management with NaN-boxing & tricolor marking |
| 📦 **Rich Standard Library** | Standard Library | ✅ **Production** | **75+ native functions** (I/O, fs, math, strings, json, crypto, time) |
| 🧩 **Module System** | Compiler | ✅ **Production** | Robust `use` keyword for standard libraries, packages, and local files |
| 🔄 **Object-Oriented (OOP)** | Paradigm | ✅ **Production** | Classes, single inheritance, `this`, `super`, methods, fields |
| 🎯 **Intent-Oriented (IOP)** | Paradigm | ✅ **Production** | Native `intent` declarations with dynamic `resolver` dispatch |
| 🎭 **Context-Aware (COP)** | Paradigm | ✅ **Production** | Dynamic execution layers (`context`, `layer`, `activate`) |
| 🛡️ **Self-Healing (ASR)** | Reliability | ✅ **Production** | Exception handling & automatic recovery (`resilient`, `recovery`) |
| 🔢 **Tensor Math** | AI/Math | ✅ **Production** | Native multi-dimensional tensors with `@` matrix multiplication |
| 📝 **String Templates** | Syntax | ✅ **Production** | Backtick template literals (`` `Hello, ${name}!` ``) |
| ➕ **Operator Overloading** | Core Language | ✅ **Production** | Custom class operators (`+ - * / % @ == != < > [] ()`) |
| 🌐 **WebAssembly Target** | Compiler | ✅ **Production** | Full Wasm compilation target (`proxpl build --target wasm`) |
| 🔧 **Code Formatter** | Tooling | ✅ **Production** | Official `prox fmt` formatter with `.proxfmt.pxcf` config |
| 🧪 **Automated Test Suite** | Tooling | ✅ **Production** | CTest integration + `tests/run_all_tests.sh` (54 registered CTest suites) |
| 🔀 **Channels & Actors** | Concurrency | 🟡 **Beta** | Mailboxes, actor message passing (`!`, `?`), task groups |
| ⚡ **LLVM AOT Backend** | Compiler | 🟡 **Beta** | LLVM IR generation implemented; standalone native linking in progress |
| 🔒 **Taint Security Analysis** | Security | 🟡 **Beta** | Compile-time taint tracking; runtime enforcement in progress |
| 📦 **PRM Package Manager** | Tooling | 🟡 **Beta** | Local package management works (`prox prm ...`, lockfiles); central registry scheduled |
| 🔍 **Language Server (LSP)** | Tooling | 🔵 **Planned** | Basic keyword completion exists; full LSP v2 in active development |
| ⏳ **Chrono-Native Logic** | Paradigm | 🔵 **Planned** | Syntax parsed (`temporal`, `decay`); runtime planned for v1.9.0 |
| 🌌 **Quantum-Ready Syntax** | Paradigm | 🔵 **Planned** | Frontend AST syntax placeholder for future QASM integration |
| 🎮 **GPU Acceleration** | Hardware | 🔵 **Planned** | CPU tensor math active; OpenCL/CUDA kernel dispatch in design |

> 📊 **Full transparency report**: See [FEATURE_STATUS.md](FEATURE_STATUS.md) for the complete audit of all language features and compiler components.

## 🏛️ The 10 Operational Pillars

ProXPL defines 10 core concepts that shape its design philosophy. Here is their current implementation reality:

1.  **[Intent-Oriented Programming](docs/design/01_intent_oriented.md)** `✅ Production`: Define *what* you want (`intent`), not just *how* to do it (`resolver`).
2.  **[Context-Aware Polymorphism](docs/design/02_context_aware.md)** `✅ Production`: Adapt function behavior dynamically based on execution context (`context`, `layer`, `activate`).
3.  **[Autonomic Self-Healing (ASR)](docs/design/03_asr.md)** `✅ Production`: Built-in failure recovery with `resilient` and `recovery` blocks.
4.  **[Intrinsic Security](docs/design/04_intrinsic_security.md)** `🟡 Beta`: Compile-time taint analysis and `sanitize()` primitives.
5.  **[Chrono-Native Logic](docs/design/05_chrono_native.md)** `🔵 Planned`: Data with expiration dates (`temporal`, `decay after`) — syntax parsed, runtime in v1.9.0.
6.  **[Event-Driven Concurrency](docs/design/06_distributed_primitives.md)** `🟡 Beta`: Channels, actors (`actor`, `receive`), and task groups.
7.  **[AI-Native Integration](docs/design/07_ai_native.md)** `🟡 Beta`: Tensor operations (`@`) production-ready; high-level model training syntax in planning.
8.  **[Quantum-Ready Syntax](docs/design/08_quantum_ready.md)** `🔵 Planned`: Forward-compatible syntax (`quantum`, `superpose`, `entangle`) for future quantum toolchains.
9.  **[Hardware-Accelerated Math](docs/design/09_hardware_math.md)** `🔵 Planned`: Tensor engine active on CPU; GPU offloading kernel dispatch in design.
10. **[Zero-Trust Security](docs/design/10_zero_trust.md)** `🔵 Planned`: Built-in crypto primitives functional in stdlib; language-level identity blocks planned.

---

## ⚡ Quick Start

### Your First Program

Create a file named `hello.prox`:

```javascript
// hello.prox
// Your first ProXPL program

func main() {
    print("Welcome to ProXPL!");
    
    let name = input("What is your name? ");
    print("Hello, " + name + "!");
    
    // Generate a random lucky number
    let lucky = random(1, 100);
    print("Here is a lucky number for you: " + to_string(lucky));
}

main();
```

### Run It

Using the ProXPL CLI:
```bash
prm run hello.prox
```

Or using the compiled executable:
```bash
./proxpl hello.prox
```

### Output

```text
Welcome to ProXPL!
What is your name? Alice
Hello, Alice!
Here is a lucky number for you: 42
```

---

## 📥 Installation

### Option 1: Pre-built Binaries (Recommended)

Download the latest release for your operating system:

- **Windows**: [Download `proxpl.exe`](https://github.com/ProgrammerKR/ProXPL/releases/latest)
- **Linux**: [Download `proxpl`](https://github.com/ProgrammerKR/ProXPL/releases/latest)
- **macOS**: [Download `proxpl-macos`](https://github.com/ProgrammerKR/ProXPL/releases/latest)

Add the executable to your system `PATH` for global access.

### Option 2: Build from Source

**Requirements**: 
- C/C++ Compiler (GCC 9+, Clang 10+, or MSVC 2019+)
- CMake 3.15+
- LLVM 10+ (for AOT compilation support)
- Git

**Build Instructions**:

```bash
# Clone the repository
git clone https://github.com/ProgrammerKR/ProXPL.git
cd ProXPL

# Create build directory
mkdir build && cd build

# Configure with CMake
cmake -DCMAKE_BUILD_TYPE=Release ..

# Build the project
make

# Optional: Install system-wide
sudo make install
```

**Windows (Visual Studio)**:
```bash
mkdir build && cd build
cmake -G "Visual Studio 16 2019" ..
cmake --build . --config Release
```

### Option 3: CLI via Node.js (Enhanced Developer Experience)

The ProXPL CLI provides watch mode, better logging, and development conveniences:

```bash
cd src/cli
npm install
npm link
```

Now use the `prox` command globally with enhanced features.

---

## 💻 Language Tour

### Variables & Data Types

ProXPL supports 12 core data types with static type checking:

```javascript
// Primitives
let count = 42;              // Integer
let price = 19.99;           // Float
let active = true;           // Boolean
let message = "Hello!";      // String

// Collections
let numbers = [1, 2, 3, 4, 5];                    // List
let config = {"host": "localhost", "port": 8080}; // Dictionary

// Type inference works automatically
let auto = 100;  // Inferred as Integer
```

### Functions & Control Flow

```javascript
// Function definition
func fibonacci(n) {
    if (n <= 1) return n;
    return fibonacci(n - 1) + fibonacci(n - 2);
}

// Loops and iteration
func main() {
    for (let i = 0; i < 10; i = i + 1) {
        print("fib(" + to_string(i) + ") = " + to_string(fibonacci(i)));
    }
    
    // While loops
    let count = 0;
    while (count < 5) {
        print("Count: " + to_string(count));
        count = count + 1;
    }
}

main();
```

### Working with Collections

```javascript
func demonstrate_collections() {
    // Lists
    let items = [1, 2, 3];
    push(items, 4);           // Add element
    let first = items[0];     // Access by index
    let size = length(items); // Get size
    
    // Dictionaries
    let user = {"name": "Alice", "age": 30};
    user["email"] = "alice@example.com";  // Add key
    let name = user["name"];              // Access value
    
    // Iteration
    for (let i = 0; i < length(items); i = i + 1) {
        print(to_string(items[i]));
    }
}
```

### Tensor Operations (AI/Math)

ProXPL supports native tensor operations for AI and scientific computing:

```javascript
func tensor_demo() {
    // Define tensors using nested bracket syntax
    let matrix = [[1, 2], [3, 4]];
    let identity = [[1, 0], [0, 1]];
    
    // Matrix multiplication using @ operator
    let result = matrix @ identity;
    print(result);  // <tensor 2x2>
    
    // Dot product for 1D tensors
    let v1 = [1, 2, 3];
    let v2 = [4, 5, 6];
    let dot = v1 @ v2;
    print(dot);     // 32
}
```

### Module System

ProXPL uses the `use` keyword for modular programming:

```javascript
// Import standard library module
use std.math;

// Import from installed package
use http.client;

// Import local file (relative path)
use local_helper;

func main() {
    let result = std.math.sqrt(16);

    print("Square root of 16: " + to_string(result));
}
```

### Async/Await

ProXPL supports native asynchronous programming:

```javascript
async func fetchUser(id) {
    // Simulate non-blocking operation
    return {"id": id, "name": "User" + to_string(id)};
}

async func main() {
    print("Fetching user...");
    let user = await fetchUser(42);
    print("Got user: " + user["name"]);
}
```

### Standard Library Examples

```javascript
use std.io;
use std.fs;
use std.sys;

func showcase_stdlib() {
    // File I/O
    let content = read_file("data.txt");
    write_file("output.txt", "Hello from ProXPL!");
    
    // String operations
    let text = "ProXPL is awesome";
    let upper = to_upper(text);
    let parts = split(text, " ");
    
    // Math operations
    let result = sqrt(144);
    let power = pow(2, 8);
    let random_num = random(1, 100);
    
    // System operations
    let env_var = env("PATH");
    let current_time = time();
}
```

### Foreign Function Interface (FFI)

ProXPL can invoke native C functions from dynamic libraries (`.dll`, `.so`) using the `extern` keyword.

```javascript
// Load C standard library
extern "msvcrt.dll" "puts" func c_puts(text);
extern "msvcrt.dll" "abs" func c_abs(n);

c_puts("Hello from C!");
let dist = c_abs(-100);
```

---

## 📦 Package Manager (PRM)

ProXPL includes **PRM** (ProX Repository Manager), a built-in package manager for dependency management and project scaffolding.

### Basic Commands

```bash
# Initialize a new project
prm init my-project

# Install a package
prm install http-server

# List installed packages
prm list

# Search for packages
prm search json

# Update dependencies
prm update

# Remove a package
prm remove old-package
```

### Project Structure (`project.pxcf`)

```javascript
// project.pxcf
project {
    name: "my-web-server"
    version: "1.1.0"
    author: "Your Name <you@example.com>"
    license: "MIT"
}

compiler {
    optimize: true
    debug: false
    target: "native"
}

paths {
    src: "./src"
    build: "./build"
    entry: "src/main.prox"
}

dependencies {
    http: "1.3.0"
    json: "1.1.0"
}

runtime {
    threads: 8
    memory_limit: "1GB"
}
```

---

## 🏗️ Architecture Overview

ProXPL follows a professional multi-phase compiler architecture designed for maintainability, extensibility, and performance.

```mermaid
graph LR
    A[Source Code .prox] --> B[Scanner/Lexer]
    B --> C[Parser]
    C --> D[AST]
    D --> E[Type Checker]
    E --> F[IR Generator]
    F --> G[SSA Optimizer]
    G --> H{Compilation Mode}
    H -->|Bytecode| I[Bytecode Generator]
    H -->|AOT| J[LLVM Backend]
    I --> K[Bytecode Chunk]
    J --> L[Native Binary]
    K --> M[Stack-Based VM]
    L --> N[Direct Execution]
    M --> O[Runtime Execution]
    N --> O
```

### Core Components

| Component | Location | Responsibility |
|-----------|----------|----------------|
| **Scanner/Lexer** | [`src/compiler/lexer/scanner.c`](src/compiler/lexer/scanner.c) | Tokenizes source code into lexical tokens |
| **Parser** | [`src/compiler/parser/parser.c`](src/compiler/parser/parser.c) | Builds Abstract Syntax Tree (AST) from tokens |
| **Type Checker** | [`src/compiler/type_checker.c`](src/compiler/type_checker.c) | Validates types and enforces type safety |
| **IR Generator** | [`src/compiler/ir_gen.c`](src/compiler/ir_gen.c) | Generates intermediate representation (SSA form) |
| **IR Optimizer** | [`src/compiler/ir_opt.c`](src/compiler/ir_opt.c) | Performs optimizations on SSA IR |
| **Bytecode Compiler** | [`src/compiler/bytecode_gen.c`](src/compiler/bytecode_gen.c) | Emits optimized bytecode instructions |
| **LLVM Backend** | [`src/compiler/backend_llvm.cpp`](src/compiler/backend_llvm.cpp) | Generates LLVM IR for AOT native compilation |
| **Virtual Machine** | [`src/runtime/vm.c`](src/runtime/vm.c) | Stack-based VM that executes bytecode |
| **Garbage Collector** | [`src/runtime/gc.c`](src/runtime/gc.c) | Mark-and-sweep GC for automatic memory management |
| **Memory Manager** | [`src/runtime/memory.c`](src/runtime/memory.c) | Low-level memory allocation and tracking |
| **Standard Library** | [`src/stdlib/`](src/stdlib/) | Native implementations of 75+ built-in functions |

### Compilation Pipeline

1. **Lexical Analysis**: Source code is tokenized into meaningful symbols
2. **Syntax Analysis**: Tokens are parsed into an Abstract Syntax Tree
3. **Semantic Analysis**: Type checking and semantic validation
4. **IR Generation**: AST is lowered to SSA-based intermediate representation
5. **Optimization**: IR optimizations (constant folding, dead code elimination, etc.)
6. **Code Generation**: 
   - **Bytecode Path**: Generate bytecode for VM execution
   - **Native Path**: Generate LLVM IR → native binary via LLVM
7. **Execution**: Run on the stack-based VM or execute native binary

---

## 📂 Project Structure

```text
ProXPL/
├── assets/                   # Project assets (icons, logos)
├── benchmarks/               # Performance benchmarking suite
├── docs/                     # Comprehensive documentation
│   ├── compiler/             # Compiler architecture & bytecode specs
│   ├── design/               # Core paradigm specifications (10 Pillars)
│   ├── language/             # Language grammar, spec, and syntax guides
│   ├── releases/             # Version release notes
│   ├── runtime/              # VM & GC internals
│   └── standard-library/     # Built-in module & API references
├── examples/                 # Example programs
│   ├── advanced/             # Advanced integrations
│   ├── algorithms/           # Algorithm examples
│   ├── basics/               # Basic scripts
│   └── ui_and_web/           # UI and web frameworks
├── extension/                # VS Code Extension source
├── include/                  # Public C/C++ header files
│   ├── ast.h                 # AST node definitions
│   ├── compiler.h            # Compiler interface
│   ├── gc.h                  # Garbage collector interface
│   └── vm.h                  # Virtual machine interface
├── runtime/                  # ASR (Autonomic Self-Healing) C++ runtime
├── scripts/                  # Build and utility scripts
├── src/                      # Compiler and VM source code
│   ├── cli/                  # Command-line interface tools
│   ├── compiler/             # Multi-phase compiler implementation
│   ├── prm/                  # ProX Repository Manager
│   ├── runtime/              # VM runtime execution core
│   ├── stdlib/               # Native standard library functions
│   └── vm/                   # Virtual machine and dispatch
├── std/                      # ProXPL standard library modules
├── tests/                    # Comprehensive test suite
│   ├── benchmarks/           # Script benchmarks
│   ├── integration/          # E2E integration tests
│   ├── iop/                  # Intent, Context, and ASR tests
│   ├── language/             # Core language feature tests
│   └── vm/                   # C/C++ runtime unit tests
├── tools/                    # Development tools
│   ├── bench/                # Benchmarking tools
│   └── lsp/                  # Language Server Protocol
├── CMakeLists.txt            # Build configuration
├── Makefile                  # Alternative build system
└── README.md                 # This file
```

---

## 📚 Documentation

Comprehensive documentation is available in the [`docs/`](docs/) directory:

- **[Documentation Hub](docs/README.md)**: Main entry point for all documentation.
- **[Getting Started](docs/getting-started/README.md)**: Installation, quickstart, and tutorials.
- **[Language Specification](docs/language/README.md)**: Grammar, syntax, and semantics.
- **[Standard Library Reference](docs/standard-library/README.md)**: Detailed documentation for 75+ built-in functions.
- **[Compiler Architecture](docs/compiler/README.md)**: Multi-phase compiler design, IR, and bytecode.
- **[Runtime & VM](docs/runtime/README.md)**: Stack-based VM, NaN-boxing, and garbage collection.
- **[Tooling & VS Code](docs/tooling/README.md)**: CLI tools, LSP, formatter, and editor integration.
- **[Package Manager (PRM)](docs/packages/README.md)**: ProX Repository Manager and registry.
- **[Design & Paradigms](docs/design/README.md)**: Multi-paradigm architecture and operational pillars.
- **[Release Notes](docs/releases/)**: Version history and upgrade guides.
- **[Contributing Guide](docs/contributing/README.md)**: Guidelines, standards, and testing.

---


---

## 🧪 Testing

Run the comprehensive test suite:

```bash
# Build with tests enabled
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=ON
cmake --build build

# Run all 54 registered CTest tests
ctest --test-dir build --output-on-failure

# Run specific VM unit test binaries
./build/tests/bytecode_tests
./build/tests/test_opcode_roundtrip
./build/tests/test_opcode_values
```

---

## 🚀 Performance

ProXPL is designed for high performance through multiple optimization layers:

- **Zero-cost abstractions**: High-level features compile to efficient low-level code
- **SSA-based optimizations**: Constant folding, dead code elimination, common subexpression elimination
- **Bytecode JIT potential**: Foundation for future JIT compilation
- **LLVM backend**: Leverages industry-standard optimizer for native performance
- **Efficient GC**: Mark-and-sweep with tri-color marking (planned)

See [BENCHMARKS.md](BENCHMARKS.md) for detailed performance comparisons.

---

## 🗺️ Roadmap

- **v0.5.0 (Alpha)**: Core language features (variables, functions, control flow). ✅
- **v0.8.0**: Advanced memory management, closures, upvalues. ✅
- **v0.9.0**: Standard Library (fs, time, gc), IO improvements. ✅
- **v1.0.0**:
  - **Object-Oriented Programming**: Classes, Methods, Inheritance, Properties. ✅
  - **Keywords**: `class`, `new`, `this`, `extends`, `interface`. ✅
  - **Runtime**: Optimized VM with Object Support. ✅

- **v1.6.3**:
  - **WebAssembly Target**: Full Wasm compilation target (`proxpl build --target wasm`) with JS glue code and `prm serve --wasm`. ✅
  - **String Templates**: Backtick-delimited template literals (`` `Hello, ${name}!` ``) with `${expr}` interpolation. ✅
  - **Operator Overloading**: Custom operator methods (`+ - * / % @ == != < > <= >= [] []= () - !`) with inheritance. ✅
  - **Closures v2**: Escape analysis, zero-allocation stack execution, and loop variable capture safety. ✅
  - **ProXPL Formatter**: Official `prox fmt` code formatter with `.proxfmt.pxcf` support. ✅
  - **Enhanced Diagnostics**: Compiler error codes (`E0412`, `E0308`), caret indicators, and typo suggestions. ✅

- **v1.6.4**:
  - **Channels & Structured Concurrency**: Task groups, buffered/unbuffered channels, and cancellation. ✅
  - **Actor Model**: Lightweight actor messaging with `actor`, `receive`, `!`, and `?`. ✅
  - **Database Connectivity**: Unified `std.db` driver interface with connection pooling. ✅
  - **Serialization**: Standardized `std.encoding` (JSON, TOML, CSV, Base64). ✅
  - **LSP v2**: Semantic tokens, code actions, rename, and references. ✅
  - **Compile-Time Evaluation**: `comptime` function and expression evaluation. ✅

- **v1.7.0 (Current - Verified Core)**:
  - **Bytecode Verifier**: Decode + CFG dataflow verification of every loaded chunk (opcode legality, bounds, jump alignment, stack-depth consistency) with a `PROXPL_NO_VERIFY=1` escape hatch. ✅
  - **Wired Static Typing**: `checkTypes` now runs in the CLI, `interpretAST`, and module imports; numeric literals are typed INT/FLOAT by spelling; return annotations are enforced. ✅
  - **Per-VM Garbage Collection**: Collector state, byte accounting, and root marking are strictly per-VM instance (issue #39), with a two-instance regression test. ✅
  - **FFI & Native Interop**: Full-width pointer returns by default (`PROXPL_FFI_DOUBLE_RETURN=1` opt-in), shell-free `process.exec_file`/`exec_output`, collections `sort` and O(1) `Queue`, string escape processing, IR scope fixes, and CMake builds without LLVM. ✅
  - **Comprehensions & Safe Navigation**: List comprehensions in any expression position, `?.`/`??` with nil-only short-circuiting, string character indexing, `Collections.sum/min/max/zip/enumerate`. ✅

- **v1.6.5 (Previous - Hardened Core)**:
  - **Compiler, VM & GC Hardening**: Comprehensive bug-fix sweep across scanner, parser, type checker, IR/bytecode/LLVM/Wasm backends, NaN-boxed VM execution, and tri-color GC. ✅
  - **Stdlib, FFI & PRM Reliability**: Memory safety, bounds checks, cross-platform path/process handling, and error reporting fixes across native modules and PRM. ✅
  - **Unified Version Reporting**: Centralized `PROXPL_VERSION_STRING` across `proxpl`, `prm`, `version()`, REPL banner, Wasm glue, and package manifests. ✅
  - **Test Infrastructure**: Full 54/54 CTest test suite passing with cross-platform stdin/path guards. ✅

### Future Roadmap (2026–2028)
- 📋 **v1.8.0** — ProX Studio Alpha, PRM Registry, Testing Framework, Macros (see [FEATURE_STATUS.md](FEATURE_STATUS.md)).
- 📋 **[v1.9.0](docs/releases/v1.9.0.md)** — Distributed Runtime Scaling, Cross-Compilation, Embedded API, Security Hardening.
- 🚀 **[v2.0.0](docs/releases/v2.0.0.md)** — Self-Hosting Compiler, JIT Compiler, Effect System, Production Stable.

## 📝 Recent Changes (v1.7.0)

- **Actors, Channels, Enums, Match**: Synchronous `!`/`?` actor messaging with catchable unhandled-message errors, `spawn` syntax, capacity-bounded channels (`Channel(cap)` + `chan_close`), `enum` constants, and `match` desugared to `switch`.
- **Comprehensions, Safe Navigation & Coalescing**: List comprehensions (`[x * x for x in xs if x > 1]`) over lists, tensors, and strings; `?.` safe navigation and `??` null coalescing with nil-only short-circuiting; string indexing (`s[i]`).
- **Class Field Initializers**: `let y = 42;` in a class body now initializes the field at construction instead of being silently dropped.
- **CLI & REPL**: `prox --help` shows real usage; `prox inspect --ir` dumps real SSA IR; `--check` validates without running; the REPL supports multi-line input, auto-semicolons, and echoes expression results; collections print recursively.
- **PRM**: `prox prm <cmd>` with real test/clean/watch/install/remove/update/outdated/audit and lockfiles.
- **Robustness**: Fuzz-found parser crashes/hang (inputs `=`, `[`, `enum""`) fixed, plus an optimizer uninitialized-flag UB fix.
- See [v1.7.0 Release Notes](docs/releases/v1.7.0.md) and the full [CHANGELOG.md](CHANGELOG.md) for more details.

- **Bytecode Verifier & Stack Hardening**: Every chunk is verified before execution; VM push/pop failures are recoverable errors instead of aborts.
- **Static Typing Wired End-to-End**: Type checking gates the CLI (exit 65), AST interpretation, and `use` imports; literals typed INT/FLOAT by spelling and wholeness.
- **Per-VM GC (issue #39)**: `reallocate`/`markObject` take the owning VM; two VM instances no longer share collector state.
- **Polish**: String escapes in both compilers, `OP_USE` module binding fix (all `std.lib` wrappers run standalone), IR block scoping (issue #41), FFI pointer-width returns, shell-free process exec, CMake without LLVM.

## 📝 Recent Changes (v1.6.5)

- **Repository-Wide Stability & Bugfix Sweep**: Fixed critical compiler, VM, GC, stdlib, FFI, PRM, and LSP/DAP defects across 100+ files.
- **Unified Versioning (`1.6.5` — "Hardened Core")**: Wired `PROXPL_VERSION_STRING` from `include/prox/version.h` directly into CLI/REPL/PRM/`version()`/Wasm outputs and bumped manifests (`package.json`, `setup.iss`).
- **54/54 CTest Verification**: Hardened unit and integration tests and fixed stale links and build guides across documentation.
- See [v1.6.5 Release Notes](docs/releases/v1.6.5.md) and the full [CHANGELOG.md](CHANGELOG.md) for more details.

## 🛠️ Contributing

We warmly welcome contributions! ProXPL is an excellent project for learning compiler design, language implementation, and systems programming.

### How to Contribute

1. **Fork** the repository
2. Create a feature branch (`git checkout -b feature/amazing-feature`)
3. Follow the [Coding Standards](CODING_STANDARD.md)
4. Write tests for new features
5. Commit your changes (`git commit -m 'Add amazing feature'`)
6. Push to the branch (`git push origin feature/amazing-feature`)
7. Open a **Pull Request**

### Areas for Contribution

- 🐛 Bug fixes and stability improvements
- ✨ New standard library functions
- 📝 Documentation and tutorials
- 🧪 Test coverage expansion
- ⚡ Performance optimizations
- 🎨 IDE and editor plugins
- 📦 Community packages

Please read [CONTRIBUTING.md](CONTRIBUTING.md) for detailed guidelines and [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) for community standards.

---

## 📄 License

This project is licensed under the ProXPL Professional License - see the [LICENSE](LICENSE) file for details.

---

<p align="center">
  <b>Built with ❤️ by the ProXPL Community</b><br>
  <i>Making programming easy, accessible and enjoyable</i>
</p>

<p align="center">
  <sub>ProXPL - A Modern Programming Language for the Future</sub>
</p>

