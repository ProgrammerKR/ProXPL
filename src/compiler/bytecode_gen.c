#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../include/ast.h"
#include "../../include/bytecode.h"
#include "../../include/common.h"
#include "../../include/value.h"
#include "../../include/object.h"
#include "../../include/vm.h"
#include <stddef.h> 

extern Value evaluateComptime(StmtList* statements);

// --- Compiler & Scope Types ---

typedef struct {
    const char* name;
    int depth;
    bool isCaptured;
} Local;

typedef enum {
    COMP_FUNCTION,
    COMP_SCRIPT
} CompFunctionType;

typedef struct Loop {
    struct Loop* enclosing;
    int startIp;
    int continueIp;
    int scopeDepth;
    int localCountAtEntry;
    int* breakJumps;
    int breakCount;
    int breakCapacity;
    bool isSwitch;
} Loop;

typedef struct {
    uint8_t index;
    bool isLocal;
} Upvalue;

typedef struct Compiler {
    struct Compiler* enclosing;
    ObjFunction* function;
    CompFunctionType type;

    bool isMethod;

    Local locals[256];
    int localCount;
    int scopeDepth;
    
    Upvalue upvalues[256];
    
    Loop* loop;
} Compiler;

typedef struct {
    Compiler* compiler;
    Chunk* chunk; 
    bool hadError;
    // >0 while generating statements inside a STMT_CONTEXT_DECL
    // body: layers there register into the context below them on
    // the stack; at depth 0 a layer is top-level and binds its
    // name as a global instead.
    int contextDepth;
    // REPL only: emit OP_PRINT instead of OP_POP for top-level
    // expression statements so bare expressions echo their value.
    bool exprAsPrint;
} BytecodeGen;

// --- Forward Declarations ---

static void genExpr(BytecodeGen* gen, Expr* expr);
static void genStmt(BytecodeGen* gen, Stmt* stmt);
static void genFunction(BytecodeGen* gen, Stmt* stmt, bool defineVar);
static void genFunctionWithRole(BytecodeGen* gen, Stmt* stmt, bool defineVar, bool isMethod);
static void emitTensorConstruction(BytecodeGen* gen, Expr* expr);

// --- Helpers ---

static void initCompiler(BytecodeGen* gen, Compiler* compiler, CompFunctionType type) {
    compiler->enclosing = gen->compiler;
    compiler->function = NULL;
    compiler->type = type;
    compiler->isMethod = false;
    compiler->localCount = 0;
    compiler->scopeDepth = 0;
    compiler->loop = NULL;
    
    // New function object
    compiler->function = newFunction();
    gen->compiler = compiler;
    gen->chunk = &compiler->function->chunk;

    // Reserve stack slot 0 for local use (or 'this')
    Local* local = &compiler->locals[compiler->localCount++];
    local->depth = 0;
    local->name = ""; // Internal usage
    local->isCaptured = false;
}

static ObjFunction* endCompiler(BytecodeGen* gen, bool isInit) {
    // Emit return
    if (isInit) {
        writeChunk(gen->chunk, OP_GET_LOCAL, 0); 
        writeChunk(gen->chunk, 0, 0);
    } else {
        writeChunk(gen->chunk, OP_NIL, 0); 
    }
    writeChunk(gen->chunk, OP_RETURN, 0);
    
    ObjFunction* function = gen->compiler->function;
    
    // Pop compiler
    gen->compiler = gen->compiler->enclosing;
    if (gen->compiler != NULL) {
        gen->chunk = &gen->compiler->function->chunk;
    } else {
        gen->chunk = NULL; 
    }
    
    return function;
}

static void beginScope(BytecodeGen* gen) {
    gen->compiler->scopeDepth++;
}

static void endScope(BytecodeGen* gen) {
    gen->compiler->scopeDepth--;
    // Pop or close captured locals
    while (gen->compiler->localCount > 0 &&
           gen->compiler->locals[gen->compiler->localCount - 1].depth > gen->compiler->scopeDepth) {
        if (gen->compiler->locals[gen->compiler->localCount - 1].isCaptured) {
            writeChunk(gen->chunk, OP_CLOSE_UPVALUE, 0);
        } else {
            writeChunk(gen->chunk, OP_POP, 0);
        }
        gen->compiler->localCount--;
    }
}

static int resolveLocal(BytecodeGen* gen, const char* name) {
    for (int i = gen->compiler->localCount - 1; i >= 0; i--) {
        Local* local = &gen->compiler->locals[i];
        if (strcmp(name, local->name) == 0) {
            return i;
        }
    }
    return -1;
}

static int addUpvalue(BytecodeGen* gen, Compiler* compiler, uint8_t index, bool isLocal) {
    int upvalueCount = compiler->function->upvalueCount;
    // Deduplicate shared upvalues where safe
    for (int i = 0; i < upvalueCount; i++) {
        Upvalue* upvalue = &compiler->upvalues[i];
        if (upvalue->index == index && upvalue->isLocal == isLocal) {
            return i;
        }
    }

    if (upvalueCount >= 256) {
        fprintf(stderr, "Too many closure variables in function.\n");
        gen->hadError = true;
        return 0;
    }

    compiler->upvalues[upvalueCount].isLocal = isLocal;
    compiler->upvalues[upvalueCount].index = index;
    return compiler->function->upvalueCount++;
}

static int resolveUpvalue(BytecodeGen* gen, Compiler* compiler, const char* name) {
    if (compiler == NULL || compiler->enclosing == NULL) return -1;

    for (int i = compiler->enclosing->localCount - 1; i >= 0; i--) {
        if (strcmp(name, compiler->enclosing->locals[i].name) == 0) {
            compiler->enclosing->locals[i].isCaptured = true;
            return addUpvalue(gen, compiler, (uint8_t)i, true);
        }
    }

    int upvalue = resolveUpvalue(gen, compiler->enclosing, name);
    if (upvalue != -1) {
        return addUpvalue(gen, compiler, (uint8_t)upvalue, false);
    }

    return -1;
}

static void addLocal(BytecodeGen* gen, const char* name) {
    if (gen->hadError) return;
    if (gen->compiler->localCount >= 256) {
        fprintf(stderr, "Too many local variables.\n");
        gen->hadError = true;
        return;
    }
    Local* local = &gen->compiler->locals[gen->compiler->localCount++];
    local->name = name;
    local->depth = gen->compiler->scopeDepth;
    local->isCaptured = false;
}

// Emit a constant-pool index operand for a single-byte-index
// opcode (`shortOp`), upgrading to its long twin (`longOp`)
// with a 3-byte little-endian index when the pool index exceeds
// 255. This lifts the old 256-constants-per-chunk ceiling for
// every name/closure-operand opcode (OP_DEFINE_GLOBAL and
// friends), matching OP_CONSTANT_LONG's 24-bit capacity.
static int emitConstOpIdx(BytecodeGen* gen, OpCode shortOp, OpCode longOp,
                          int constant, int line) {
    if (gen->hadError) return -1;
    if (constant > 0xffffff) {
        fprintf(stderr, "Error at line %d: Constant pool exceeded 24-bit limit.\n", line);
        gen->hadError = true;
        return -1;
    }
    if (constant > 255) {
        writeChunk(gen->chunk, (uint8_t)longOp, line);
        writeChunk(gen->chunk, constant & 0xff, line);
        writeChunk(gen->chunk, (constant >> 8) & 0xff, line);
        writeChunk(gen->chunk, (constant >> 16) & 0xff, line);
    } else {
        writeChunk(gen->chunk, (uint8_t)shortOp, line);
        writeChunk(gen->chunk, (uint8_t)constant, line);
    }
    return constant;
}

// Add `value` to the constant pool and emit it as an operand
// for `shortOp`/`longOp` (see emitConstOpIdx).
static int emitConstOp(BytecodeGen* gen, OpCode shortOp, OpCode longOp,
                       Value value, int line) {
    if (gen->hadError) return -1;
    int constant = addConstant(gen->chunk, value);
    return emitConstOpIdx(gen, shortOp, longOp, constant, line);
}

static void emitConstant(BytecodeGen* gen, Value value, int line) {
    if (gen->hadError) return;
    int constant = addConstant(gen->chunk, value);
    if (constant > 0xffffff) {
        fprintf(stderr, "Error at line %d: Constant pool exceeded 24-bit limit.\n", line);
        gen->hadError = true;
        return;
    }
    if (constant > 255) {
        writeChunk(gen->chunk, OP_CONSTANT_LONG, line);
        writeChunk(gen->chunk, constant & 0xff, line);
        writeChunk(gen->chunk, (constant >> 8) & 0xff, line);
        writeChunk(gen->chunk, (constant >> 16) & 0xff, line);
    } else {
        writeChunk(gen->chunk, OP_CONSTANT, line);
        writeChunk(gen->chunk, (uint8_t)constant, line);
    }
}

static void emitByte(BytecodeGen* gen, uint8_t byte, int line) {
    writeChunk(gen->chunk, byte, line);
}

static void emitInt(BytecodeGen* gen, int value, int line) {
    // Little endian 4 bytes
    emitByte(gen, (uint8_t)((value >> 0) & 0xff), line);
    emitByte(gen, (uint8_t)((value >> 8) & 0xff), line);
    emitByte(gen, (uint8_t)((value >> 16) & 0xff), line);
    emitByte(gen, (uint8_t)((value >> 24) & 0xff), line);
}

// True when a list literal nests uniformly (every sublist at a
// given depth has the same element count and depth), i.e. it can
// be a tensor. Ragged literals such as [[1, 2], [3]] are ordinary
// lists and must not be promoted to tensors (which errored).
static bool tensorShapeInfo(Expr* expr, int* leaves, int* depth) {
    if (expr->type != EXPR_LIST) {
        *leaves = 1;
        *depth = 0;
        return true;
    }
    ExprList* els = expr->as.list.elements;
    int n = els ? els->count : 0;
    if (n == 0) {
        *leaves = 0;
        *depth = 1;
        return true;
    }
    int childLeaves = 0, childDepth = 0;
    for (int i = 0; i < n; i++) {
        int l, d;
        if (!tensorShapeInfo(els->items[i], &l, &d)) return false;
        if (i == 0) {
            childLeaves = l;
            childDepth = d;
        } else if (l != childLeaves || d != childDepth) {
            return false;
        }
    }
    *leaves = childLeaves * n;
    *depth = childDepth + 1;
    return true;
}

static int emitTensorElementsCounted(BytecodeGen* gen, Expr* expr) {
    if (expr->type == EXPR_LIST) {
        int total = 0;
        if (expr->as.list.elements) {
            for (int i = 0; i < expr->as.list.elements->count; i++) {
                total += emitTensorElementsCounted(gen, expr->as.list.elements->items[i]);
            }
        }
        return total;
    } else {
        genExpr(gen, expr);
        return 1;
    }
}

