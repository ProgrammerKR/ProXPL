# ProXPL C Implementation Makefile
# Complete build system for the C-based ProXPL interpreter

CC = gcc
CFLAGS = -Wall -Wextra -Wno-unused-parameter -Wpedantic -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Iinclude -Isrc -Isrc/pxcf/include -Isrc/pxcf/src
LDFLAGS = -lm

# LibFFI (src/runtime/ffi_bridge.c): auto-detected like CMake. When
# ffi.h is available, the FFI bridge is compiled against libffi;
# otherwise callForeign() is a stub that reports FFI as unavailable
# (the script runner detects the stub string and skips ffi_test).
# Override with PROX_NO_LIBFFI=1 to force the stub build.
ifeq ($(PROX_NO_LIBFFI),)
  ifneq ($(shell printf '#include <ffi.h>\nint main(void){return 0;}' | $(CC) -x c - -lffi -o /dev/null >/dev/null 2>&1 && echo yes),)
    CFLAGS += -DUSE_LIBFFI
    LDFLAGS += -lffi
  endif
endif
TARGET = prox
SRCDIR = .
INCDIR = include
OBJDIR = build/obj

# All source files (matching CMakeLists core sources)
# NOTE: src/protos/vm_register.c is a standalone prototype with its own main();
# it is deliberately excluded or the interpreter link fails with duplicate main.
SOURCES = src/main.c \
          src/proxpl_api.c \
          src/pxcf/src/error.c \
          src/pxcf/src/lexer.c \
          src/pxcf/src/parser.c \
          src/pxcf/src/pxcf.c \
          src/pxcf/src/serializer.c \
          src/pxcf/src/value.c \
          src/compiler/lexer/scanner.c \
          src/compiler/parser/parser.c \
          src/compiler/parser/ast.c \
          src/compiler/type_checker.c \
          src/compiler/bytecode_gen.c \
          src/compiler/comptime.c \
          src/compiler/escape_analysis.c \
          src/compiler/formatter.c \
          src/compiler/importer.c \
          src/compiler/ir.c \
          src/compiler/ir_gen.c \
          src/compiler/ir_opt.c \
          src/compiler/optimizer.c \
          src/compiler/transpiler_ui.c \
          src/compiler/wasm_gen.c \
          src/prm/builder.c \
          src/prm/manifest.c \
          src/prm/commands/cmd_core.c \
          src/runtime/vm.c \
          src/runtime/chunk.c \
          src/runtime/compiler.c \
          src/runtime/debug.c \
          src/runtime/ffi_bridge.c \
          src/runtime/gc.c \
          src/runtime/llvm_runtime.c \
          src/runtime/memory.c \
          src/runtime/object.c \
          src/runtime/scheduler.c \
          src/runtime/supervisor.c \
          src/runtime/table.c \
          src/runtime/value.c \
          src/runtime/vm_helpers.c \
          src/stdlib/buffer_native.c \
          src/stdlib/collections_native.c \
          src/stdlib/convert_native.c \
          src/stdlib/core_native.c \
          src/stdlib/db_native.c \
          src/stdlib/encoding_native.c \
          src/stdlib/fs_native.c \
          src/stdlib/gc_native.c \
          src/stdlib/hash_native.c \
          src/stdlib/io_native.c \
          src/stdlib/json_native.c \
          src/stdlib/math_native.c \
          src/stdlib/net_native.c \
          src/stdlib/os_native.c \
          src/stdlib/path_native.c \
          src/stdlib/process_native.c \
          src/stdlib/pxcf_bridge.c \
          src/stdlib/stdlib_core.c \
          src/stdlib/string_native.c \
          src/stdlib/system_native.c \
          src/stdlib/sys_native.c \
          src/stdlib/time_native.c \
          src/stdlib/reflect_native.c \
          src/utils/error_report.c \
          src/utils/file_utils.c \
          src/utils/md5.c \
          src/utils/sha256.c \
          src/vm/bytecode.c \
          src/vm/disasm.c \
          src/vm/verifier.c \
          src/vm/vm_core_opt.c \
          src/vm/vm_dispatch.c

# Object files
OBJECTS = $(patsubst %.c,$(OBJDIR)/%.o,$(SOURCES))

# Default target
all: $(TARGET)

# Create object directory structure
$(OBJDIR):
	@mkdir -p $(OBJDIR)

$(OBJDIR)/.stamp: $(OBJDIR)
	@touch $(OBJDIR)/.stamp

# Link the executable
$(TARGET): $(OBJDIR) $(OBJDIR)/.stamp $(OBJECTS)
	$(CC) $(OBJECTS) -o $(TARGET) $(LDFLAGS)
	@echo "Build complete: $(TARGET)"

# Compile source files
# Every object depends on every project header: struct/enum layout
# changes (e.g. adding a StmtType or a field to ObjResolver) must
# rebuild ALL objects. Without this, stale objects silently
# misinterpret shared structures (observed: phantom UI-transpiler
# misfires after an enum insertion, because main.o still used the
# old StmtType numbering). Coarse but correct; header edits are rare.
HEADERS := $(wildcard include/*.h) $(wildcard src/*.h) $(wildcard src/*/*.h) $(wildcard src/*/*/*.h)
$(OBJDIR)/%.o: $(SRCDIR)/%.c $(HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Clean build artifacts
clean:
	rm -rf $(OBJDIR) $(TARGET) $(TARGET).exe
	@echo "Clean complete"

# Rebuild from scratch
rebuild: clean all

# Run the interpreter (REPL mode)
repl: $(TARGET)
	./$(TARGET)

# Run a test file
test: $(TARGET)
	@if [ -f examples/hello.prox ]; then \
		./$(TARGET) examples/hello.prox; \
	elif [ -f tests/language/test_basic.prox ]; then \
		./$(TARGET) tests/language/test_basic.prox; \
	else \
		echo "Error: No test file found."; \
		exit 1; \
	fi

# Show help
help:
	@echo "ProXPL C Implementation - Makefile"
	@echo "Targets:"
	@echo "  all      - Build the interpreter (default)"
	@echo "  clean    - Remove build artifacts"
	@echo "  rebuild  - Clean and rebuild"
	@echo "  repl     - Run in REPL mode"
	@echo "  test     - Run test example"
	@echo "  help     - Show this help"

.PHONY: all clean rebuild repl test help
