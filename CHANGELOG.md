# ProXPL Changelog

All notable changes to the ProXPL programming language will be documented in this file.

## [1.7.0] - 2027-01-01
### Added
- **Bytecode Verifier**: Decode pass (opcode legality, truncation, constant bounds, jump alignment, tensor/upvalue limits, handler ranges) plus CFG dataflow stack-depth propagation, run before execution in `interpret`, `interpretChunk`, `interpretAST`, and `OP_USE`. `PROXPL_NO_VERIFY=1` disables it. New `tests/vm/verifier_test.c` (18 checks).
- **Static Type Checking Wiring**: `checkTypes` now gates the CLI (exit 65), `interpretAST` (refuses ill-typed programs), and module imports (`OP_USE` step 3b). Return annotations are matched (numeric kinds interchangeable by design), call arity/argument types are enforced, and methods no longer register as bare symbols (`suppressNextFuncDefine`). New `tests/vm/type_checker_test.c` (26 checks; upstream issue #40).
- **Numeric Literal Typing**: Integer-spelled whole literals are `INT`; decimal/exponent spellings (`0.0`, `1e3`) and fractional values are `FLOAT` (parser records spelling in `LiteralExpr.isFloatLiteral`). Arithmetic promotion and INT→FLOAT widening already existed in the checker and now apply to literals.
- **Per-VM Garbage Collection (upstream issue #39)**: `reallocate()`, `markObject()`/`markValue()`, and `markTable()` take the owning `VM*`; collector state (gray stack, byte accounting, next-GC threshold, re-entrancy guard) lives on the VM struct; `collectGarbage(pvm)` sweeps only that VM. Allocation macros (`ALLOCATE`/`GROW_ARRAY`/`FREE_ARRAY`/`FREE`) take the VM as first argument. New `tests/vm/gc_instance_test.c` (14 checks): two-instance accounting, collect-one-leaves-other-unaffected, stack/global roots, interleaved stress. Documented residual: `object.c` convenience constructors and `chunk.c` buffers still account to the global VM (see `gc.h`).
- **FFI**: Union argument storage, full-width pointer returns by default, and `PROXPL_FFI_DOUBLE_RETURN=1` opt-in for double returns *and* argument marshalling (process-wide). New runtime test `tests/misc/ffi_test.prox` (auto-skipped in stub builds).
- **Standard Library**: `collections.sort` for lists and tensors, O(1) `Queue` dequeue, shell-free `process.exec_file`/`exec_output` (fork+execvp / CreateProcessA; exit code or captured stdout, never a shell).
- **Actors**: Synchronous `!`/`?` message passing (`OP_ACTOR_SEND`/`OP_ACTOR_REQUEST`) with `receive` handlers matched by tag, by payload type, then wildcard. Unhandled messages raise catchable exceptions; `spawn expr` parses and evaluates its operand (actor construction is already immediate; there is no fiber/scheduler).
- **Enums & Match**: `enum` declarations desugar to static class constants (auto-numbering with explicit numeric overrides); `match` statements desugar to `switch` with equality patterns and `_` wildcard. Binder patterns and match-as-expression are documented limitations.
- **Channels**: `Channel(capacity)` buffered queues with `!` send / `?` receive, `chan_close`/`chan_len`, and `len()` support. Full/empty synchronous operations fail loudly and catchably instead of blocking.
- **Dictionary Dot Access**: `d.key` reads `d["key"]` and `d.key = v` writes it (missing keys read as `null`, matching subscript semantics).
- **Enum Negative Values**: explicit negative integer literals (`None = -1`, `-(5)`) set the member value and resume auto-numbering at value+1.
- **StringBuilder** (`use std.lib.str;`): amortized string building over a growable native buffer — the replacement for quadratic `s = s + chunk` loops (measured: 20k appends ~270 ms → ~7 ms).
- **Class Field Initializers**: `let y = expr;` in a class body now runs in `init` (synthesized when none is declared, otherwise prepended). Fields without initializers keep the previous unset semantics.
- **CLI**: `prox --help` prints real compiler usage; `prox inspect --ir`/`--optimized-ir` dump real SSA IR (with constant folding and dead-code elimination); honest `--ast`/`--llvm` messages. `prox --check` validates without executing (0/65/74), including `prox run --check <file>`.
- **Printing & REPL**: Collections print recursively (`[1, "a", [2]]`); the REPL handles multi-line input with `...` continuations, auto-semicolons, and echoes bare expression results.
- **PRM**: `prox prm <cmd>` dispatch with real `test`/`clean`/`watch`/`install`/`remove`/`list`/`update`/`outdated`/`audit`/`config`/`cache`/`link`/`unlink`/`exec`/`why`, plus a lockfile created on install and refreshed on update.
- **List Comprehensions**: `[value for var in iterable if cond]` over lists, tensors, and strings (by character), usable in any expression position with a comprehension-scoped loop variable (parser desugaring to an immediately-invoked lambda). New `tests/language/test_comprehensions.prox`.
- **Safe Navigation & Coalescing**: `?.` property/index/method access that yields `null` on a null receiver without evaluating the access or its arguments, and `??` null coalescing that falls back only on `null` (`0`/`""`/`false` pass through). Two new opcodes (`OP_JUMP_IF_NIL`/`OP_JUMP_IF_NOT_NIL`) carry verifier stack effects. New `tests/language/test_safe_navigation.prox`.
- **String Indexing**: `s[i]` returns the one-character string at position `i` with bounds/type checks and catchable errors.
- **Collections Helpers**: `Collections.sum` (native delegation, now tensor-aware), `min`, `max`, `zip`, and `enumerate` in `std.lib.collections`. New `tests/integration/test_collections_helpers.prox`.

### Fixed
- **VM Stack Safety**: Recoverable push/pop overflow/underflow errors and bounds-checked peek replace aborts (`tests/vm/vm_stack_test.c`, 14 checks).
- **Module Imports**: `OP_USE` binds only module values (`IS_MODULE` guard); all 16 `std.lib` wrappers now work standalone.
- **String Escapes**: Both the AST parser and the bytecode compiler process `\n`, `\t`, `\"`, `\\` etc.; unknown escapes are preserved verbatim.
- **IR Generator (upstream issue #41)**: Branch/loop bodies save and restore scope; full `for` lowering (`tests/compiler/ir_scope_test.c`, 8 checks).
- **Build**: Parallel-make stamp race, `-std=c99` feature macros, `S_ISDIR()` portability, libffi auto-detection; CMake builds without LLVM by default (`-DPROX_REQUIRE_LLVM=ON` restores the hard requirement), conditional `z`/`tinfo`, `libm` linked on tests, pthread/dl propagated publicly.
- **Parser Robustness**: Fuzz-found crashes on malformed input (`=`, `[` alone) and hangs on `enum""` fixed; `primary()` can no longer return NULL. New `tests/language/test_parser_robustness.prox` locks this in via subprocess fixtures.
- **Optimizer UB**: Folded literals now propagate the `isFloatLiteral` spelling flag (was uninitialized memory read by the type checker under UBSan).
- **Foreign-Handle Finalizers**: `ObjForeign` conflated the callable slot with the destructor slot and forced `finalizer` to NULL, so net socket handles and buffer payloads were never released; the constructor now takes independent function/finalizer parameters (FFI keeps a NULL finalizer).
- **`switch` Parser Hang**: malformed switch bodies (e.g. `switch case=>""`) looped forever; case/default body loops now carry progress guards. Found by fuzzing; regression fixture added.
- **PRM Test Exit Code**: `prox prm test` now exits 1 when any test fails (was always 0).
- **Ragged Nested Literals**: `[[1, 2], [3]]` was promoted to a tensor by shape guessing and rejected as ragged; such literals are now ordinary lists (uniform nested literals remain tensors).
- **Template Literals**: a template made of one interpolation (`${1 + 2}`) returned the raw value instead of a string, and interpolating a tensor took the tensor-arithmetic path; parts are now stringified via `to_string` and the result is always a string.
- **Typed Actor Handlers**: `receive(msg: string)` was unreachable because typed dispatch skipped string payloads as tags; string-typed handlers now fire when no named handler matches (named handlers still win). New `tests/concurrency_test.prox` covers actor/channel pipelines end to end.

### Changed
- Project version bumped to `1.7.0` ("Verified Core") across `include/prox/version.h`, `include/common.h`, `setup.iss`, `extension/`, `extension/server/`, and `src/cli/`. CMake derives its project version from `version.h`.
- Test totals: script suite 75 passed / 0 failed / 1 skipped (76 total); CTest 82/82 green, including the verifier, type-checker, VM-stack, IR-scope, GC-instance, comprehension, safe-navigation, template-string, collections-helper, print-value, and REPL transcript tests.

## [1.6.5] - 2026-12-11
### Added
- **Unified Runtime Version Reporting**: Wired `PROXPL_VERSION_STRING` (`include/prox/version.h`) directly into the `proxpl` REPL banner, `prm --version` / `prm help`, `tools/prm_main.c`, standard library `version()`, and WebAssembly glue/HTML output.
- **Release Documentation**: Added [docs/releases/v1.6.5.md](docs/releases/v1.6.5.md) and refreshed root, compiler, runtime, stdlib, contributing, and guide documentation.

### Fixed
- **Compiler & Frontend**: Resolved bounds, lifetime, error recovery, and codegen bugs across the scanner, parser, AST, type checker, IR generator/optimizer, bytecode generator, LLVM backend, formatter, and Wasm target.
- **VM, GC & Runtime**: Fixed stack/frame safety, opcode dispatch edge cases, GC marking/sweeping, object/table lifecycle, FFI marshalling, and ASR exception handling issues.
- **Standard Library & PRM**: Fixed buffer safety, path/process edge cases, math/string/collection/JSON/crypto/network/time/UI module bugs, and PRM command/manifest validation.
- **Test Suite & Build**: Fixed CMake/CTest test execution across Windows and Unix, bringing all **54/54 CTest tests** to pass cleanly.

### Changed
- Project version bumped to `1.6.5` ("Hardened Core") across `include/prox/version.h`, `include/common.h`, `CMakeLists.txt`, `setup.iss`, `extension/`, `extension/server/`, and `src/cli/`.

## [1.6.4] - 2027-07-20
### Added
- **Channels & Structured Concurrency**: First-class asynchronous communication channels with `task.group`, `task.spawn`, and cooperative cancellation.
- **Actor Model**: Lightweight message-passing actor concurrency model with `actor`, `receive`, `!`, and `?` operators.
- **Database Connectivity (`std.db`)**: Universal database driver interface with connection pooling and support for SQLite, PostgreSQL, MySQL, and Redis.
- **Serialization (`std.encoding`)**: Standardized serialization modules for JSON, TOML, CSV, and Base64.
- **LSP v2**: Semantic highlighting, find references, rename symbol, inlay hints, and code actions in the Language Server.
- **Compile-Time Evaluation (`comptime`)**: Compile-time constant expressions and compile-time function execution.

### Changed
- Project version bumped to 1.6.4 ("Concurrency Core") across all build configurations and manifests.
- Keywords `actor`, `receive`, and `comptime` are now reserved.

## [1.6.3] - 2027-04-15
### Added
- **WebAssembly Target**: Full WebAssembly (.wasm) compiler backend with JS glue code generation and `prm serve --wasm`.
- **Standard Web Libraries**: Added `std.web.dom`, `std.web.event`, `std.web.http`, and `std.web.canvas`.
- **String Templates**: Backtick-delimited template literals (`` `Hello, ${name}!` ``) with expression interpolation, multiline templates, and `\${` escaping.
- **Operator Overloading**: Support for `+ - * / % @ == != < > <= >= [] []= () - !` methods in user classes with inheritance.
- **Closures v2 & Escape Analysis**: Detection of non-escaping closures for zero-heap stack execution, upvalue deduplication, and loop variable capture safety.
- **Code Formatter (`prox fmt`)**: Official syntax-aware code formatter supporting `.proxfmt.pxcf` configurations and `--check` mode.
- **Enhanced Diagnostics**: Structured error codes (`E0412`, `E0308`), caret pointers, snippets, and Levenshtein typo suggestions (`Did you mean 'name'?`).

### Changed
- Backtick (`` ` ``) is now reserved for string template literals.
- `operator` is now a reserved keyword.
- Project version bumped to 1.6.3 ("Wasm World") across all build configurations and manifests.

## [1.6.2] - 2026-08-13
### Changed
- IR optimization and backend improvements to remove unnecessary object generation.
- Reduced language binary size.


## [1.6.0] - 2026-08-08
### Added
- **Intent-Oriented Programming**: Full bytecode generation and VM opcode dispatch for `intent` and `resolver` paradigms.
- **Context-Aware Polymorphism**: Static type validation and dynamic VM scoping for `context`, `layer`, and `activate` mechanisms.
- **Autonomic Self-Healing (ASR)**: Operational `resilient` exception handling mapped natively onto the VM's `setjmp`/`longjmp` infrastructure.
- Added extensive performance benchmarks for intents, context switches, and ASR recovery.
- Added comprehensive testing scripts for validation of these core pillars.

### Changed
- `activate` statement now requires a scoped block.
- `intent` declarations now require a trailing semicolon.
- Project version bumped to 1.6.0 across all relevant compiler configurations.
## [1.5.0] - 2026-07-31
### Added
- Added parsing for generic parameters and trait constraints in functions and classes.
- Implemented trait resolution in the Type Checker.
- The Type Checker now enforces that classes implement all required methods for the traits they adopt.
- The compiler now verifies that generic trait bounds reference valid, known traits.

## [1.4.0] - 2026-07-30
### Added
- Integration of `mimalloc` memory allocator for optimized runtime performance.
- SwissTable dictionary optimizations using `ctrl` bytes for linear probing.
- Zero-cost stack unwinding for Autonomous Self-Healing (ASR) resilient blocks using `ExceptionHandlerTable`.
- LLVM PassManager configured for O3 (Vectorization and Inlining) and Tail-Call Optimization (TCO).

### Changed
- Project versions bumped to 1.4.0 across CLI, extensions, CMake, and installers.

For older releases, see the `releases/` directory.
