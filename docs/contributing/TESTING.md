# Testing Guide

How to write and run tests for ProXPL.

## Running Tests

```bash
# Build with tests enabled
cmake -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=ON ..
make

# Run all 54 CTest suites
ctest --output-on-failure

# Run specific C VM unit tests
./build/tests/bytecode_tests
./build/tests/test_opcode_roundtrip
./build/tests/test_opcode_values
```

## Test Categories

| Category | Location | Description |
|----------|----------|-------------|
| Language | `tests/language/` | Core language feature tests |
| Integration | `tests/integration/` | E2E integration & stdlib tests |
| VM | `tests/vm/` | Runtime C unit tests |
| IOP | `tests/iop/` | Intent, Context, ASR tests |
| Repro | `tests/repro/` | Regression reproduction suites |
| Misc & Root | `tests/misc/`, `tests/*.prox` | Feature & language regression scripts |

## Writing Tests

### ProXPL Test Files

```javascript
// tests/language/test_functions.prox
func test_fibonacci() {
    assert(fib(10) == 55, "fibonacci(10) should be 55");
}
```

### C/C++ Unit Tests

```c
void test_lexer_numbers() {
    Scanner scanner;
    initScanner(&scanner, "42 3.14");
    Token t1 = nextToken(&scanner);
    assert(t1.type == TOKEN_NUMBER);
}
```

---

**Status**: Stable