static void emitTensorConstruction(BytecodeGen* gen, Expr* expr) {
    // 1. Infer Dimensions (bounded by 16)
    int dims[16];
    int dimCount = 0;
    
    Expr* current = expr;
    while (current && current->type == EXPR_LIST) {
        if (dimCount >= 16) {
            fprintf(stderr, "Error at line %d: Tensor rank exceeds maximum of 16 dimensions.\n", expr->line);
            gen->hadError = true;
            return;
        }
        int count = current->as.list.elements ? current->as.list.elements->count : 0;
        dims[dimCount++] = count;
        if (count > 0) {
            current = current->as.list.elements->items[0];
        } else {
            break; 
        }
    }

    if (dimCount == 0) {
        fprintf(stderr, "Error at line %d: Empty tensor construction.\n", expr->line);
        gen->hadError = true;
        return;
    }
    
    // Calculate total elements safely
    int64_t elementCount64 = 1;
    for (int i = 0; i < dimCount; i++) {
        if (dims[i] <= 0) {
            elementCount64 = 0;
            break;
        }
        elementCount64 *= dims[i];
        if (elementCount64 > 10000000) {
            fprintf(stderr, "Error at line %d: Tensor element count exceeds limit.\n", expr->line);
            gen->hadError = true;
            return;
        }
    }
    int elementCount = (int)elementCount64;
    
    // 2. Emit Elements (Flattened) and verify uniform element count
    int emitted = emitTensorElementsCounted(gen, expr);
    if (emitted != elementCount) {
        fprintf(stderr, "Error at line %d: Ragged or mismatched tensor dimensions (expected %d elements, got %d).\n",
                expr->line, elementCount, emitted);
        gen->hadError = true;
        return;
    }
    
    // 3. Emit Opcode
    writeChunk(gen->chunk, OP_MAKE_TENSOR, expr->line);
    
    // 4. Emit Operands
    emitByte(gen, (uint8_t)dimCount, expr->line);
    emitInt(gen, elementCount, expr->line);
    for (int i = 0; i < dimCount; i++) {
        emitInt(gen, dims[i], expr->line);
    }
}

