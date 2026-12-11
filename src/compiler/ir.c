// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-22
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include "../../include/ir.h"
#include "../../include/value.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void* safe_malloc(size_t size) {
    void* ptr = malloc(size);
    if (!ptr) { fprintf(stderr, "Out of memory\n"); exit(1); }
    return ptr;
}

static void* safe_realloc(void* ptr, size_t size) {
    void* new_ptr = realloc(ptr, size);
    if (!new_ptr && size != 0) { fprintf(stderr, "Out of memory\n"); exit(1); }
    return new_ptr;
}

IRModule* createIRModule(void) {
    IRModule* module = (IRModule*)safe_malloc(sizeof(IRModule));
    module->functions = NULL;
    module->funcCount = 0;
    module->funcCapacity = 0;
    return module;
}

IRFunction* createIRFunction(const char* name, bool isAsync) {
    IRFunction* func = (IRFunction*)safe_malloc(sizeof(IRFunction));
    func->name = name ? strdup(name) : strdup("<anon>");
    func->entry = NULL;
    func->blocks = NULL;
    func->blockCount = 0;
    func->blockCapacity = 0;
    func->nextSsaVal = 0;
    func->isAsync = isAsync;
    return func;
}

IRBasicBlock* createIRBasicBlock(IRFunction* func) {
    if (!func) return NULL;
    IRBasicBlock* block = (IRBasicBlock*)safe_malloc(sizeof(IRBasicBlock));
    block->id = func->blockCount;
    block->first = NULL;
    block->last = NULL;
    block->predecessors = NULL;
    block->predCount = 0;
    block->predCapacity = 0;
    block->successors = NULL;
    block->succCount = 0;
    block->succCapacity = 0;
    block->parent = func;

    // Add to function
    if (func->blockCount >= func->blockCapacity) {
        func->blockCapacity = func->blockCapacity == 0 ? 8 : func->blockCapacity * 2;
        func->blocks = (IRBasicBlock**)safe_realloc(func->blocks, sizeof(IRBasicBlock*) * func->blockCapacity);
    }
    func->blocks[func->blockCount++] = block;

    if (func->entry == NULL) func->entry = block;

    return block;
}

IRInstruction* createIRInstruction(IROpcode opcode, int result) {
    IRInstruction* instr = (IRInstruction*)safe_malloc(sizeof(IRInstruction));
    instr->opcode = opcode;
    instr->result = result;
    instr->type = IR_TYPE_UNKNOWN;
    instr->escapes = true;
    instr->operands = NULL;
    instr->operandCount = 0;
    instr->next = NULL;
    instr->prev = NULL;
    return instr;
}

void addOperand(IRInstruction* instr, IROperand op) {
    if (!instr) return;
    instr->operands = (IROperand*)safe_realloc(instr->operands, sizeof(IROperand) * (size_t)(instr->operandCount + 1));
    instr->operands[instr->operandCount++] = op;
}

static const char* irOpName(IROpcode op) {
    switch (op) {
        case IR_OP_NOP: return "nop";
        case IR_OP_CONST: return "const";
        case IR_OP_ADD: return "add";
        case IR_OP_SUB: return "sub";
        case IR_OP_MUL: return "mul";
        case IR_OP_DIV: return "div";
        case IR_OP_NEG: return "neg";
        case IR_OP_CMP_LT: return "cmp_lt";
        case IR_OP_CMP_GT: return "cmp_gt";
        case IR_OP_CMP_EQ: return "cmp_eq";
        case IR_OP_NOT: return "not";
        case IR_OP_JUMP: return "jump";
        case IR_OP_JUMP_IF: return "jump_if";
        case IR_OP_PHI: return "phi";
        case IR_OP_CALL: return "call";
        case IR_OP_RETURN: return "ret";
        case IR_OP_LOAD_VAR: return "load";
        case IR_OP_STORE_VAR: return "store";
        case IR_OP_GET_MEMBER: return "get_member";
        case IR_OP_SET_MEMBER: return "set_member";
        case IR_OP_ALLOCA: return "alloca";
        case IR_OP_AWAIT: return "await";
        default: return "unknown";
    }
}

