// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-22
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include "../../include/ir.h"
#include "../../include/ast.h"
#include "../../include/object.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct {
    IRModule* module;
    IRFunction* currentFunc;
    IRBasicBlock* currentBlock;
    
    // Scope-stack symbol table: Name -> SSA Index or Memory Location.
    // Entries are pushed on declaration and popped on scope exit
    // (blocks, branches, loops, function bodies). Lookup scans from
    // the innermost entry outward to symbolBase (the enclosing
    // function's floor), so inner declarations shadow outer ones and
    // same-named variables in sibling scopes or different functions
    // never interfere. Source-level variables live only in this
    // table; temporaries are SSA registers from newReg() and are
    // managed entirely separately.
    struct {
       char* name;
       int ssaVal;
       bool isAlloca;
    } *symbols;
    int symbolCount;
    int symbolCapacity;
    int symbolBase;

    int nextReg;
} IRGen;

static int newReg(IRGen* gen) {
    int r = gen->nextReg++;
    if (r >= gen->currentFunc->nextSsaVal) {
        gen->currentFunc->nextSsaVal = r + 1;
    }
    return r;
}

static bool isBlockTerminated(IRBasicBlock* block) {
    if (!block || !block->last) return false;
    IROpcode op = block->last->opcode;
    return op == IR_OP_RETURN || op == IR_OP_JUMP || op == IR_OP_JUMP_IF;
}

static void popSymbolsTo(IRGen* gen, int targetCount) {
    while (gen->symbolCount > targetCount) {
        gen->symbolCount--;
        free(gen->symbols[gen->symbolCount].name);
        gen->symbols[gen->symbolCount].name = NULL;
    }
}

static void emit(IRGen* gen, IRInstruction* instr) {
    if (!gen->currentBlock->first) {
        gen->currentBlock->first = instr;
    } else {
        gen->currentBlock->last->next = instr;
        instr->prev = gen->currentBlock->last;
    }
    gen->currentBlock->last = instr;
}

static void addSymbol(IRGen* gen, const char* name, int ssaVal, bool isAlloca) {
    if (!name) return;
    if (gen->symbolCount >= gen->symbolCapacity) {
        gen->symbolCapacity = gen->symbolCapacity == 0 ? 64 : gen->symbolCapacity * 2;
        gen->symbols = realloc(gen->symbols, sizeof(*gen->symbols) * (size_t)gen->symbolCapacity);
    }
    gen->symbols[gen->symbolCount].name = strdup(name);
    gen->symbols[gen->symbolCount].ssaVal = ssaVal;
    gen->symbols[gen->symbolCount].isAlloca = isAlloca;
    gen->symbolCount++;
}