static void genExpr(BytecodeGen* gen, Expr* expr) {
    if (expr == NULL || gen->hadError) return;

    switch (expr->type) {
        case EXPR_LITERAL: {
             if (IS_NIL(expr->as.literal.value)) {
                 writeChunk(gen->chunk, OP_NIL, expr->line);
             } else if (IS_BOOL(expr->as.literal.value)) {
                 writeChunk(gen->chunk, AS_BOOL(expr->as.literal.value) ? OP_TRUE : OP_FALSE, expr->line);
             } else {
                 emitConstant(gen, expr->as.literal.value, expr->line);
             }
             break;
        }
        case EXPR_UNARY: {
            genExpr(gen, expr->as.unary.right);
            if (strcmp(expr->as.unary.operator, "-") == 0) {
                 writeChunk(gen->chunk, OP_NEGATE, expr->line);
            } else if (strcmp(expr->as.unary.operator, "!") == 0) {
                 writeChunk(gen->chunk, OP_NOT, expr->line);
            } else if (strcmp(expr->as.unary.operator, "~") == 0) {
                 writeChunk(gen->chunk, OP_BIT_NOT, expr->line);
            }
            break;
        }
        case EXPR_BINARY: {
            genExpr(gen, expr->as.binary.left);
            genExpr(gen, expr->as.binary.right);
            if (strcmp(expr->as.binary.operator, "+") == 0) writeChunk(gen->chunk, OP_ADD, expr->line);
            else if (strcmp(expr->as.binary.operator, "-") == 0) writeChunk(gen->chunk, OP_SUBTRACT, expr->line);
            else if (strcmp(expr->as.binary.operator, "*") == 0) writeChunk(gen->chunk, OP_MULTIPLY, expr->line);
            else if (strcmp(expr->as.binary.operator, "/") == 0) writeChunk(gen->chunk, OP_DIVIDE, expr->line);
            else if (strcmp(expr->as.binary.operator, "==") == 0) writeChunk(gen->chunk, OP_EQUAL, expr->line);
            else if (strcmp(expr->as.binary.operator, "!=") == 0) writeChunk(gen->chunk, OP_NOT_EQUAL, expr->line);
            else if (strcmp(expr->as.binary.operator, "<") == 0) writeChunk(gen->chunk, OP_LESS, expr->line);
            else if (strcmp(expr->as.binary.operator, "<=") == 0) writeChunk(gen->chunk, OP_LESS_EQUAL, expr->line);
            else if (strcmp(expr->as.binary.operator, ">") == 0) writeChunk(gen->chunk, OP_GREATER, expr->line);
            else if (strcmp(expr->as.binary.operator, ">=") == 0) writeChunk(gen->chunk, OP_GREATER_EQUAL, expr->line);
            else if (strcmp(expr->as.binary.operator, "%") == 0) writeChunk(gen->chunk, OP_MODULO, expr->line);
            else if (strcmp(expr->as.binary.operator, "**") == 0) writeChunk(gen->chunk, OP_POWER, expr->line);
            else if (strcmp(expr->as.binary.operator, "&") == 0) writeChunk(gen->chunk, OP_BIT_AND, expr->line);
            else if (strcmp(expr->as.binary.operator, "|") == 0) writeChunk(gen->chunk, OP_BIT_OR, expr->line);
            else if (strcmp(expr->as.binary.operator, "^") == 0) writeChunk(gen->chunk, OP_BIT_XOR, expr->line);
            else if (strcmp(expr->as.binary.operator, "<<") == 0) writeChunk(gen->chunk, OP_LEFT_SHIFT, expr->line);
            else if (strcmp(expr->as.binary.operator, ">>") == 0) writeChunk(gen->chunk, OP_RIGHT_SHIFT, expr->line);
            else if (strcmp(expr->as.binary.operator, "@") == 0) writeChunk(gen->chunk, OP_MAT_MUL, expr->line);
            break;
        }
        case EXPR_GROUPING: {
            genExpr(gen, expr->as.grouping.expression);
            break;
        }
        case EXPR_VARIABLE: {
            int arg = resolveLocal(gen, expr->as.variable.name);
            if (arg != -1) {
                if (arg <= 3) {
                    writeChunk(gen->chunk, OP_GET_LOCAL_0 + arg, expr->line);
                } else {
                    writeChunk(gen->chunk, OP_GET_LOCAL, expr->line);
                    writeChunk(gen->chunk, (uint8_t)arg, expr->line);
                }
            } else if ((arg = resolveUpvalue(gen, gen->compiler, expr->as.variable.name)) != -1) {
                writeChunk(gen->chunk, OP_GET_UPVALUE, expr->line);
                writeChunk(gen->chunk, (uint8_t)arg, expr->line);
            } else {
                 Value nameVal = OBJ_VAL(copyString(expr->as.variable.name, strlen(expr->as.variable.name)));
                 emitConstOp(gen, OP_GET_GLOBAL, OP_GET_GLOBAL_LONG, nameVal, expr->line);
            }
            break;
        }
        case EXPR_ASSIGN: {
            int arg = resolveLocal(gen, expr->as.assign.name);
            if (arg != -1 && expr->as.assign.value->type == EXPR_BINARY) {
                Expr* bin = expr->as.assign.value;
                if (bin->as.binary.left->type == EXPR_VARIABLE &&
                    strcmp(bin->as.binary.left->as.variable.name, expr->as.assign.name) == 0 &&
                    bin->as.binary.right->type == EXPR_LITERAL &&
                    IS_NUMBER(bin->as.binary.right->as.literal.value) &&
                    AS_NUMBER(bin->as.binary.right->as.literal.value) == 1.0) {
                    if (strcmp(bin->as.binary.operator, "+") == 0) {
                        writeChunk(gen->chunk, OP_INC_LOCAL, expr->line);
                        writeChunk(gen->chunk, (uint8_t)arg, expr->line);
                        break;
                    } else if (strcmp(bin->as.binary.operator, "-") == 0) {
                        writeChunk(gen->chunk, OP_DEC_LOCAL, expr->line);
                        writeChunk(gen->chunk, (uint8_t)arg, expr->line);
                        break;
                    }
                }
            }
            genExpr(gen, expr->as.assign.value);
            if (arg != -1) {
                if (arg <= 3) {
                    writeChunk(gen->chunk, OP_SET_LOCAL_0 + arg, expr->line);
                } else {
                    writeChunk(gen->chunk, OP_SET_LOCAL, expr->line);
                    writeChunk(gen->chunk, (uint8_t)arg, expr->line);
                }
            } else if ((arg = resolveUpvalue(gen, gen->compiler, expr->as.assign.name)) != -1) {
                writeChunk(gen->chunk, OP_SET_UPVALUE, expr->line);
                writeChunk(gen->chunk, (uint8_t)arg, expr->line);
            } else {
                Value nameVal = OBJ_VAL(copyString(expr->as.assign.name, strlen(expr->as.assign.name)));
                emitConstOp(gen, OP_SET_GLOBAL, OP_SET_GLOBAL_LONG, nameVal, expr->line);
            }
            break;
        }
        case EXPR_CALL: {
            bool isSelfCall = false;
            if (gen->compiler->type == COMP_FUNCTION &&
                !gen->compiler->isMethod &&
                expr->as.call.callee->type == EXPR_VARIABLE &&
                gen->compiler->function->name != NULL &&
                strcmp(expr->as.call.callee->as.variable.name, gen->compiler->function->name->chars) == 0 &&
                resolveLocal(gen, expr->as.call.callee->as.variable.name) == -1 &&
                resolveUpvalue(gen, gen->compiler, expr->as.call.callee->as.variable.name) == -1) {
                isSelfCall = true;
            }
            if (isSelfCall) {
                writeChunk(gen->chunk, OP_GET_LOCAL_0, expr->line);
            } else {
                genExpr(gen, expr->as.call.callee);
            }
            int argCount = 0;
            if (expr->as.call.arguments) {
                argCount = expr->as.call.arguments->count;
                if (argCount > 255) {
                    fprintf(stderr, "Error at line %d: Can't have more than 255 arguments.\n", expr->line);
                    gen->hadError = true;
                    break;
                }
                for (int i = 0; i < argCount; i++) {
                    genExpr(gen, expr->as.call.arguments->items[i]);
                }
            }
            if (isSelfCall) {
                writeChunk(gen->chunk, OP_CALL_SELF, expr->line);
            } else {
                writeChunk(gen->chunk, OP_CALL, expr->line);
            }
            writeChunk(gen->chunk, (uint8_t)argCount, expr->line);
            break;
        }
        case EXPR_LOGICAL: {
            genExpr(gen, expr->as.logical.left);
            // writeChunk(gen->chunk, OP_DUP, expr->line); // REMOVED: OP_JUMP_IF_FALSE peeks, so we don't need DUP.
            
            // Correct Logic: 
            // AND: if left false, jump to end (result is left). else pop and gen right.
            // OR: if left true, jump to end (result is left). else pop and gen right.
            
            // We can reuse OP_JUMP_IF_FALSE for AND.
            // For OR, we need jump if true.
            // Or use JUMP_IF_FALSE to 'pop_and_right', else jump to end.
            
            int endJump = -1;
            int opJump = -1;
            
            if (strcmp(expr->as.logical.operator, "&&") == 0) {
                 writeChunk(gen->chunk, OP_JUMP_IF_FALSE, expr->line);
                 writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
                 endJump = gen->chunk->count - 2;
                 writeChunk(gen->chunk, OP_POP, expr->line);
                 genExpr(gen, expr->as.logical.right);
            } else { // "||"
                 writeChunk(gen->chunk, OP_JUMP_IF_FALSE, expr->line);
                 writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
                 opJump = gen->chunk->count - 2;
                 
                 writeChunk(gen->chunk, OP_JUMP, expr->line);
                 writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
                 endJump = gen->chunk->count - 2;
                 
                 // Patch opJump to here (false case)
                 int patchOp = gen->chunk->count - opJump - 2;
                 gen->chunk->code[opJump] = (patchOp >> 8) & 0xff;
                 gen->chunk->code[opJump+1] = patchOp & 0xff;
                 
                 writeChunk(gen->chunk, OP_POP, expr->line);
                 genExpr(gen, expr->as.logical.right);
            }
            
            int patchEnd = gen->chunk->count - endJump - 2;
            gen->chunk->code[endJump] = (patchEnd >> 8) & 0xff;
            gen->chunk->code[endJump+1] = patchEnd & 0xff;
            break;
        }
        case EXPR_GET: {
            genExpr(gen, expr->as.get.object);
            Value nameVal = OBJ_VAL(copyString(expr->as.get.name, strlen(expr->as.get.name)));
            emitConstOp(gen, OP_GET_PROPERTY, OP_GET_PROPERTY_LONG, nameVal, expr->line);
            break;
        }
        case EXPR_SET: {
            genExpr(gen, expr->as.set.object); // Object 
            genExpr(gen, expr->as.set.value);  // Value
            Value nameVal = OBJ_VAL(copyString(expr->as.set.name, strlen(expr->as.set.name)));
            emitConstOp(gen, OP_SET_PROPERTY, OP_SET_PROPERTY_LONG, nameVal, expr->line);
            break;
        }
        case EXPR_INDEX: {
             genExpr(gen, expr->as.index.target);
             genExpr(gen, expr->as.index.index);
             writeChunk(gen->chunk, OP_GET_INDEX, expr->line);
             break;
        }
        case EXPR_SET_INDEX: {
            genExpr(gen, expr->as.set_index.target);
            genExpr(gen, expr->as.set_index.index);
            genExpr(gen, expr->as.set_index.value);
            writeChunk(gen->chunk, OP_SET_INDEX, expr->line);
            break;
        }
        case EXPR_LIST: {
             // Check for Tensor Literal tag
             bool isTensor = false;
             if (expr->inferredType.name && strncmp(expr->inferredType.name, "__TENSOR__", 10) == 0) {
                 isTensor = true;
             } else if (expr->as.list.elements && expr->as.list.elements->count > 0) {
                 // Heuristic: If elements are Tensors, promote outer list to Tensor
                 // This fixes the case where Parser detects inner 1D tensors but fails to tag the outer 2D list.
                 Expr* first = expr->as.list.elements->items[0];
                 if (first->type == EXPR_LIST && first->inferredType.name && strncmp(first->inferredType.name, "__TENSOR__", 10) == 0) {
                     isTensor = true;
                 }
             }

             if (isTensor) {
                 int tensorLeaves = 0, tensorDepth = 0;
                 if (tensorShapeInfo(expr, &tensorLeaves, &tensorDepth)) {
                     emitTensorConstruction(gen, expr);
                     break;
                 }
                 // Ragged nested literal (e.g. [[1, 2], [3]]):
                 // an ordinary list, not a tensor. Fall through
                 // to regular list emission below.
             }
             
             // Emit code to build the list
             int count = 0;
             if (expr->as.list.elements) {
                 count = expr->as.list.elements->count;
                 if (count > 255) {
                     fprintf(stderr, "Error at line %d: List literal exceeds 255 elements.\n", expr->line);
                     gen->hadError = true;
                     break;
                 }
                 for (int i = 0; i < count; i++) {
                     genExpr(gen, expr->as.list.elements->items[i]);
                 }
             }
             
             // Opcode to build list
             writeChunk(gen->chunk, OP_BUILD_LIST, expr->line);
             emitByte(gen, (uint8_t)count, expr->line); // Arg: number of elements
             break;
        }
        case EXPR_SAFE_GET: {
            genExpr(gen, expr->as.safe_get.object);
            writeChunk(gen->chunk, OP_DUP, expr->line);
            writeChunk(gen->chunk, OP_JUMP_IF_NIL, expr->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int nilJump = gen->chunk->count - 2;
            Value nameVal = OBJ_VAL(copyString(expr->as.safe_get.name, strlen(expr->as.safe_get.name)));
            emitConstOp(gen, OP_GET_PROPERTY, OP_GET_PROPERTY_LONG, nameVal, expr->line);
            writeChunk(gen->chunk, OP_JUMP, expr->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int endJump = gen->chunk->count - 2;
            int patchNil = gen->chunk->count - nilJump - 2;
            gen->chunk->code[nilJump] = (patchNil >> 8) & 0xff;
            gen->chunk->code[nilJump + 1] = patchNil & 0xff;
            writeChunk(gen->chunk, OP_POP, expr->line);
            writeChunk(gen->chunk, OP_NIL, expr->line);
            int patchEnd = gen->chunk->count - endJump - 2;
            gen->chunk->code[endJump] = (patchEnd >> 8) & 0xff;
            gen->chunk->code[endJump + 1] = patchEnd & 0xff;
            break;
        }
        case EXPR_SAFE_INDEX: {
            genExpr(gen, expr->as.safe_index.target);
            writeChunk(gen->chunk, OP_DUP, expr->line);
            writeChunk(gen->chunk, OP_JUMP_IF_NIL, expr->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int nilJump = gen->chunk->count - 2;
            genExpr(gen, expr->as.safe_index.index);
            writeChunk(gen->chunk, OP_GET_INDEX, expr->line);
            writeChunk(gen->chunk, OP_JUMP, expr->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int endJump = gen->chunk->count - 2;
            int patchNil = gen->chunk->count - nilJump - 2;
            gen->chunk->code[nilJump] = (patchNil >> 8) & 0xff;
            gen->chunk->code[nilJump + 1] = patchNil & 0xff;
            writeChunk(gen->chunk, OP_POP, expr->line);
            writeChunk(gen->chunk, OP_NIL, expr->line);
            int patchEnd = gen->chunk->count - endJump - 2;
            gen->chunk->code[endJump] = (patchEnd >> 8) & 0xff;
            gen->chunk->code[endJump + 1] = patchEnd & 0xff;
            break;
        }
        case EXPR_SAFE_INVOKE: {
            genExpr(gen, expr->as.safe_invoke.object);
            writeChunk(gen->chunk, OP_DUP, expr->line);
            writeChunk(gen->chunk, OP_JUMP_IF_NIL, expr->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int nilJump = gen->chunk->count - 2;
            Value nameVal = OBJ_VAL(copyString(expr->as.safe_invoke.name, strlen(expr->as.safe_invoke.name)));
            emitConstOp(gen, OP_GET_PROPERTY, OP_GET_PROPERTY_LONG, nameVal, expr->line);
            int argCount = 0;
            if (expr->as.safe_invoke.arguments) {
                argCount = expr->as.safe_invoke.arguments->count;
                if (argCount > 255) {
                    fprintf(stderr, "Error at line %d: Can't have more than 255 arguments.\n", expr->line);
                    gen->hadError = true;
                    break;
                }
                for (int i = 0; i < argCount; i++) {
                    genExpr(gen, expr->as.safe_invoke.arguments->items[i]);
                }
            }
            writeChunk(gen->chunk, OP_CALL, expr->line);
            writeChunk(gen->chunk, (uint8_t)argCount, expr->line);
            writeChunk(gen->chunk, OP_JUMP, expr->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int endJump = gen->chunk->count - 2;
            int patchNil = gen->chunk->count - nilJump - 2;
            gen->chunk->code[nilJump] = (patchNil >> 8) & 0xff;
            gen->chunk->code[nilJump + 1] = patchNil & 0xff;
            writeChunk(gen->chunk, OP_POP, expr->line);
            writeChunk(gen->chunk, OP_NIL, expr->line);
            int patchEnd = gen->chunk->count - endJump - 2;
            gen->chunk->code[endJump] = (patchEnd >> 8) & 0xff;
            gen->chunk->code[endJump + 1] = patchEnd & 0xff;
            break;
        }
        case EXPR_COALESCE: {
            genExpr(gen, expr->as.coalesce.left);
            writeChunk(gen->chunk, OP_DUP, expr->line);
            writeChunk(gen->chunk, OP_JUMP_IF_NOT_NIL, expr->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int endJump = gen->chunk->count - 2;
            writeChunk(gen->chunk, OP_POP, expr->line);
            genExpr(gen, expr->as.coalesce.right);
            int patchEnd = gen->chunk->count - endJump - 2;
            gen->chunk->code[endJump] = (patchEnd >> 8) & 0xff;
            gen->chunk->code[endJump + 1] = patchEnd & 0xff;
            break;
        }
        case EXPR_DICTIONARY: {
             int count = 0;
             if (expr->as.dictionary.pairs) {
                 count = expr->as.dictionary.pairs->count;
                 if (count > 255) {
                     fprintf(stderr, "Error at line %d: Map literal exceeds 255 entries.\n", expr->line);
                     gen->hadError = true;
                     break;
                 }
                 for (int i=0; i < count; i++) {
                     genExpr(gen, expr->as.dictionary.pairs->items[i].key);
                     genExpr(gen, expr->as.dictionary.pairs->items[i].value);
                 }
             }
             writeChunk(gen->chunk, OP_BUILD_MAP, expr->line);
             writeChunk(gen->chunk, (uint8_t)count, expr->line);
             break;
        }
        case EXPR_TERNARY: {
             genExpr(gen, expr->as.ternary.condition);
             writeChunk(gen->chunk, OP_JUMP_IF_FALSE, expr->line);
             writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
             int elseJump = gen->chunk->count - 2;
             writeChunk(gen->chunk, OP_POP, expr->line);
             
             genExpr(gen, expr->as.ternary.true_branch);
             writeChunk(gen->chunk, OP_JUMP, expr->line);
             writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
             int endJump = gen->chunk->count - 2;
             
             int patchElse = gen->chunk->count - elseJump - 2;
             gen->chunk->code[elseJump] = (patchElse >> 8) & 0xff;
             gen->chunk->code[elseJump+1] = patchElse & 0xff;
             writeChunk(gen->chunk, OP_POP, expr->line);
             
             genExpr(gen, expr->as.ternary.false_branch);
             
             int patchEnd = gen->chunk->count - endJump - 2;
             gen->chunk->code[endJump] = (patchEnd >> 8) & 0xff;
             gen->chunk->code[endJump+1] = patchEnd & 0xff;
             break;
        }
        case EXPR_UNWRAP: {
             genExpr(gen, expr->as.unwrap.expression);
             writeChunk(gen->chunk, OP_UNWRAP, expr->line);
             break;
        }
        case EXPR_TEMPLATE_LITERAL: {
            ExprList *parts = expr->as.template_literal.parts;
            if (!parts || parts->count == 0) {
                Value emptyStr = OBJ_VAL(copyString("", 0));
                emitConstant(gen, emptyStr, expr->line);
            } else {
                // A template literal is always a string: seed
                // with "" and stringify each part through the
                // to_string builtin, so a lone interpolation
                // (${1 + 2}) yields "3" and composite values
                // (lists, tensors, instances) render exactly as
                // print/to_string render them. (Raw OP_ADD on a
                // tensor operand would take the tensor-arithmetic
                // path instead of stringifying.)
                Value emptyStr = OBJ_VAL(copyString("", 0));
                emitConstant(gen, emptyStr, expr->line);
                Value toStringName = OBJ_VAL(copyString("to_string", 9));
                for (int i = 0; i < parts->count; i++) {
                    emitConstOp(gen, OP_GET_GLOBAL, OP_GET_GLOBAL_LONG, toStringName, expr->line);
                    genExpr(gen, parts->items[i]);
                    writeChunk(gen->chunk, OP_CALL, expr->line);
                    emitByte(gen, 1, expr->line);
                    writeChunk(gen->chunk, OP_ADD, expr->line);
                }
            }
            break;
        }
        case EXPR_LAMBDA: {
            Compiler funcCompiler;
            initCompiler(gen, &funcCompiler, COMP_FUNCTION);
            beginScope(gen);
            if (expr->as.lambda.params) {
                for (int i=0; i < expr->as.lambda.params->count; i++) {
                    if (funcCompiler.function->arity >= 255) {
                        fprintf(stderr, "Error at line %d: Can't have more than 255 parameters.\n", expr->line);
                        gen->hadError = true;
                        break;
                    }
                    funcCompiler.function->arity++;
                    addLocal(gen, expr->as.lambda.params->items[i]);
                }
            }
            if (expr->as.lambda.body) {
                 for (int i=0; i < expr->as.lambda.body->count; i++) {
                    genStmt(gen, expr->as.lambda.body->items[i]);
                }
            }
            ObjFunction* function = endCompiler(gen, false);
            Value funcVal = OBJ_VAL(function);
            emitConstOp(gen, OP_CLOSURE, OP_CLOSURE_LONG, funcVal, expr->line);
            for (int i = 0; i < function->upvalueCount; i++) {
                writeChunk(gen->chunk, funcCompiler.upvalues[i].isLocal ? 1 : 0, expr->line);
                writeChunk(gen->chunk, funcCompiler.upvalues[i].index, expr->line);
            }
            break;
        }
        case EXPR_THIS: {
             if (gen->compiler->type == COMP_FUNCTION) {
                 writeChunk(gen->chunk, OP_GET_LOCAL, expr->line);
                 writeChunk(gen->chunk, 0, expr->line);
             } else {
                 fprintf(stderr, "Cannot use 'this' outside of a method.\n");
                 gen->hadError = true;
             }
             break;
        }
        case EXPR_SUPER: {
             if (gen->compiler->type == COMP_FUNCTION) {
                 const char* methodName = expr->as.super_expr.method ? expr->as.super_expr.method : "init";
                 writeChunk(gen->chunk, OP_GET_LOCAL, expr->line);
                 writeChunk(gen->chunk, 0, expr->line);

                 int superLocal = resolveLocal(gen, "super");
                 if (superLocal != -1) {
                     writeChunk(gen->chunk, OP_GET_LOCAL, expr->line);
                     writeChunk(gen->chunk, (uint8_t)superLocal, expr->line);
                 } else {
                     int superUpval = resolveUpvalue(gen, gen->compiler, "super");
                     if (superUpval == -1) {
                         fprintf(stderr, "Cannot use 'super' in a class with no superclass.\n");
                         gen->hadError = true;
                         break;
                     }
                     writeChunk(gen->chunk, OP_GET_UPVALUE, expr->line);
                     writeChunk(gen->chunk, (uint8_t)superUpval, expr->line);
                 }

                 Value nameVal = OBJ_VAL(copyString(methodName, strlen(methodName)));
                 emitConstOp(gen, OP_GET_SUPER, OP_GET_SUPER_LONG, nameVal, expr->line);
             } else {
                 fprintf(stderr, "Cannot use 'super' outside of a method.\n");
                 gen->hadError = true;
             }
             break;
        }
         case EXPR_NEW: {
             // stack: Class, Args...
             genExpr(gen, expr->as.new_expr.clazz);
             
             int argCount = 0;
             if (expr->as.new_expr.args) {
                 argCount = expr->as.new_expr.args->count;
                 if (argCount > 255) {
                     fprintf(stderr, "Error at line %d: Can't have more than 255 arguments.\n", expr->line);
                     gen->hadError = true;
                     break;
                 }
                 for (int i=0; i < argCount; i++) {
                     genExpr(gen, expr->as.new_expr.args->items[i]);
                 }
             }
             
             writeChunk(gen->chunk, OP_CALL, expr->line);
             writeChunk(gen->chunk, (uint8_t)argCount, expr->line);
             break;
         }
         case EXPR_COMPTIME: {
             Value result = evaluateComptime(expr->as.comptime_expr.body);
             emitConstant(gen, result, expr->line);
             break;
         }
         case EXPR_SANITIZE: {
             genExpr(gen, expr->as.sanitize.value);
             break;
         }
         case EXPR_AWAIT: {
             genExpr(gen, expr->as.await_expr.expression);
             break;
         }
         case EXPR_CRYPTO:
         default:
             writeChunk(gen->chunk, OP_NIL, expr->line);
             break;
         case EXPR_ACTOR_SEND:
         case EXPR_ACTOR_REQUEST: {
             // Stack: [receiver, message]. A bare identifier
             // message (counter ! Increment) is a message tag, not
             // a variable reference, so it compiles to its name as
             // a string constant; any other expression form is
             // evaluated as a payload value. Send and request share
             // the stack layout; the VM distinguishes them only in
             // error wording (see actorDispatch).
             Expr* message = expr->type == EXPR_ACTOR_SEND
                                 ? expr->as.actor_send.message
                                 : expr->as.actor_request.message;
             Expr* receiver = expr->type == EXPR_ACTOR_SEND
                                  ? expr->as.actor_send.receiver
                                  : expr->as.actor_request.receiver;
             genExpr(gen, receiver);
             if (message && message->type == EXPR_VARIABLE) {
                 Value tagVal = OBJ_VAL(copyString(message->as.variable.name,
                                                   (int)strlen(message->as.variable.name)));
                 int tagConst = addConstant(gen->chunk, tagVal);
                 emitConstOpIdx(gen, OP_CONSTANT, OP_CONSTANT_LONG, tagConst, expr->line);
             } else {
                 genExpr(gen, message);
             }
             writeChunk(gen->chunk,
                        expr->type == EXPR_ACTOR_SEND ? OP_ACTOR_SEND : OP_ACTOR_REQUEST,
                        expr->line);
             break;
         }
    }
}

// Helper to generate function code
// Append `this.<field> = <initializer>` expression statements
// for every instance field with an initializer in items,
// moving each initializer expr out of its field stmt (which is
// nulled so AST ownership stays single). With nilFill, fields
// without initializers get an explicit null assignment
// (actor semantics); without it they are left unset (class
// semantics: reading an unset field is an error).
static void appendFieldInitAssignments(StmtList* body, StmtList* items, bool nilFill) {
    if (!items) return;
    for (int i = 0; i < items->count; i++) {
        Stmt* field = items->items[i];
        if (field->type != STMT_VAR_DECL || field->as.var_decl.isStatic) continue;
        Expr* value = field->as.var_decl.initializer;
        if (!value) {
            if (!nilFill) continue;
            value = createLiteralExpr(NIL_VAL, field->line, 0);
        } else {
            field->as.var_decl.initializer = NULL; // moved into the assignment
        }
        Expr* setExpr = createSetExpr(createThisExpr(field->line, 0),
                                      field->as.var_decl.name, value, field->line, 0);
        appendStmt(body, createExpressionStmt(setExpr, field->line, 0));
    }
}

static void genFunction(BytecodeGen* gen, Stmt* stmt, bool defineVar) {
    genFunctionWithRole(gen, stmt, defineVar, !defineVar);
}

static void genFunctionWithRole(BytecodeGen* gen, Stmt* stmt, bool defineVar, bool isMethod) {
    Compiler funcCompiler;
    initCompiler(gen, &funcCompiler, COMP_FUNCTION);
    funcCompiler.isMethod = isMethod;
    
    // Set function properties from AST
    funcCompiler.function->access = stmt->as.func_decl.access;
    funcCompiler.function->isStatic = stmt->as.func_decl.isStatic;
    funcCompiler.function->isAbstract = stmt->as.func_decl.isAbstract;
    
    // Protect function from GC during copyString
    push(&vm, OBJ_VAL(funcCompiler.function));
    if (stmt->as.func_decl.name != NULL) {
        funcCompiler.function->name = copyString(stmt->as.func_decl.name, strlen(stmt->as.func_decl.name));
    }
    pop(&vm);
    
    beginScope(gen);
    
    StringList* params = (StringList*)stmt->as.func_decl.params; 
    if (params) {
         for (int i=0; i < params->count; i++) {
             if (funcCompiler.function->arity >= 255) {
                 fprintf(stderr, "Error at line %d: Can't have more than 255 parameters.\n", stmt->line);
                 gen->hadError = true;
                 break;
             }
             funcCompiler.function->arity++;
             addLocal(gen, params->items[i]);
         }
    }

    StmtList* body = stmt->as.func_decl.body;
    if (body) {
        for (int i=0; i < body->count; i++) {
            genStmt(gen, body->items[i]);
        }
    }
    
    bool isInit = (stmt->as.func_decl.name != NULL && strcmp(stmt->as.func_decl.name, "init") == 0);
    ObjFunction* function = endCompiler(gen, isInit);
    
    // Emit Closure
    Value funcVal = OBJ_VAL(function);
    emitConstOp(gen, OP_CLOSURE, OP_CLOSURE_LONG, funcVal, stmt->line);
    for (int i = 0; i < function->upvalueCount; i++) {
        writeChunk(gen->chunk, funcCompiler.upvalues[i].isLocal ? 1 : 0, stmt->line);
        writeChunk(gen->chunk, funcCompiler.upvalues[i].index, stmt->line);
    }
    
    if (defineVar) {
        if (gen->compiler->scopeDepth > 0) {
            addLocal(gen, stmt->as.func_decl.name); 
        } else {
            Value nameVal = OBJ_VAL(copyString(stmt->as.func_decl.name, strlen(stmt->as.func_decl.name)));
            emitConstOp(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameVal, stmt->line);
        }
    }
}

static void genStmt(BytecodeGen* gen, Stmt* stmt) {
    if (stmt == NULL || gen->hadError) return;
    
    switch (stmt->type) {


        case STMT_FUNC_DECL: {
            if (gen->compiler->scopeDepth > 0) {
                writeChunk(gen->chunk, OP_NIL, stmt->line);
                addLocal(gen, stmt->as.func_decl.name);
                int slot = gen->compiler->localCount - 1;
                genFunctionWithRole(gen, stmt, false, false);
                writeChunk(gen->chunk, OP_SET_LOCAL, stmt->line);
                writeChunk(gen->chunk, (uint8_t)slot, stmt->line);
                writeChunk(gen->chunk, OP_POP, stmt->line);
            } else {
                genFunctionWithRole(gen, stmt, true, false);
            }
            break;
        }
        case STMT_BLOCK: {
            beginScope(gen);
            if (stmt->as.block.statements) {
                for (int i=0; i < stmt->as.block.statements->count; i++) {
                    genStmt(gen, stmt->as.block.statements->items[i]);
                }
            }
            endScope(gen);
            break;
        }
        case STMT_VAR_DECL: {
            if (stmt->as.var_decl.initializer) {
                genExpr(gen, stmt->as.var_decl.initializer);
            } else {
                writeChunk(gen->chunk, OP_NIL, stmt->line);
            }
            
            if (gen->compiler->scopeDepth > 0) {
                addLocal(gen, stmt->as.var_decl.name);
            } else {
                Value nameVal = OBJ_VAL(copyString(stmt->as.var_decl.name, strlen(stmt->as.var_decl.name)));
                emitConstOp(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameVal, stmt->line);
            }
            break;
        }
        case STMT_EXPRESSION: {
            genExpr(gen, stmt->as.expression.expression);
            writeChunk(gen->chunk, gen->exprAsPrint ? OP_PRINT : OP_POP, stmt->line);
            break;
        }
        case STMT_PRINT: {
            genExpr(gen, stmt->as.print.expression);
            writeChunk(gen->chunk, OP_PRINT, stmt->line);
            break;
        }
        case STMT_RETURN: {
            if (stmt->as.return_stmt.value) {
                genExpr(gen, stmt->as.return_stmt.value);
            } else {
                 // Check if we are in init
                 if (gen->compiler->function->name != NULL && strcmp(gen->compiler->function->name->chars, "init") == 0) {
                     writeChunk(gen->chunk, OP_GET_LOCAL, stmt->line);
                     writeChunk(gen->chunk, 0, stmt->line);
                 } else {
                     writeChunk(gen->chunk, OP_NIL, stmt->line);
                 }
            }
            writeChunk(gen->chunk, OP_RETURN, stmt->line);
            break;
        }
        case STMT_EXTERN_DECL: {
            // Push library path
            Value libVal = OBJ_VAL(copyString(stmt->as.extern_decl.libraryPath, strlen(stmt->as.extern_decl.libraryPath)));
            emitConstant(gen, libVal, stmt->line);
            
            // Push symbol name
            Value symVal = OBJ_VAL(copyString(stmt->as.extern_decl.symbolName, strlen(stmt->as.extern_decl.symbolName)));
            emitConstant(gen, symVal, stmt->line);
            
            // Make Foreign Object
            writeChunk(gen->chunk, OP_MAKE_FOREIGN, stmt->line);
            
            // Define Global
             if (gen->compiler->scopeDepth > 0) {
                addLocal(gen, stmt->as.extern_decl.name);
            } else {
                Value nameVal = OBJ_VAL(copyString(stmt->as.extern_decl.name, strlen(stmt->as.extern_decl.name)));
                emitConstOp(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameVal, stmt->line);
            }
            break;
        }
        case STMT_TENSOR_DECL: {
            if (stmt->as.tensor_decl.initializer) {
                genExpr(gen, stmt->as.tensor_decl.initializer);
            } else {
                 // Zero-init tensor
                 writeChunk(gen->chunk, OP_MAKE_TENSOR, stmt->line);
                 emitByte(gen, (uint8_t)stmt->as.tensor_decl.dimCount, stmt->line);
                 emitInt(gen, 0, stmt->line); // elementCount = 0 -> Zero Fill
                 for (int i=0; i<stmt->as.tensor_decl.dimCount; i++) {
                     emitInt(gen, stmt->as.tensor_decl.dims[i], stmt->line);
                 }
            }
            
            // Define Variable
            if (gen->compiler->scopeDepth > 0) {
                addLocal(gen, stmt->as.tensor_decl.name);
            } else {
                Value nameVal = OBJ_VAL(copyString(stmt->as.tensor_decl.name, strlen(stmt->as.tensor_decl.name)));
                emitConstOp(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameVal, stmt->line);
            }
            break;
        }
        case STMT_IF: {
            genExpr(gen, stmt->as.if_stmt.condition);
            writeChunk(gen->chunk, OP_POP_JUMP_IF_FALSE, stmt->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int thenJump = gen->chunk->count - 2;
            
            genStmt(gen, stmt->as.if_stmt.then_branch);
            
            writeChunk(gen->chunk, OP_JUMP, 0);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int elseJump = gen->chunk->count - 2;
            
            int patchThen = gen->chunk->count - thenJump - 2;
            gen->chunk->code[thenJump] = (patchThen >> 8) & 0xff;
            gen->chunk->code[thenJump+1] = patchThen & 0xff;
            
            if (stmt->as.if_stmt.else_branch) genStmt(gen, stmt->as.if_stmt.else_branch);
            
            int patchElse = gen->chunk->count - elseJump - 2;
            gen->chunk->code[elseJump] = (patchElse >> 8) & 0xff;
            gen->chunk->code[elseJump+1] = patchElse & 0xff;
            break;
        }
        case STMT_WHILE: {
            int loopStart = gen->chunk->count;
            
            // Push loop scope
            Loop loop;
            loop.startIp = loopStart;
            loop.continueIp = loopStart;
            loop.scopeDepth = gen->compiler->scopeDepth;
            loop.localCountAtEntry = gen->compiler->localCount;
            loop.enclosing = gen->compiler->loop;
            loop.breakCount = 0;
            loop.breakCapacity = 8;
            loop.breakJumps = (int*)malloc(sizeof(int) * loop.breakCapacity);
            loop.isSwitch = false;
            gen->compiler->loop = &loop;
            
            genExpr(gen, stmt->as.while_stmt.condition);
            
            writeChunk(gen->chunk, OP_POP_JUMP_IF_FALSE, stmt->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int exitJump = gen->chunk->count - 2;
            
            genStmt(gen, stmt->as.while_stmt.body);
            
            writeChunk(gen->chunk, OP_LOOP, stmt->line);
            int offset = gen->chunk->count - loopStart + 2;
            writeChunk(gen->chunk, (offset >> 8) & 0xff, 0);
            writeChunk(gen->chunk, offset & 0xff, 0);
            
            // Patch exit
            int patchExit = gen->chunk->count - exitJump - 2;
            gen->chunk->code[exitJump] = (patchExit >> 8) & 0xff;
            gen->chunk->code[exitJump+1] = patchExit & 0xff;
            
            // Patch breaks
            for (int i = 0; i < loop.breakCount; i++) {
                int breakJump = loop.breakJumps[i];
                int dist = gen->chunk->count - breakJump - 2;
                gen->chunk->code[breakJump] = (dist >> 8) & 0xff;
                gen->chunk->code[breakJump+1] = dist & 0xff;
            }
            free(loop.breakJumps);
            
            gen->compiler->loop = loop.enclosing; // Pop loop
            break;
        }
        case STMT_FOR: {
            beginScope(gen);
            if (stmt->as.for_stmt.initializer) {
                genStmt(gen, stmt->as.for_stmt.initializer);
            }
            
            int loopStart = gen->chunk->count;
            
            int exitJump = -1;
            if (stmt->as.for_stmt.condition) {
                genExpr(gen, stmt->as.for_stmt.condition);
                writeChunk(gen->chunk, OP_POP_JUMP_IF_FALSE, stmt->line);
                writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
                exitJump = gen->chunk->count - 2;
            }

            int incrementStart = loopStart;
            if (stmt->as.for_stmt.increment) {
                writeChunk(gen->chunk, OP_JUMP, 0);
                writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
                int bodyJump = gen->chunk->count - 2;
                
                incrementStart = gen->chunk->count;
                genExpr(gen, stmt->as.for_stmt.increment);
                writeChunk(gen->chunk, OP_POP, stmt->line);
                
                writeChunk(gen->chunk, OP_LOOP, stmt->line);
                int offset = gen->chunk->count - loopStart + 2;
                writeChunk(gen->chunk, (offset >> 8) & 0xff, 0);
                writeChunk(gen->chunk, offset & 0xff, 0);
                
                loopStart = incrementStart;
                
                int patchBody = gen->chunk->count - bodyJump - 2;
                gen->chunk->code[bodyJump] = (patchBody >> 8) & 0xff;
                gen->chunk->code[bodyJump+1] = patchBody & 0xff;
            }
            
            // Push loop
            Loop loop;
            loop.startIp = loopStart;
            loop.continueIp = incrementStart;
            loop.scopeDepth = gen->compiler->scopeDepth;
            loop.localCountAtEntry = gen->compiler->localCount;
            loop.enclosing = gen->compiler->loop;
            loop.breakCount = 0;
            loop.breakCapacity = 8;
            loop.breakJumps = (int*)malloc(sizeof(int) * loop.breakCapacity);
            loop.isSwitch = false;
            gen->compiler->loop = &loop;

            genStmt(gen, stmt->as.for_stmt.body);
            
            writeChunk(gen->chunk, OP_LOOP, stmt->line);
            int offset = gen->chunk->count - loopStart + 2;
            writeChunk(gen->chunk, (offset >> 8) & 0xff, 0);
            writeChunk(gen->chunk, offset & 0xff, 0);
            
            if (exitJump != -1) {
                int patchExit = gen->chunk->count - exitJump - 2;
                gen->chunk->code[exitJump] = (patchExit >> 8) & 0xff;
                gen->chunk->code[exitJump+1] = patchExit & 0xff;
            }
            
            // Patch breaks
            for (int i = 0; i < loop.breakCount; i++) {
                int breakJump = loop.breakJumps[i];
                int dist = gen->chunk->count - breakJump - 2;
                gen->chunk->code[breakJump] = (dist >> 8) & 0xff;
                gen->chunk->code[breakJump+1] = dist & 0xff;
            }
            free(loop.breakJumps);
            
            gen->compiler->loop = loop.enclosing;
            endScope(gen);
            break;
        }
        case STMT_BREAK: {
            if (gen->compiler->loop == NULL) {
               fprintf(stderr, "Error: 'break' outside of loop or switch at line %d\n", stmt->line);
               gen->hadError = true;
            } else {
                for (int i = gen->compiler->localCount - 1; i >= gen->compiler->loop->localCountAtEntry; i--) {
                    writeChunk(gen->chunk, gen->compiler->locals[i].isCaptured ? OP_CLOSE_UPVALUE : OP_POP, stmt->line);
                }
                
                writeChunk(gen->chunk, OP_JUMP, 0);
                writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
                int jump = gen->chunk->count - 2;
                if (gen->compiler->loop->breakCount == gen->compiler->loop->breakCapacity) {
                    gen->compiler->loop->breakCapacity *= 2;
                    gen->compiler->loop->breakJumps = (int*)realloc(gen->compiler->loop->breakJumps, sizeof(int) * gen->compiler->loop->breakCapacity);
                }
                gen->compiler->loop->breakJumps[gen->compiler->loop->breakCount++] = jump;
            }
            break;
        }
        case STMT_CONTINUE: {
            Loop* targetLoop = gen->compiler->loop;
            while (targetLoop && targetLoop->isSwitch) {
                targetLoop = targetLoop->enclosing;
            }
            if (targetLoop == NULL) {
               fprintf(stderr, "Error: 'continue' outside of loop at line %d\n", stmt->line);
               gen->hadError = true;
            } else {
                for (int i = gen->compiler->localCount - 1; i >= targetLoop->localCountAtEntry; i--) {
                    writeChunk(gen->chunk, gen->compiler->locals[i].isCaptured ? OP_CLOSE_UPVALUE : OP_POP, stmt->line);
                }
                writeChunk(gen->chunk, OP_LOOP, stmt->line);
                int offset = gen->chunk->count - targetLoop->continueIp + 2;
                writeChunk(gen->chunk, (offset >> 8) & 0xff, 0);
                writeChunk(gen->chunk, offset & 0xff, 0);
            }
            break;
        }
        case STMT_SWITCH: {
            genExpr(gen, stmt->as.switch_stmt.value); // Push switch value
            
            SwitchCaseList* cases = stmt->as.switch_stmt.cases;
            Loop switchCtx;
            switchCtx.enclosing = gen->compiler->loop;
            switchCtx.startIp = gen->chunk->count;
            switchCtx.continueIp = -1;
            switchCtx.scopeDepth = gen->compiler->scopeDepth;
            switchCtx.localCountAtEntry = gen->compiler->localCount;
            switchCtx.breakCount = 0;
            switchCtx.breakCapacity = 16;
            switchCtx.breakJumps = (int*)malloc(sizeof(int) * switchCtx.breakCapacity);
            switchCtx.isSwitch = true;
            gen->compiler->loop = &switchCtx;
            
            if (cases) {
                for (int i = 0; i < cases->count; i++) {
                    writeChunk(gen->chunk, OP_DUP, stmt->line);
                    genExpr(gen, cases->items[i].value);
                    writeChunk(gen->chunk, OP_EQUAL, stmt->line);
                    
                    writeChunk(gen->chunk, OP_JUMP_IF_FALSE, stmt->line);
                    writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
                    int nextJump = gen->chunk->count - 2;
                    
                    writeChunk(gen->chunk, OP_POP, stmt->line); // Pop bool
                    writeChunk(gen->chunk, OP_POP, stmt->line); // Pop switch value
                    
                    // Case body
                    beginScope(gen);
                    if (cases->items[i].statements) {
                        for (int j=0; j < cases->items[i].statements->count; j++) {
                            genStmt(gen, cases->items[i].statements->items[j]);
                        }
                    }
                    endScope(gen);
                    
                    writeChunk(gen->chunk, OP_JUMP, stmt->line);
                    writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
                    if (switchCtx.breakCount == switchCtx.breakCapacity) {
                        switchCtx.breakCapacity *= 2;
                        switchCtx.breakJumps = (int*)realloc(switchCtx.breakJumps, sizeof(int) * switchCtx.breakCapacity);
                    }
                    switchCtx.breakJumps[switchCtx.breakCount++] = gen->chunk->count - 2;
                    
                    // Patch nextJump
                    int patchNext = gen->chunk->count - nextJump - 2;
                    gen->chunk->code[nextJump] = (patchNext >> 8) & 0xff;
                    gen->chunk->code[nextJump+1] = patchNext & 0xff;
                    writeChunk(gen->chunk, OP_POP, stmt->line); // Pop bool (from jump_if_false)
                }
            }
            
            // Default
            writeChunk(gen->chunk, OP_POP, stmt->line); // Pop switch value
            if (stmt->as.switch_stmt.default_case) {
                 beginScope(gen);
                 for (int i=0; i < stmt->as.switch_stmt.default_case->count; i++) {
                     genStmt(gen, stmt->as.switch_stmt.default_case->items[i]);
                 }
                 endScope(gen);
            }
            
            // Patch end & break jumps
            for (int i=0; i < switchCtx.breakCount; i++) {
                int patch = gen->chunk->count - switchCtx.breakJumps[i] - 2;
                gen->chunk->code[switchCtx.breakJumps[i]] = (patch >> 8) & 0xff;
                gen->chunk->code[switchCtx.breakJumps[i]+1] = patch & 0xff;
            }
            free(switchCtx.breakJumps);
            gen->compiler->loop = switchCtx.enclosing;
            break;
        }
        case STMT_RESILIENT: {
            int startIp = gen->chunk->count;
            int entryDepth = gen->compiler->localCount;
            
            // Push scope if it has declarations
            beginScope(gen);
            
            if (stmt->as.resilient.body) {
                for (int i=0; i < stmt->as.resilient.body->count; i++) {
                    genStmt(gen, stmt->as.resilient.body->items[i]);
                }
            }
            
            endScope(gen);
            
            writeChunk(gen->chunk, OP_JUMP, stmt->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int skipRecoveryJump = gen->chunk->count - 2;

            int endIp = gen->chunk->count;
            int handlerIp = gen->chunk->count;

            // The handler dispatch pushed the exception value;
            // bind it to the recovery variable when declared
            // (mirrors OP_CATCH + addLocal in try/catch), else pop.
            beginScope(gen);
            if (stmt->as.resilient.recovery_var) {
                addLocal(gen, stmt->as.resilient.recovery_var);
            } else {
                writeChunk(gen->chunk, OP_POP, stmt->line);
            }
            if (stmt->as.resilient.recoveryBody) {
                for (int i=0; i < stmt->as.resilient.recoveryBody->count; i++) {
                    genStmt(gen, stmt->as.resilient.recoveryBody->items[i]);
                }
            }
            endScope(gen);
            
            int patchSkip = gen->chunk->count - skipRecoveryJump - 2;
            gen->chunk->code[skipRecoveryJump] = (patchSkip >> 8) & 0xff;
            gen->chunk->code[skipRecoveryJump+1] = patchSkip & 0xff;

            addExceptionHandlerWithDepth(gen->chunk, startIp, endIp, handlerIp, entryDepth);
            break;
        }
        case STMT_THROW: {
            genExpr(gen, stmt->as.throw_stmt.value);
            writeChunk(gen->chunk, OP_THROW, stmt->line);
            break;
        }
        case STMT_TRY_CATCH: {
            int entryDepth = gen->compiler->localCount;
            writeChunk(gen->chunk, OP_TRY, stmt->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int catchJump = gen->chunk->count - 2;
            
            int tryStart = gen->chunk->count;
            beginScope(gen);
            if (stmt->as.try_catch.try_block) {
                for (int i=0; i < stmt->as.try_catch.try_block->count; i++) {
                    genStmt(gen, stmt->as.try_catch.try_block->items[i]);
                }
            }
            endScope(gen);
            writeChunk(gen->chunk, OP_END_TRY, stmt->line);
            int tryEnd = gen->chunk->count;
            
            writeChunk(gen->chunk, OP_JUMP, stmt->line);
            writeChunk(gen->chunk, 0xff, 0); writeChunk(gen->chunk, 0xff, 0);
            int endJump = gen->chunk->count - 2;
            
            int handlerIp = gen->chunk->count;
            int patchCatch = handlerIp - catchJump - 2;
            gen->chunk->code[catchJump] = (patchCatch >> 8) & 0xff;
            gen->chunk->code[catchJump+1] = patchCatch & 0xff;
            
            writeChunk(gen->chunk, OP_CATCH, stmt->line);
            beginScope(gen);
            if (stmt->as.try_catch.catch_var) {
                addLocal(gen, stmt->as.try_catch.catch_var);
            } else {
                writeChunk(gen->chunk, OP_POP, stmt->line);
            }
            if (stmt->as.try_catch.catch_block) {
                for (int i=0; i < stmt->as.try_catch.catch_block->count; i++) {
                    genStmt(gen, stmt->as.try_catch.catch_block->items[i]);
                }
            }
            endScope(gen);
            
            int patchEnd = gen->chunk->count - endJump - 2;
            gen->chunk->code[endJump] = (patchEnd >> 8) & 0xff;
            gen->chunk->code[endJump+1] = patchEnd & 0xff;

            if (stmt->as.try_catch.finally_block) {
                beginScope(gen);
                for (int i = 0; i < stmt->as.try_catch.finally_block->count; i++) {
                    genStmt(gen, stmt->as.try_catch.finally_block->items[i]);
                }
                endScope(gen);
            }

            addExceptionHandlerWithDepth(gen->chunk, tryStart, tryEnd, handlerIp, entryDepth);
            break; 
        }
        case STMT_USE_DECL: {
             // as.use_decl.modules (StringList)
             if (stmt->as.use_decl.modules) {
                 for (int i=0; i < stmt->as.use_decl.modules->count; i++) {
                     char* mod = stmt->as.use_decl.modules->items[i];
                     Value modVal = OBJ_VAL(copyString(mod, strlen(mod)));
                     int modConst = addConstant(gen->chunk, modVal);
                     emitConstOpIdx(gen, OP_USE, OP_USE_LONG, modConst, stmt->line);
                 }
             }
             break;
        }
        case STMT_CLASS_DECL: {
            Value nameVal = OBJ_VAL(copyString(stmt->as.class_decl.name, strlen(stmt->as.class_decl.name)));
            int nameConst = addConstant(gen->chunk, nameVal);
            emitConstOpIdx(gen, OP_CLASS, OP_CLASS_LONG, nameConst, stmt->line);
            
            int classLocalSlot = -1;
            bool isLocalClass = (gen->compiler->scopeDepth > 0);
            if (isLocalClass) {
                 addLocal(gen, stmt->as.class_decl.name);
                 classLocalSlot = gen->compiler->localCount - 1;
            } else {
                 emitConstOpIdx(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameConst, stmt->line);
            }
            
            bool hasSuperclass = (stmt->as.class_decl.superclass != NULL);
            if (hasSuperclass) {
                genExpr(gen, stmt->as.class_decl.superclass);
                if (isLocalClass) {
                     writeChunk(gen->chunk, OP_GET_LOCAL, stmt->line);
                     writeChunk(gen->chunk, (uint8_t)classLocalSlot, stmt->line);
                } else {
                     emitConstOpIdx(gen, OP_GET_GLOBAL, OP_GET_GLOBAL_LONG, nameConst, stmt->line);
                }
                writeChunk(gen->chunk, OP_INHERIT, stmt->line);
                beginScope(gen);
                addLocal(gen, "super");
            }

            // Instance field initializers (`let y = 42;` in a
            // class body) were silently dropped before: the
            // var-decl is skipped in the loop below, so reads
            // failed with "Undefined property". They now run as
            // this.<field> assignments at the front of init
            // (synthesized when the class has no explicit init).
            Stmt* initMethod = NULL;
            bool hasFieldInits = false;
            if (stmt->as.class_decl.methods) {
                for (int i = 0; i < stmt->as.class_decl.methods->count; i++) {
                    Stmt* m = stmt->as.class_decl.methods->items[i];
                    if (m->type == STMT_VAR_DECL && !m->as.var_decl.isStatic &&
                        m->as.var_decl.initializer) {
                        hasFieldInits = true;
                    } else if (m->type == STMT_FUNC_DECL && m->as.func_decl.name &&
                               strcmp(m->as.func_decl.name, "init") == 0) {
                        initMethod = m;
                    }
                }
            }

            // Methods
            if (stmt->as.class_decl.methods) {
                if (isLocalClass) {
                     writeChunk(gen->chunk, OP_GET_LOCAL, stmt->line);
                     writeChunk(gen->chunk, (uint8_t)classLocalSlot, stmt->line);
                } else {
                     emitConstOpIdx(gen, OP_GET_GLOBAL, OP_GET_GLOBAL_LONG, nameConst, stmt->line);
                }
                
                if (hasFieldInits && !initMethod) {
                    StmtList* initBody = createStmtList();
                    appendFieldInitAssignments(initBody, stmt->as.class_decl.methods, false);
                    Stmt* initFn = createFuncDeclStmt("init", createStringList(), initBody,
                                                      false, ACCESS_PUBLIC, false, false, NULL, NULL, NULL, stmt->line, 0);
                    genFunction(gen, initFn, false);
                    freeStmt(initFn);
                    Value mNameVal = OBJ_VAL(copyString("init", 4));
                    emitConstOp(gen, OP_METHOD, OP_METHOD_LONG, mNameVal, stmt->line);
                }

                for (int i=0; i < stmt->as.class_decl.methods->count; i++) {
                     Stmt* methodStmt = stmt->as.class_decl.methods->items[i];
                     if (methodStmt->type == STMT_VAR_DECL) {
                         if (methodStmt->as.var_decl.isStatic && methodStmt->as.var_decl.initializer) {
                              writeChunk(gen->chunk, OP_DUP, methodStmt->line);
                              genExpr(gen, methodStmt->as.var_decl.initializer);
                              Value fNameVal = OBJ_VAL(copyString(methodStmt->as.var_decl.name, strlen(methodStmt->as.var_decl.name)));
                              emitConstOp(gen, OP_SET_PROPERTY, OP_SET_PROPERTY_LONG, fNameVal, methodStmt->line);
                              writeChunk(gen->chunk, OP_POP, methodStmt->line); // pop the returned value of SET_PROPERTY
                         }
                         continue;
                     }
                     
                     if (hasFieldInits && methodStmt == initMethod) {
                         // Emit the user's init with field
                         // assignments prepended. Body items move
                         // into a new list (original body nulled);
                         // params are borrowed from the user stmt.
                         StmtList* merged = createStmtList();
                         appendFieldInitAssignments(merged, stmt->as.class_decl.methods, false);
                         StmtList* userBody = methodStmt->as.func_decl.body;
                         if (userBody) {
                             for (int j = 0; j < userBody->count; j++) {
                                 appendStmt(merged, userBody->items[j]);
                             }
                             userBody->count = 0; // items moved out
                         }
                         methodStmt->as.func_decl.body = NULL;
                         // Free the emptied shell list itself
                         // (its items moved into merged above);
                         // leaving it to the nulled pointer leaks
                         // the list struct + items array.
                         free(userBody->items);
                         free(userBody);
                         Stmt* shell = createFuncDeclStmt("init", methodStmt->as.func_decl.params, merged,
                                                          methodStmt->as.func_decl.isAsync,
                                                          methodStmt->as.func_decl.access,
                                                          methodStmt->as.func_decl.isStatic,
                                                          methodStmt->as.func_decl.isAbstract,
                                                          NULL, NULL, NULL, methodStmt->line, 0);
                         genFunction(gen, shell, false);
                         shell->as.func_decl.params = NULL; // borrowed
                         freeStmt(shell);
                     } else {
                         // Pass false to not define local/global var, just leave closure on stack
                         genFunction(gen, methodStmt, false);
                     }
                     
                     Value mNameVal = OBJ_VAL(copyString(methodStmt->as.func_decl.name, strlen(methodStmt->as.func_decl.name)));
                     emitConstOp(gen, OP_METHOD, OP_METHOD_LONG, mNameVal, methodStmt->line);
                }
                writeChunk(gen->chunk, OP_POP, stmt->line); // Pop class
            }

            if (hasSuperclass) {
                endScope(gen);
            }
            break;
        }
        case STMT_INTERFACE_DECL: {
            Value nameVal = OBJ_VAL(copyString(stmt->as.interface_decl.name, strlen(stmt->as.interface_decl.name)));
            int nameConst = addConstant(gen->chunk, nameVal);
            emitConstOpIdx(gen, OP_INTERFACE, OP_INTERFACE_LONG, nameConst, stmt->line);
            
             // Define
            if (gen->compiler->scopeDepth > 0) {
                 addLocal(gen, stmt->as.interface_decl.name);
            } else {
                 emitConstOpIdx(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameConst, stmt->line);
            }
            break;
        }
        case STMT_TRAIT_DECL: {
            Value nameVal = OBJ_VAL(copyString(stmt->as.trait_decl.name, strlen(stmt->as.trait_decl.name)));
            int nameConst = addConstant(gen->chunk, nameVal);
            emitConstOpIdx(gen, OP_TRAIT, OP_TRAIT_LONG, nameConst, stmt->line);
            
             // Define
            if (gen->compiler->scopeDepth > 0) {
                 addLocal(gen, stmt->as.trait_decl.name);
            } else {
                 emitConstOpIdx(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameConst, stmt->line);
            }
            
            // Methods
            if (stmt->as.trait_decl.methods) {
                // Load trait for methods
                if (gen->compiler->scopeDepth == 0) {
                     emitConstOpIdx(gen, OP_GET_GLOBAL, OP_GET_GLOBAL_LONG, nameConst, stmt->line);
                } else {
                     writeChunk(gen->chunk, OP_GET_LOCAL, stmt->line);
                     writeChunk(gen->chunk, (uint8_t)(gen->compiler->localCount - 1), stmt->line);
                }
                
                for (int i=0; i < stmt->as.trait_decl.methods->count; i++) {
                     // Pass false to not define local/global var, just leave closure on stack
                     genFunction(gen, stmt->as.trait_decl.methods->items[i], false);
                     
                     Stmt* methodStmt = stmt->as.trait_decl.methods->items[i];
                     Value mNameVal = OBJ_VAL(copyString(methodStmt->as.func_decl.name, strlen(methodStmt->as.func_decl.name)));
                     int mNameConst = addConstant(gen->chunk, mNameVal);
                     emitConstOpIdx(gen, OP_METHOD, OP_METHOD_LONG, mNameConst, stmt->line);
                }
                writeChunk(gen->chunk, OP_POP, stmt->line); // Pop trait
            }
            break;
        }
        case STMT_CONTEXT_DECL: {
            Value nameVal = OBJ_VAL(copyString(stmt->as.context_decl.name, strlen(stmt->as.context_decl.name)));
            int nameConst = addConstant(gen->chunk, nameVal);
            emitConstOpIdx(gen, OP_CONTEXT, OP_CONTEXT_LONG, nameConst, stmt->line);
            
            // Generate layers (OP_LAYER finds the context below
            // on the stack and registers into it).
            StmtList* layers = stmt->as.context_decl.layers;
            if (layers) {
                gen->contextDepth++;
                for (int i = 0; i < layers->count; i++) {
                    genStmt(gen, layers->items[i]);
                }
                gen->contextDepth--;
            }
            
            // Define context
            if (gen->compiler->scopeDepth > 0) {
                addLocal(gen, stmt->as.context_decl.name);
            } else {
                emitConstOpIdx(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameConst, stmt->line);
            }
            break;
        }
        case STMT_LAYER_DECL: {
            Value nameVal = OBJ_VAL(copyString(stmt->as.layer_decl.name, strlen(stmt->as.layer_decl.name)));
            int nameConst = addConstant(gen->chunk, nameVal);
            emitConstOpIdx(gen, OP_LAYER, OP_LAYER_LONG, nameConst, stmt->line);
            
            // Generate methods
            StmtList* methods = stmt->as.layer_decl.methods;
            if (methods) {
                for (int i = 0; i < methods->count; i++) {
                    genFunction(gen, methods->items[i], false);
                    Stmt* methodStmt = methods->items[i];
                    Value mNameVal = OBJ_VAL(copyString(methodStmt->as.func_decl.name, strlen(methodStmt->as.func_decl.name)));
                    int mNameConst = addConstant(gen->chunk, mNameVal);
                    emitConstOpIdx(gen, OP_METHOD, OP_METHOD_LONG, mNameConst, methodStmt->line);
                }
            }
            
            if (gen->contextDepth > 0) {
                // OP_LAYER already registered the layer in the
                // context below it; just pop the stack copy.
                writeChunk(gen->chunk, OP_POP, stmt->line);
            } else {
                // Top-level layer: bind its name so `activate`
                // statements can find it (OP_DEFINE_GLOBAL pops).
                emitConstOpIdx(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameConst, stmt->line);
            }
            break;
        }
        case STMT_ACTIVATE: {
            genExpr(gen, stmt->as.activate_stmt.contextExpr);
            writeChunk(gen->chunk, OP_ACTIVATE, stmt->line);
            
            if (stmt->as.activate_stmt.body) {
                for (int i = 0; i < stmt->as.activate_stmt.body->count; i++) {
                    genStmt(gen, stmt->as.activate_stmt.body->items[i]);
                }
            }
            
            writeChunk(gen->chunk, OP_END_ACTIVATE, stmt->line);
            break;
        }

        case STMT_INTENT_DECL: {
            Value nameVal = OBJ_VAL(copyString(stmt->as.intent_decl.name, strlen(stmt->as.intent_decl.name)));
            int nameConst = addConstant(gen->chunk, nameVal);
            emitConstOpIdx(gen, OP_INTENT, OP_INTENT_LONG, nameConst, stmt->line);
            
            // Param count
            int paramCount = stmt->as.intent_decl.params ? stmt->as.intent_decl.params->count : 0;
            emitInt(gen, paramCount, stmt->line);
            
            if (gen->compiler->scopeDepth > 0) {
                 addLocal(gen, stmt->as.intent_decl.name);
            } else {
                 emitConstOpIdx(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameConst, stmt->line);
            }
            break;
        }

        case STMT_RESOLVER_DECL: {
            Value nameVal = OBJ_VAL(copyString(stmt->as.resolver_decl.name, strlen(stmt->as.resolver_decl.name)));
            int nameConst = addConstant(gen->chunk, nameVal);
            
            Value targetVal = OBJ_VAL(copyString(stmt->as.resolver_decl.targetIntent, strlen(stmt->as.resolver_decl.targetIntent)));
            int targetConst = addConstant(gen->chunk, targetVal);
            
            // Generate Closure for Resolver Body
            Compiler funcCompiler;
            initCompiler(gen, &funcCompiler, COMP_FUNCTION);
            
            push(&vm, OBJ_VAL(funcCompiler.function));
            funcCompiler.function->name = copyString(stmt->as.resolver_decl.name, strlen(stmt->as.resolver_decl.name));
            pop(&vm);

            beginScope(gen);
            
            // Pattern positions become handler parameters
            // (positional locals), mirroring funcDecl handling.
            // Literal positions get a placeholder local so binder
            // slots stay aligned with argument positions.
            ExprList *patterns = stmt->as.resolver_decl.patterns;
            if (patterns) {
                for (int i = 0; i < patterns->count; i++) {
                    Expr *pat = patterns->items[i];
                    if (funcCompiler.function->arity >= 255) {
                        fprintf(stderr, "Error at line %d: Can't have more than 255 parameters.\n", stmt->line);
                        gen->hadError = true;
                        break;
                    }
                    funcCompiler.function->arity++;
                    if (pat && pat->type == EXPR_VARIABLE) {
                        addLocal(gen, pat->as.variable.name);
                    } else {
                        addLocal(gen, "");
                    }
                }
            }
            
            if (stmt->as.resolver_decl.body) {
                 for (int i=0; i < stmt->as.resolver_decl.body->count; i++) {
                    genStmt(gen, stmt->as.resolver_decl.body->items[i]);
                }
            }
            ObjFunction* function = endCompiler(gen, false);
            Value funcVal = OBJ_VAL(function);
            emitConstOp(gen, OP_CLOSURE, OP_CLOSURE_LONG, funcVal, stmt->line);
            for (int i = 0; i < function->upvalueCount; i++) {
                writeChunk(gen->chunk, funcCompiler.upvalues[i].isLocal ? 1 : 0, stmt->line);
                writeChunk(gen->chunk, funcCompiler.upvalues[i].index, stmt->line);
            }
            
            // Emit Resolver instruction
            emitConstOpIdx(gen, OP_RESOLVER, OP_RESOLVER_LONG, nameConst, stmt->line);
            emitInt(gen, targetConst, stmt->line); // Operand: targetIntent
            // Resolver patterns: count, then per position either 0
            // (binder) or constantIndex+1 (literal matched by value).
            {
                int patCount = patterns ? patterns->count : 0;
                emitInt(gen, patCount, stmt->line);
                for (int i = 0; i < patCount; i++) {
                    Expr *pat = patterns->items[i];
                    if (pat && pat->type == EXPR_LITERAL) {
                        int ci = addConstant(gen->chunk, pat->as.literal.value);
                        emitInt(gen, ci + 1, stmt->line);
                    } else {
                        emitInt(gen, 0, stmt->line);
                    }
                }
            }
            
            if (gen->compiler->scopeDepth > 0) {
                 addLocal(gen, stmt->as.resolver_decl.name);
            } else {
                 emitConstOpIdx(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameConst, stmt->line);
            }
            break;
        }

        case STMT_ACTOR_DECL: {
            // Actors compile onto the class machinery: the actor
            // name binds a class, instances are created by calling
            // it, field initializers run in a synthesized init
            // method, and receive handlers become methods named
            // receive$<Tag> / receive$type:<Type> / receive$* that
            // OP_ACTOR_SEND / OP_ACTOR_REQUEST dispatch to.
            Value nameVal = OBJ_VAL(copyString(stmt->as.actor_decl.name, strlen(stmt->as.actor_decl.name)));
            int nameConst = addConstant(gen->chunk, nameVal);
            emitConstOpIdx(gen, OP_CLASS, OP_CLASS_LONG, nameConst, stmt->line);

            int classLocalSlot = -1;
            bool isLocalClass = (gen->compiler->scopeDepth > 0);
            if (isLocalClass) {
                 addLocal(gen, stmt->as.actor_decl.name);
                 classLocalSlot = gen->compiler->localCount - 1;
            } else {
                 emitConstOpIdx(gen, OP_DEFINE_GLOBAL, OP_DEFINE_GLOBAL_LONG, nameConst, stmt->line);
            }

            // Load the class so methods can be attached.
            if (isLocalClass) {
                 writeChunk(gen->chunk, OP_GET_LOCAL, stmt->line);
                 writeChunk(gen->chunk, (uint8_t)classLocalSlot, stmt->line);
            } else {
                 emitConstOpIdx(gen, OP_GET_GLOBAL, OP_GET_GLOBAL_LONG, nameConst, stmt->line);
            }

            // Synthesized init: this.<field> = <initializer|null>
            // per declared field. Initializer exprs are moved out
            // of the field stmts (which are nulled) into this body.
            {
                StmtList* initBody = createStmtList();
                appendFieldInitAssignments(initBody, stmt->as.actor_decl.fields, true);
                Stmt* initFn = createFuncDeclStmt("init", createStringList(), initBody,
                                                  false, ACCESS_PUBLIC, false, false, NULL, NULL, NULL, stmt->line, 0);
                genFunction(gen, initFn, false);
                freeStmt(initFn);
                Value mNameVal = OBJ_VAL(copyString("init", 4));
                emitConstOp(gen, OP_METHOD, OP_METHOD_LONG, mNameVal, stmt->line);
            }

            // Receive handlers -> methods (see actorDispatch).
            StmtList* receives = stmt->as.actor_decl.receives;
            if (receives) {
                for (int i = 0; i < receives->count; i++) {
                    Stmt* recv = receives->items[i];
                    ReceiveStmt* r = &recv->as.receive_stmt;
                    StringList* params = createStringList();
                    char mName[512];
                    if (r->messageVar) {
                        appendString(params, r->messageVar);
                        if (r->messageType && strcmp(r->messageType, "any") != 0) {
                            snprintf(mName, sizeof(mName), "receive$type:%s", r->messageType);
                        } else {
                            snprintf(mName, sizeof(mName), "receive$*");
                        }
                    } else {
                        snprintf(mName, sizeof(mName), "receive$%s",
                                 r->messageType ? r->messageType : "");
                    }
                    Stmt* fn = createFuncDeclStmt(mName, params, r->body,
                                                  false, ACCESS_PUBLIC, false, false, NULL, NULL, NULL, recv->line, 0);
                    genFunction(gen, fn, false);
                    // Body is borrowed from the receive stmt; detach
                    // it before freeing the synthesized shell.
                    fn->as.func_decl.body = NULL;
                    freeStmt(fn);
                    Value mNameVal = OBJ_VAL(copyString(mName, (int)strlen(mName)));
                    emitConstOp(gen, OP_METHOD, OP_METHOD_LONG, mNameVal, recv->line);
                }
            }

            writeChunk(gen->chunk, OP_POP, stmt->line); // Pop class
            break;
        }

        case STMT_RECEIVE:
            // Only reachable if a receive block escapes the actor
            // parser checks; the parser rejects those. No-op here.
            break;
            
        default: break;
    }
}

bool generateBytecodeEx(StmtList* statements, ObjFunction* function, bool exprAsPrint);

bool generateBytecode(StmtList* statements, ObjFunction* function) {
    return generateBytecodeEx(statements, function, false);
}

bool generateBytecodeEx(StmtList* statements, ObjFunction* function, bool exprAsPrint) {
    BytecodeGen gen;
    Compiler compiler;
    
    gen.compiler = &compiler;
    gen.chunk = &function->chunk;
    gen.hadError = false;
    gen.contextDepth = 0;
    gen.exprAsPrint = exprAsPrint;
    
    compiler.enclosing = NULL;
    compiler.function = function; 
    compiler.isMethod = false;
    compiler.type = COMP_SCRIPT; 
    compiler.localCount = 0;
    compiler.scopeDepth = 0;
    compiler.loop = NULL;
    
    compiler.locals[compiler.localCount].depth = 0;
    compiler.locals[compiler.localCount].name = "";
    compiler.locals[compiler.localCount].isCaptured = false;
    compiler.localCount++;

    if (statements) {
        for (int i = 0; i < statements->count; i++) {
            genStmt(&gen, statements->items[i]);
            if (gen.hadError) break;
        }
    }
    
    writeChunk(gen.chunk, OP_NIL, 0);
    writeChunk(gen.chunk, OP_RETURN, 0);
    
    return !gen.hadError;
}