static void addEdge(IRBasicBlock* from, IRBasicBlock* to) {
    if (!from || !to) return;

    // Add to successors
    bool found_succ = false;
    for (int i = 0; i < from->succCount; i++) {
        if (from->successors[i] == to) {
            found_succ = true;
            break;
        }
    }
    if (!found_succ) {
        if (from->succCount >= from->succCapacity) {
            from->succCapacity = from->succCapacity == 0 ? 4 : from->succCapacity * 2;
            from->successors = (IRBasicBlock**)safe_realloc(from->successors, sizeof(IRBasicBlock*) * from->succCapacity);
        }
        from->successors[from->succCount++] = to;
    }

    // Add to predecessors
    bool found_pred = false;
    for (int i = 0; i < to->predCount; i++) {
        if (to->predecessors[i] == from) {
            found_pred = true;
            break;
        }
    }
    if (!found_pred) {
        if (to->predCount >= to->predCapacity) {
            to->predCapacity = to->predCapacity == 0 ? 4 : to->predCapacity * 2;
            to->predecessors = (IRBasicBlock**)safe_realloc(to->predecessors, sizeof(IRBasicBlock*) * to->predCapacity);
        }
        to->predecessors[to->predCount++] = from;
    }
}

void computeCFGLinks(IRFunction* func) {
    if (!func) return;
    for (int i = 0; i < func->blockCount; i++) {
        IRBasicBlock* block = func->blocks[i];
        if (!block) continue;
        block->predCount = 0;
        block->succCount = 0;
    }

    for (int i = 0; i < func->blockCount; i++) {
        IRBasicBlock* block = func->blocks[i];
        if (!block) continue;
        IRInstruction* instr = block->first;
        while (instr) {
            if (instr->opcode == IR_OP_JUMP) {
                if (instr->operandCount >= 1 && instr->operands[0].type == OPERAND_BLOCK) {
                    addEdge(block, instr->operands[0].as.block);
                }
            } else if (instr->opcode == IR_OP_JUMP_IF) {
                if (instr->operandCount >= 2 && instr->operands[1].type == OPERAND_BLOCK) {
                    addEdge(block, instr->operands[1].as.block);
                }
                if (instr->operandCount >= 3 && instr->operands[2].type == OPERAND_BLOCK) {
                    addEdge(block, instr->operands[2].as.block);
                }
            }
            instr = instr->next;
        }
    }
}

void dumpIR(IRModule* module) {
    if (!module) return;
    for (int i = 0; i < module->funcCount; i++) {
        IRFunction* func = module->functions[i];
        if (!func) continue;
        printf("function %s {\n", func->name ? func->name : "<anon>");
        for (int j = 0; j < func->blockCount; j++) {
            IRBasicBlock* block = func->blocks[j];
            if (!block) continue;
            printf("  block%d:\n", block->id);
            IRInstruction* instr = block->first;
            while (instr) {
                printf("    ");
                if (instr->result != -1) printf("%%v%d = ", instr->result);
                printf("%s", irOpName(instr->opcode));
                for (int k = 0; k < instr->operandCount; k++) {
                    if (instr->opcode == IR_OP_PHI && k % 2 == 0) printf((k == 0) ? " " : " | ");
                    else printf((k == 0) ? " " : ", ");

                    IROperand* op = &instr->operands[k];
                    if (op->type == OPERAND_VAL) printf("%%v%d", op->as.ssaVal);
                    else if (op->type == OPERAND_CONST) {
                        printValue(op->as.constant);
                    }
                    else if (op->type == OPERAND_BLOCK) printf("block%d", op->as.block ? op->as.block->id : -1);
                }
                printf("\n");
                instr = instr->next;
            }
        }
        printf("}\n");
    }
}

void freeIRModule(IRModule* module) {
    if (!module) return;
    for (int i = 0; i < module->funcCount; i++) {
        IRFunction* func = module->functions[i];
        if (!func) continue;
        for (int j = 0; j < func->blockCount; j++) {
            IRBasicBlock* block = func->blocks[j];
            if (!block) continue;
            IRInstruction* curr = block->first;
            while (curr) {
                IRInstruction* next = curr->next;
                free(curr->operands);
                free(curr);
                curr = next;
            }
            free(block->predecessors);
            free(block->successors);
            free(block);
        }
        free(func->blocks);
        free(func->name);
        free(func);
    }
    free(module->functions);
    free(module);
}