static int visitExpr(IRGen* gen, Expr* expr) {
    if (!expr) return -1;

    switch (expr->type) {
        case EXPR_LITERAL: {
            int r = newReg(gen);
            IRInstruction* instr = createIRInstruction(IR_OP_CONST, r);
            IROperand op;
            op.type = OPERAND_CONST;
            op.as.constant = expr->as.literal.value;
            addOperand(instr, op);
            emit(gen, instr);
            return r;
        }

        case EXPR_GROUPING:
            return visitExpr(gen, expr->as.grouping.expression);

        case EXPR_UNARY: {
            int right = visitExpr(gen, expr->as.unary.right);
            if (right == -1 || !expr->as.unary.operator) return -1;
            IROpcode opcode;
            if (strcmp(expr->as.unary.operator, "-") == 0) opcode = IR_OP_NEG;
            else if (strcmp(expr->as.unary.operator, "!") == 0) opcode = IR_OP_NOT;
            else return -1;
            int r = newReg(gen);
            IRInstruction* instr = createIRInstruction(opcode, r);
            IROperand opR;
            opR.type = OPERAND_VAL; opR.as.ssaVal = right;
            addOperand(instr, opR);
            emit(gen, instr);
            return r;
        }

        case EXPR_BINARY: {
            int left = visitExpr(gen, expr->as.binary.left);
            int right = visitExpr(gen, expr->as.binary.right);
            if (left == -1 || right == -1 || !expr->as.binary.operator) return -1;

            const char* op = expr->as.binary.operator;
            IROpcode opcode;
            bool negateResult = false;
            if (strcmp(op, "+") == 0) opcode = IR_OP_ADD;
            else if (strcmp(op, "-") == 0) opcode = IR_OP_SUB;
            else if (strcmp(op, "*") == 0) opcode = IR_OP_MUL;
            else if (strcmp(op, "/") == 0) opcode = IR_OP_DIV;
            else if (strcmp(op, "<") == 0) opcode = IR_OP_CMP_LT;
            else if (strcmp(op, ">") == 0) opcode = IR_OP_CMP_GT;
            else if (strcmp(op, "==") == 0) opcode = IR_OP_CMP_EQ;
            else if (strcmp(op, "!=") == 0) { opcode = IR_OP_CMP_EQ; negateResult = true; }
            else if (strcmp(op, "<=") == 0) { opcode = IR_OP_CMP_GT; negateResult = true; }
            else if (strcmp(op, ">=") == 0) { opcode = IR_OP_CMP_LT; negateResult = true; }
            else {
                fprintf(stderr, "Unsupported IR operator: %s\n", op);
                return -1;
            }

            int r = newReg(gen);
            IRInstruction* instr = createIRInstruction(opcode, r);
            IROperand opL, opR;
            opL.type = OPERAND_VAL; opL.as.ssaVal = left;
            opR.type = OPERAND_VAL; opR.as.ssaVal = right;
            addOperand(instr, opL);
            addOperand(instr, opR);
            emit(gen, instr);
            if (negateResult) {
                int nr = newReg(gen);
                IRInstruction* notInstr = createIRInstruction(IR_OP_NOT, nr);
                IROperand opVal;
                opVal.type = OPERAND_VAL; opVal.as.ssaVal = r;
                addOperand(notInstr, opVal);
                emit(gen, notInstr);
                return nr;
            }
            return r;
        }

        case EXPR_VARIABLE: {
            for (int i = gen->symbolCount - 1; i >= gen->symbolBase; i--) {
                if (strcmp(gen->symbols[i].name, expr->as.variable.name) == 0) {
                    if (gen->symbols[i].isAlloca) {
                        int r = newReg(gen);
                        IRInstruction* instr = createIRInstruction(IR_OP_LOAD_VAR, r);
                        IROperand op;
                        op.type = OPERAND_VAL; op.as.ssaVal = gen->symbols[i].ssaVal;
                        addOperand(instr, op);
                        emit(gen, instr);
                        return r;
                    }
                    return gen->symbols[i].ssaVal;
                }
            }
            fprintf(stderr, "Undefined IR variable: %s\n", expr->as.variable.name);
            return -1;
        }

        case EXPR_ASSIGN: {
             int val = visitExpr(gen, expr->as.assign.value);
             if (val == -1) return -1;
             for (int i = gen->symbolCount - 1; i >= gen->symbolBase; i--) {
                if (strcmp(gen->symbols[i].name, expr->as.assign.name) == 0) {
                    if (gen->symbols[i].isAlloca) {
                        IRInstruction* instr = createIRInstruction(IR_OP_STORE_VAR, -1);
                        IROperand opDst, opVal;
                        opDst.type = OPERAND_VAL; opDst.as.ssaVal = gen->symbols[i].ssaVal;
                        opVal.type = OPERAND_VAL; opVal.as.ssaVal = val;
                        addOperand(instr, opDst);
                        addOperand(instr, opVal);
                        emit(gen, instr);
                    } else {
                        gen->symbols[i].ssaVal = val;
                    }
                    return val;
                }
            }
            return -1;
        }

        case EXPR_CALL: {
            int callee = visitExpr(gen, expr->as.call.callee);
            if (callee == -1) return -1;
            int r = newReg(gen);
            IRInstruction* instr = createIRInstruction(IR_OP_CALL, r);
            IROperand opCallee;
            opCallee.type = OPERAND_VAL; opCallee.as.ssaVal = callee;
            addOperand(instr, opCallee);
            
            if (expr->as.call.arguments) {
                for (int i = 0; i < expr->as.call.arguments->count; i++) {
                    int argVal = visitExpr(gen, expr->as.call.arguments->items[i]);
                    if (argVal == -1) {
                        free(instr->operands);
                        free(instr);
                        return -1;
                    }
                    IROperand opArg;
                    opArg.type = OPERAND_VAL; opArg.as.ssaVal = argVal;
                    addOperand(instr, opArg);
                }
            }
            emit(gen, instr);
            return r;
        }

        case EXPR_AWAIT: {
             int val = visitExpr(gen, expr->as.await_expr.expression);
             int r = newReg(gen);
             
             if (gen->currentFunc->isAsync) {
                 IRInstruction* instr = createIRInstruction(IR_OP_AWAIT, r);
                 IROperand op;
                 op.type = OPERAND_VAL; op.as.ssaVal = val;
                 addOperand(instr, op);
                 emit(gen, instr);
             } else {
                 // Sync wait: CALL prox_rt_run_and_wait(val)
                 // NOTE: We rely on the backend to know about this function,
                 // OR we can add IR_OP_CALL?
                 // But IR_OP_CALL takes a function name? 
                 // Our IR_OP_CALL structure might not be flexible enough yet?
                 // Let's check irOpName/ir definitions.
                 // IR_OP_CALL usually calls user functions.
                 // We need to call a runtime function.
                 // Use IR_OP_CALL with a special "name" or add IR_OP_RT_CALL?
                 // Or just assume IR_OP_CALL with string "prox_rt_run_and_wait" works 
                 // provided we expose it in backend/runtime.
                 // But IR_OP_CALL operands usually: 0=Func, 1..N=Args.
                 // IR_OP_CALL definition:
                 // operand[0] = function name (literal?) or pointer?
                 // Let's assume operand[0] is CONST string name for now for external calls.
                 
                 // However, ir_gen.c doesn't support generic calls well yet (visitExpr->EXPR_CALL missing?)
                 // Let's look at implementation of visitExpr for EXPR_CALL... OH WAIT.
                 // I am looking at ir_gen.c and EXPR_CALL is NOT implemented in the snippet I viewed!
                 // The snippet had EXPR_LITERAL, BINARY, VAR, ASSIGN. NO EXPR_CALL.
                 // So I need to implement a hack for calling runtime helper using IR_OP_CALL logic manually.
                 
                 // IRInstruction* instr = createIRInstruction(IR_OP_CALL, r);
                 // IROperand opFunc, opArg;
                 
                 // Op 0: Function Name
                 // opFunc.type = OPERAND_CONST;
                 // opFunc.as.constant = OBJ_VAL(copyString("prox_rt_run_and_wait", 20)); 
                 // Wait, can't easily create ObjString here without VM?
                 // Constants in IR are `Value`. `copyString` needs VM.
                 // Hack: Pass raw string pointer if allowed? NO.
                 // Alternative: Define a new IR opcode IR_OP_AWAIT_SYNC.
                 // Easier.
                 // Actually, reusing IR_OP_AWAIT with a flag? or isAsync check in backend?
                 // Backend `emitInstruction` checks `CoroHdl`. 
                 // If `CoroHdl` is null, it returns.
                 // We can modify Backend to handle `IR_OP_AWAIT` when `CoroHdl` is null by generating the sync call!
                 
                 // YES! That is much cleaner.
                 // Keep IR_OP_AWAIT.
                 // In Backend, if CoroHdl is null, emit call to `prox_rt_run_and_wait`.
                 
                 IRInstruction* instrWait = createIRInstruction(IR_OP_AWAIT, r);
                 IROperand op;
                 op.type = OPERAND_VAL; op.as.ssaVal = val;
                 addOperand(instrWait, op);
                 emit(gen, instrWait);
             }
             return r;
        }

        default:
            return -1;
    }
}

static void visitStmt(IRGen* gen, Stmt* stmt) {
    if (!stmt) return;

    switch (stmt->type) {
        case STMT_VAR_DECL: {
            int initVal = -1;
            if (stmt->as.var_decl.initializer) {
                initVal = visitExpr(gen, stmt->as.var_decl.initializer);
            }

            // For simplicity, we use 'alloca' pattern initially
            int r = newReg(gen);
            IRInstruction* alloc = createIRInstruction(IR_OP_ALLOCA, r);
            emit(gen, alloc);

            if (initVal != -1) {
                IRInstruction* store = createIRInstruction(IR_OP_STORE_VAR, -1);
                IROperand opDst, opVal;
                opDst.type = OPERAND_VAL; opDst.as.ssaVal = r;
                opVal.type = OPERAND_VAL; opVal.as.ssaVal = initVal;
                addOperand(store, opDst);
                addOperand(store, opVal);
                emit(gen, store);
            }

            addSymbol(gen, stmt->as.var_decl.name, r, true);
            break;
        }

        case STMT_EXPRESSION:
            visitExpr(gen, stmt->as.expression.expression);
            break;

        case STMT_RETURN: {
            int retVal = -1;
            if (stmt->as.return_stmt.value) {
                retVal = visitExpr(gen, stmt->as.return_stmt.value);
            }
            IRInstruction* instr = createIRInstruction(IR_OP_RETURN, -1);
            if (retVal != -1) {
                IROperand op;
                op.type = OPERAND_VAL; op.as.ssaVal = retVal;
                addOperand(instr, op);
            }
            emit(gen, instr);
            break;
        }

        case STMT_IF: {
            int condReg = visitExpr(gen, stmt->as.if_stmt.condition);
            if (condReg == -1) break;
            
            IRBasicBlock* thenBlock = createIRBasicBlock(gen->currentFunc);
            IRBasicBlock* elseBlock = stmt->as.if_stmt.else_branch ? createIRBasicBlock(gen->currentFunc) : NULL;
            IRBasicBlock* mergeBlock = createIRBasicBlock(gen->currentFunc);

            // Conditional jump
            IRInstruction* ji = createIRInstruction(IR_OP_JUMP_IF, -1);
            IROperand opCond, opThen, opElse;
            opCond.type = OPERAND_VAL; opCond.as.ssaVal = condReg;
            opThen.type = OPERAND_BLOCK; opThen.as.block = thenBlock;
            opElse.type = OPERAND_BLOCK; opElse.as.block = elseBlock ? elseBlock : mergeBlock;
            addOperand(ji, opCond);
            addOperand(ji, opThen);
            addOperand(ji, opElse);
            emit(gen, ji);

            // 'then' branch (its own scope: declarations must not
            // leak into the else branch or the merge block)
            gen->currentBlock = thenBlock;
            {
                int savedSymbolCount = gen->symbolCount;
                visitStmt(gen, stmt->as.if_stmt.then_branch);
                popSymbolsTo(gen, savedSymbolCount);
            }
            if (!isBlockTerminated(gen->currentBlock)) {
                IRInstruction* jm = createIRInstruction(IR_OP_JUMP, -1);
                IROperand opM;
                opM.type = OPERAND_BLOCK; opM.as.block = mergeBlock;
                addOperand(jm, opM);
                emit(gen, jm);
            }

            // 'else' branch (own scope, as above)
            if (elseBlock) {
                gen->currentBlock = elseBlock;
                {
                    int savedSymbolCount = gen->symbolCount;
                    visitStmt(gen, stmt->as.if_stmt.else_branch);
                    popSymbolsTo(gen, savedSymbolCount);
                }
                if (!isBlockTerminated(gen->currentBlock)) {
                    IRInstruction* jm = createIRInstruction(IR_OP_JUMP, -1);
                    IROperand opM;
                    opM.type = OPERAND_BLOCK; opM.as.block = mergeBlock;
                    addOperand(jm, opM);
                    emit(gen, jm);
                }
            }

            gen->currentBlock = mergeBlock;
            break;
        }

        case STMT_WHILE: {
            IRBasicBlock* condBlock = createIRBasicBlock(gen->currentFunc);
            IRBasicBlock* loopBlock = createIRBasicBlock(gen->currentFunc);
            IRBasicBlock* afterBlock = createIRBasicBlock(gen->currentFunc);

            // Jump to condition
            IRInstruction* jc = createIRInstruction(IR_OP_JUMP, -1);
            IROperand opC;
            opC.type = OPERAND_BLOCK; opC.as.block = condBlock;
            addOperand(jc, opC);
            emit(gen, jc);

            // Condition block
            gen->currentBlock = condBlock;
            int condReg = visitExpr(gen, stmt->as.while_stmt.condition);
            IRInstruction* ji = createIRInstruction(IR_OP_JUMP_IF, -1);
            IROperand opCond, opLoop, opElse;
            opCond.type = OPERAND_VAL; opCond.as.ssaVal = condReg;
            opLoop.type = OPERAND_BLOCK; opLoop.as.block = loopBlock;
            opElse.type = OPERAND_BLOCK; opElse.as.block = afterBlock;
            addOperand(ji, opCond);
            addOperand(ji, opLoop);
            addOperand(ji, opElse);
            emit(gen, ji);

            // Loop body (own scope)
            gen->currentBlock = loopBlock;
            {
                int savedSymbolCount = gen->symbolCount;
                visitStmt(gen, stmt->as.while_stmt.body);
                popSymbolsTo(gen, savedSymbolCount);
            }
            if (!isBlockTerminated(gen->currentBlock)) {
                IRInstruction* jl = createIRInstruction(IR_OP_JUMP, -1);
                IROperand opBack;
                opBack.type = OPERAND_BLOCK; opBack.as.block = condBlock;
                addOperand(jl, opBack);
                emit(gen, jl);
            }

            gen->currentBlock = afterBlock;
            break;
        }

        case STMT_FOR: {
            // The initializer, condition, increment and body share one
            // scope (the loop variable must not leak past the loop).
            int savedSymbolCount = gen->symbolCount;
            if (stmt->as.for_stmt.initializer) {
                visitStmt(gen, stmt->as.for_stmt.initializer);
            }

            IRBasicBlock* condBlock = createIRBasicBlock(gen->currentFunc);
            IRBasicBlock* loopBlock = createIRBasicBlock(gen->currentFunc);
            IRBasicBlock* afterBlock = createIRBasicBlock(gen->currentFunc);

            IRInstruction* jc = createIRInstruction(IR_OP_JUMP, -1);
            IROperand opC;
            opC.type = OPERAND_BLOCK; opC.as.block = condBlock;
            addOperand(jc, opC);
            emit(gen, jc);

            gen->currentBlock = condBlock;
            int condReg = -1;
            if (stmt->as.for_stmt.condition) {
                condReg = visitExpr(gen, stmt->as.for_stmt.condition);
            } else {
                condReg = newReg(gen);
                IRInstruction* trueInstr = createIRInstruction(IR_OP_CONST, condReg);
                IROperand opTrue;
                opTrue.type = OPERAND_CONST; opTrue.as.constant = BOOL_VAL(true);
                addOperand(trueInstr, opTrue);
                emit(gen, trueInstr);
            }
            if (condReg != -1) {
                IRInstruction* ji = createIRInstruction(IR_OP_JUMP_IF, -1);
                IROperand opCond, opLoop, opElse;
                opCond.type = OPERAND_VAL; opCond.as.ssaVal = condReg;
                opLoop.type = OPERAND_BLOCK; opLoop.as.block = loopBlock;
                opElse.type = OPERAND_BLOCK; opElse.as.block = afterBlock;
                addOperand(ji, opCond);
                addOperand(ji, opLoop);
                addOperand(ji, opElse);
                emit(gen, ji);
            }

            gen->currentBlock = loopBlock;
            if (stmt->as.for_stmt.body) {
                visitStmt(gen, stmt->as.for_stmt.body);
            }
            if (stmt->as.for_stmt.increment) {
                visitExpr(gen, stmt->as.for_stmt.increment);
            }
            if (!isBlockTerminated(gen->currentBlock)) {
                IRInstruction* jl = createIRInstruction(IR_OP_JUMP, -1);
                IROperand opBack;
                opBack.type = OPERAND_BLOCK; opBack.as.block = condBlock;
                addOperand(jl, opBack);
                emit(gen, jl);
            }

            gen->currentBlock = afterBlock;
            popSymbolsTo(gen, savedSymbolCount);
            break;
        }

        case STMT_BLOCK: {
            int savedSymbolCount = gen->symbolCount;
            StmtList* list = stmt->as.block.statements;
            if (list) {
                for (int i = 0; i < list->count; i++) {
                    visitStmt(gen, list->items[i]);
                }
            }
            popSymbolsTo(gen, savedSymbolCount);
            break;
        }

        case STMT_FUNC_DECL: {
            // Save current context
            IRFunction* prevFunc = gen->currentFunc;
            IRBasicBlock* prevBlock = gen->currentBlock;
            int prevNextReg = gen->nextReg;
            int savedSymbolCount = gen->symbolCount;
            int savedSymbolBase = gen->symbolBase;
            
            // Create new function with isolated local symbol base
            IRFunction* func = createIRFunction(stmt->as.func_decl.name, stmt->as.func_decl.isAsync);
            gen->currentFunc = func;
            gen->currentBlock = createIRBasicBlock(func);
            gen->nextReg = 0;
            gen->symbolBase = savedSymbolCount;
            
            StringList* params = stmt->as.func_decl.params;
            if (params) {
                for(int i=0; i<params->count; i++) {
                     int r = newReg(gen);
                     addSymbol(gen, params->items[i], r, false);
                }
            }

            if (stmt->as.func_decl.body) {
                for (int i = 0; i < stmt->as.func_decl.body->count; i++) {
                    visitStmt(gen, stmt->as.func_decl.body->items[i]);
                }
            }
            if (!isBlockTerminated(gen->currentBlock)) {
                emit(gen, createIRInstruction(IR_OP_RETURN, -1));
            }

            // Add to module
            if (gen->module->funcCount >= gen->module->funcCapacity) {
                gen->module->funcCapacity = gen->module->funcCapacity == 0 ? 8 : gen->module->funcCapacity * 2;
                gen->module->functions = (IRFunction**)realloc(gen->module->functions, sizeof(IRFunction*) * (size_t)gen->module->funcCapacity);
            }
            gen->module->functions[gen->module->funcCount++] = func;
            
            func->nextSsaVal = gen->nextReg;
            computeCFGLinks(func);

            // Restore context and free local symbol names
            popSymbolsTo(gen, savedSymbolCount);
            gen->symbolBase = savedSymbolBase;
            gen->currentFunc = prevFunc;
            gen->currentBlock = prevBlock;
            gen->nextReg = prevNextReg;
            break;
        }

        default:
            break;
    }
}

IRModule* generateSSA_IR(StmtList* program) {
    IRGen gen;
    gen.module = createIRModule();
    // Main function wrapper
    gen.currentFunc = createIRFunction("main", false);
    gen.currentBlock = createIRBasicBlock(gen.currentFunc);
    gen.symbolCount = 0;
    gen.symbolBase = 0;
    gen.nextReg = 0;

    gen.symbols = malloc(sizeof(*gen.symbols) * 64);
    gen.symbolCapacity = 64;

    // Add function to module
    if (gen.module->funcCount >= gen.module->funcCapacity) {
        gen.module->funcCapacity = gen.module->funcCapacity == 0 ? 8 : gen.module->funcCapacity * 2;
        gen.module->functions = (IRFunction**)realloc(gen.module->functions, sizeof(IRFunction*) * (size_t)gen.module->funcCapacity);
    }
    gen.module->functions[gen.module->funcCount++] = gen.currentFunc;

    if (program) {
        for (int i = 0; i < program->count; i++) {
            visitStmt(&gen, program->items[i]);
        }
    }
    if (!isBlockTerminated(gen.currentBlock)) {
        emit(&gen, createIRInstruction(IR_OP_RETURN, -1));
    }

    gen.currentFunc->nextSsaVal = gen.nextReg;
    computeCFGLinks(gen.currentFunc);

    popSymbolsTo(&gen, 0);
    free(gen.symbols);

    return gen.module;
}
