// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-23
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include "../../include/ir_opt.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// Simple bitset-based dominator computation
// For larger programs, Lengauer-Tarjan would be needed.
void computeDominators(IRFunction* func, int** dominators) {
    if (!func || func->blockCount <= 0 || !dominators) return;
    int n = func->blockCount;
    int entryId = (func->entry && func->entry->id >= 0 && func->entry->id < n) ? func->entry->id : 0;

    for (int i = 0; i < n; i++) {
        // Initial state: everyone dominates everyone except for the start block
        for (int j = 0; j < n; j++) {
            dominators[i][j] = (i == entryId) ? (j == entryId) : 1;
        }
    }

    bool changed = true;
    int* new_dom = (int*)malloc(sizeof(int) * (size_t)n);
    if (!new_dom) { fprintf(stderr, "OOM\n"); return; }
    while (changed) {
        changed = false;
        for (int i = 0; i < n; i++) {
            if (i == entryId) continue; // Skip entry block
            IRBasicBlock* block = func->blocks[i];
            if (!block) continue;
            for (int j = 0; j < n; j++) new_dom[j] = 1;

            if (block->predCount == 0) {
                for (int j = 0; j < n; j++) new_dom[j] = 0;
            } else {
                for (int p = 0; p < block->predCount; p++) {
                    if (!block->predecessors[p]) continue;
                    int pred_id = block->predecessors[p]->id;
                    if (pred_id < 0 || pred_id >= n) continue;
                    for (int j = 0; j < n; j++) {
                        new_dom[j] &= dominators[pred_id][j];
                    }
                }
            }
            new_dom[i] = 1; // Self dominance

            for (int j = 0; j < n; j++) {
                if (dominators[i][j] != new_dom[j]) {
                    dominators[i][j] = new_dom[j];
                    changed = true;
                }
            }
        }
    }
    free(new_dom);
}

int* computeImmediateDominators(IRFunction* func, int** dominators) {
    if (!func || func->blockCount <= 0 || !dominators) return NULL;
    int n = func->blockCount;
    int entryId = (func->entry && func->entry->id >= 0 && func->entry->id < n) ? func->entry->id : 0;
    int* idom = (int*)malloc(sizeof(int) * (size_t)n);
    if (!idom) return NULL;
    for (int i = 0; i < n; i++) idom[i] = -1;

    // Find immediate dominators
    for (int i = 0; i < n; i++) {
        if (i == entryId) continue;
        for (int d = 0; d < n; d++) {
            if (dominators[i][d] && i != d) {
                // Check if 'd' is the closest dominator
                bool is_idom = true;
                for (int other_d = 0; other_d < n; other_d++) {
                    if (dominators[i][other_d] && i != other_d && d != other_d) {
                        if (dominators[other_d][d]) {
                            is_idom = false;
                            break;
                        }
                    }
                }
                if (is_idom) idom[i] = d;
            }
        }
    }
    return idom;
}

void computeDominanceFrontiers(IRFunction* func, int** dominators, int* idom, int** df) {
    if (!func || func->blockCount <= 0 || !idom || !df) return;
    (void)dominators;
    int n = func->blockCount;
    int entryId = (func->entry && func->entry->id >= 0 && func->entry->id < n) ? func->entry->id : 0;

    // Compute DF
    for (int i = 0; i < n; i++) {
        IRBasicBlock* n_block = func->blocks[i];
        if (!n_block) continue;
        if (n_block->predCount >= 2) {
            for (int p = 0; p < n_block->predCount; p++) {
                if (!n_block->predecessors[p]) continue;
                int runner = n_block->predecessors[p]->id;
                int steps = 0;
                while (runner >= 0 && runner < n && runner != idom[i] && steps++ < n) {
                    df[runner][i] = 1;
                    if (runner == entryId) break;
                    runner = idom[runner];
                }
            }
        }
    }
}

typedef struct {
    int* versions;
    int* stack;
    int stackTop;
    int stackCap;
} AllocaInfo;

static void pushVersion(AllocaInfo* info, int val) {
    if (info->stackTop >= info->stackCap) {
        info->stackCap = info->stackCap == 0 ? 8 : info->stackCap * 2;
        info->stack = (int*)realloc(info->stack, sizeof(int) * info->stackCap);
    }
    info->stack[info->stackTop++] = val;
}

static void renameRecursive(IRFunction* func, IRBasicBlock* block, int* idom, int** domChildren, int* childCount, AllocaInfo* infos, int allocaCount, int* allocas, int* reachingDefs, int maxSsa, IRInstruction*** phiList) {
    if (!block || allocaCount <= 0) return;
    int* pushedCounts = (int*)calloc((size_t)allocaCount, sizeof(int));
    if (!pushedCounts) return;

    IRInstruction* instr = block->first;
    while (instr) {
        if (instr->opcode == IR_OP_PHI) {
            // Match Phi to Alloca
            for (int a = 0; a < allocaCount; a++) {
                if (phiList[block->id][a] == instr) {
                    pushVersion(&infos[a], instr->result);
                    pushedCounts[a]++;
                    break;
                }
            }
        } else if (instr->opcode == IR_OP_STORE_VAR && instr->operandCount >= 2) {
            int target = instr->operands[0].as.ssaVal;
            int val = instr->operands[1].as.ssaVal;
            int cycle = 0;
            while (val >= 0 && val < maxSsa && reachingDefs[val] != -1 && cycle < 10000) {
                val = reachingDefs[val];
                cycle++;
            }

            for (int i = 0; i < allocaCount; i++) {
                if (allocas[i] == target) {
                    pushVersion(&infos[i], val);
                    pushedCounts[i]++;
                    instr->opcode = IR_OP_NOP; 
                    break;
                }
            }
        } else if (instr->opcode == IR_OP_LOAD_VAR && instr->operandCount >= 1) {
            int target = instr->operands[0].as.ssaVal;
            for (int i = 0; i < allocaCount; i++) {
                if (allocas[i] == target) {
                    int currentVersion = (infos[i].stackTop > 0) ? infos[i].stack[infos[i].stackTop - 1] : -1;
                    if (currentVersion != -1 && instr->result >= 0 && instr->result < maxSsa) {
                        reachingDefs[instr->result] = currentVersion;
                        instr->opcode = IR_OP_NOP;
                    }
                    break;
                }
            }
        } else {
            for (int i = 0; i < instr->operandCount; i++) {
                if (instr->operands[i].type == OPERAND_VAL) {
                    int s = instr->operands[i].as.ssaVal;
                    int cycle = 0;
                    while (s >= 0 && s < maxSsa && reachingDefs[s] != -1 && cycle < 10000) {
                        s = reachingDefs[s];
                        cycle++;
                    }
                    instr->operands[i].as.ssaVal = s;
                }
            }
        }
        instr = instr->next;
    }

    // Successor Phi handling
    for (int i = 0; i < block->succCount; i++) {
        IRBasicBlock* succ = block->successors[i];
        if (!succ) continue;
        for (int a = 0; a < allocaCount; a++) {
            IRInstruction* phi = phiList[succ->id][a];
            if (phi) {
                int currentVersion = (infos[a].stackTop > 0) ? infos[a].stack[infos[a].stackTop - 1] : -1;
                IROperand opVal, opBlock;
                opVal.type = OPERAND_VAL; opVal.as.ssaVal = currentVersion;
                opBlock.type = OPERAND_BLOCK; opBlock.as.block = block;
                addOperand(phi, opVal);
                addOperand(phi, opBlock);
            }
        }
    }

    // Recurse to dominator children
    for (int i = 0; i < childCount[block->id]; i++) {
        renameRecursive(func, func->blocks[domChildren[block->id][i]], idom, domChildren, childCount, infos, allocaCount, allocas, reachingDefs, maxSsa, phiList);
    }

    // Cleanup stacks
    for (int i = 0; i < allocaCount; i++) {
        infos[i].stackTop -= pushedCounts[i];
        if (infos[i].stackTop < 0) infos[i].stackTop = 0;
    }
    free(pushedCounts);
}

void constantFold(IRFunction* func) {
    if (!func || !func->blocks) return;
    // Map register index -> Value
    int maxReg = (func->nextSsaVal > 0 ? func->nextSsaVal : 0) + 1;
    Value* values = (Value*)malloc(sizeof(Value) * (size_t)maxReg);
    bool* isConst = (bool*)calloc((size_t)maxReg, sizeof(bool));
    if (!values || !isConst) {
        free(values);
        free(isConst);
        return;
    }

    for (int i = 0; i < func->blockCount; i++) {
        IRBasicBlock* block = func->blocks[i];
        if (!block) continue;
        IRInstruction* instr = block->first;
        while (instr) {
            if (instr->result >= maxReg) {
                int oldMax = maxReg;
                maxReg = instr->result + 256;
                Value* newValues = (Value*)realloc(values, sizeof(Value) * (size_t)maxReg);
                bool* newIsConst = (bool*)realloc(isConst, sizeof(bool) * (size_t)maxReg);
                if (!newValues || !newIsConst) {
                    free(newValues ? newValues : values);
                    free(newIsConst ? newIsConst : isConst);
                    return;
                }
                values = newValues;
                isConst = newIsConst;
                memset(&isConst[oldMax], 0, sizeof(bool) * (size_t)(maxReg - oldMax));
            }
            if (instr->opcode == IR_OP_CONST && instr->result >= 0 && instr->operandCount >= 1) {
                isConst[instr->result] = true;
                values[instr->result] = instr->operands[0].as.constant;
            } else if ((instr->opcode == IR_OP_ADD || instr->opcode == IR_OP_SUB || 
                        instr->opcode == IR_OP_MUL || instr->opcode == IR_OP_DIV) &&
                       instr->result >= 0 && instr->operandCount >= 2) {
                
                Value left = NIL_VAL, right = NIL_VAL;
                bool c1 = false, c2 = false;

                if (instr->operands[0].type == OPERAND_CONST) {
                    left = instr->operands[0].as.constant;
                    c1 = true;
                } else if (instr->operands[0].type == OPERAND_VAL) {
                    int r0 = instr->operands[0].as.ssaVal;
                    if (r0 >= 0 && r0 < maxReg && isConst[r0]) {
                        left = values[r0];
                        c1 = true;
                    }
                }

                if (instr->operands[1].type == OPERAND_CONST) {
                    right = instr->operands[1].as.constant;
                    c2 = true;
                } else if (instr->operands[1].type == OPERAND_VAL) {
                    int r1 = instr->operands[1].as.ssaVal;
                    if (r1 >= 0 && r1 < maxReg && isConst[r1]) {
                        right = values[r1];
                        c2 = true;
                    }
                }

                if (c1 && c2) {
                    Value v_result = NIL_VAL;
                    bool folded = false;
                    if (IS_NUMBER(left) && IS_NUMBER(right)) {
                        double l = AS_NUMBER(left);
                        double r = AS_NUMBER(right);
                        if (instr->opcode == IR_OP_ADD) { v_result = NUMBER_VAL(l + r); folded = true; }
                        else if (instr->opcode == IR_OP_SUB) { v_result = NUMBER_VAL(l - r); folded = true; }
                        else if (instr->opcode == IR_OP_MUL) { v_result = NUMBER_VAL(l * r); folded = true; }
                        else if (instr->opcode == IR_OP_DIV && r != 0.0) { v_result = NUMBER_VAL(l / r); folded = true; }
                    }

                    if (folded) {
                        instr->opcode = IR_OP_CONST;
                        instr->operandCount = 1;
                        instr->operands[0].type = OPERAND_CONST;
                        instr->operands[0].as.constant = v_result;
                        isConst[instr->result] = true;
                        values[instr->result] = v_result;
                    }
                }
            }
            instr = instr->next;
        }
    }
    free(values);
    free(isConst);
}

void deadCodeElimination(IRFunction* func) {
    // Simple DCE: Remove NOPs
    for (int i = 0; i < func->blockCount; i++) {
        IRBasicBlock* block = func->blocks[i];
        IRInstruction* instr = block->first;
        while (instr) {
            IRInstruction* next = instr->next;
            if (instr->opcode == IR_OP_NOP) {
                if (instr->prev) instr->prev->next = next;
                else block->first = next;
                if (next) next->prev = instr->prev;
                else block->last = instr->prev;
                
                free(instr->operands);
                free(instr);
            }
            instr = next;
        }
    }
}

void promoteMemoryToRegisters(IRFunction* func) {
    if (!func || func->blockCount <= 0 || !func->entry) return;

    int n = func->blockCount;
    int** dominators = (int**)malloc(sizeof(int*) * (size_t)n);
    for (int i = 0; i < n; i++) dominators[i] = (int*)calloc((size_t)n, sizeof(int));
    int** df = (int**)malloc(sizeof(int*) * (size_t)n);
    for (int i = 0; i < n; i++) df[i] = (int*)calloc((size_t)n, sizeof(int));

    computeDominators(func, dominators);
    int* idom = computeImmediateDominators(func, dominators);
    computeDominanceFrontiers(func, dominators, idom, df);

    // Identify Allocas and their definitions
    int allocaCap = 64;
    int* allocas = (int*)malloc(sizeof(int) * (size_t)allocaCap);
    int allocaCount = 0;
    int** defs = (int**)malloc(sizeof(int*) * (size_t)allocaCap); // alloca_idx -> block bitset

    for (int i = 0; i < allocaCap; i++) defs[i] = (int*)calloc((size_t)n, sizeof(int));

    for (int i = 0; i < n; i++) {
        IRBasicBlock* block = func->blocks[i];
        if (!block) continue;
        IRInstruction* instr = block->first;
        while (instr) {
            if (instr->opcode == IR_OP_ALLOCA) {
                if (allocaCount >= allocaCap) {
                    int oldCap = allocaCap;
                    allocaCap *= 2;
                    allocas = (int*)realloc(allocas, sizeof(int) * (size_t)allocaCap);
                    defs = (int**)realloc(defs, sizeof(int*) * (size_t)allocaCap);
                    if (!allocas || !defs) { fprintf(stderr, "OOM\n"); exit(1); }
                    for(int j=oldCap; j<allocaCap; j++) defs[j] = (int*)calloc((size_t)n, sizeof(int));
                }
                allocas[allocaCount++] = instr->result;
            } else if (instr->opcode == IR_OP_STORE_VAR && instr->operandCount >= 1) {
                int target = instr->operands[0].as.ssaVal;
                for (int a = 0; a < allocaCount; a++) {
                    if (allocas[a] == target) {
                        defs[a][i] = 1;
                        break;
                    }
                }
            }
            instr = instr->next;
        }
    }

    if (allocaCount == 0) {
        for (int i = 0; i < n; i++) { free(dominators[i]); free(df[i]); }
        for (int i = 0; i < allocaCap; i++) free(defs[i]);
        free(dominators); free(df); free(idom); free(defs); free(allocas);
        return;
    }

    // 3. Iterative Phi Placement
    IRInstruction*** phiList = (IRInstruction***)malloc(sizeof(IRInstruction**) * (size_t)n);
    for (int i = 0; i < n; i++) {
        phiList[i] = (IRInstruction**)calloc((size_t)allocaCount, sizeof(IRInstruction*));
    }

    for (int a = 0; a < allocaCount; a++) {
        int worklistCap = n * 2;
        int* worklist = (int*)malloc(sizeof(int) * worklistCap);
        int wlCount = 0;
        int* hasPhi = (int*)calloc(n, sizeof(int));

        for (int i = 0; i < n; i++) if (defs[a][i]) worklist[wlCount++] = i;

        for (int i = 0; i < wlCount; i++) {
            int b = worklist[i];
            for (int f = 0; f < n; f++) {
                if (df[b][f] && !hasPhi[f]) {
                    IRInstruction* phi = createIRInstruction(IR_OP_PHI, func->nextSsaVal++);
                    phi->next = func->blocks[f]->first;
                    if (func->blocks[f]->first) func->blocks[f]->first->prev = phi;
                    func->blocks[f]->first = phi;
                    if (!func->blocks[f]->last) func->blocks[f]->last = phi;

                    phiList[f][a] = phi; // Store per alloca indexed by 'a'

                    hasPhi[f] = 1;
                    bool inWl = false;
                    for (int j = 0; j < wlCount; j++) if (worklist[j] == f) { inWl = true; break; }
                    if (!inWl) {
                        if (wlCount >= worklistCap) {
                            worklistCap *= 2;
                            worklist = (int*)realloc(worklist, sizeof(int) * worklistCap);
                        }
                        worklist[wlCount++] = f;
                    }
                }
            }
        }
        free(worklist);
        free(hasPhi);
    }

    // 4. Renaming

    int** domChildren = (int**)malloc(sizeof(int*) * n);
    int* childCount = (int*)calloc(n, sizeof(int));
    for (int i = 0; i < n; i++) domChildren[i] = (int*)malloc(sizeof(int) * n);
    for (int i = 1; i < n; i++) {
        if (idom[i] != -1) domChildren[idom[i]][childCount[idom[i]]++] = i;
    }

    AllocaInfo* infos = (AllocaInfo*)calloc(allocaCount, sizeof(AllocaInfo));
    int maxSsa = func->nextSsaVal + 1;
    int* reachingDefs = (int*)malloc(sizeof(int) * maxSsa);
    for (int i = 0; i < maxSsa; i++) reachingDefs[i] = -1;

    renameRecursive(func, func->entry, idom, domChildren, childCount, infos, allocaCount, allocas, reachingDefs, maxSsa, phiList);

    // NOP out all alloca instructions
    for (int i = 0; i < n; i++) {
        IRInstruction* instr = func->blocks[i]->first;
        while (instr) {
            if (instr->opcode == IR_OP_ALLOCA) instr->opcode = IR_OP_NOP;
            instr = instr->next;
        }
    }

    // Cleanup
    for (int i = 0; i < n; i++) {
        free(dominators[i]);
        free(df[i]);
        free(domChildren[i]);
        free(phiList[i]);
    }
    free(dominators);
    free(df);
    free(domChildren);
    free(childCount);
    free(idom);
    free(phiList);
    free(reachingDefs);
    for (int i = 0; i < allocaCount; i++) {
        free(infos[i].stack);
    }
    for (int i = 0; i < allocaCap; i++) {
        free(defs[i]);
    }
    free(infos);
    free(defs);
    free(allocas);
}

// ---------------------------------------------------------
// Type Specialization & Inference Pass
// ---------------------------------------------------------
void runTypeInferencePass(IRFunction* func) {
    if (!func || !func->blocks) return;
    
    // Very basic intra-block type inference (forward flow)
    for (int i = 0; i < func->blockCount; i++) {
        IRInstruction* instr = func->blocks[i]->first;
        while (instr) {
            // Assume default fallback
            if (instr->type == IR_TYPE_UNKNOWN) {
                // If it's a CONST, check its inner value type
                if (instr->opcode == IR_OP_CONST) {
                    if (instr->operandCount > 0) {
                        Value v = instr->operands[0].as.constant;
                        if (IS_NUMBER(v)) {
                            // Determine if float or int safely avoiding UB on NaN/Inf/overflow
                            double d = AS_NUMBER(v);
                            if (isfinite(d) && d >= (double)INT64_MIN && d < 9223372036854775808.0 &&
                                d == (double)(int64_t)d) {
                                instr->type = IR_TYPE_INT;
                            } else {
                                instr->type = IR_TYPE_FLOAT;
                            }
                        } else if (IS_BOOL(v)) {
                            instr->type = IR_TYPE_BOOL;
                        } else {
                            instr->type = IR_TYPE_OBJ;
                        }
                    }
                } 
                else if (instr->opcode == IR_OP_ADD || instr->opcode == IR_OP_SUB || instr->opcode == IR_OP_MUL || instr->opcode == IR_OP_DIV) {
                    // If this was a more complex compiler, we'd use reachingDefs or a use-def chain.
                    // For now, if we can't statically prove it, leave as UNKNOWN (NaN-Box fallback).
                }
            }
            instr = instr->next;
        }
    }
}

// ---------------------------------------------------------
// Escape Analysis Pass
// ---------------------------------------------------------
void runEscapeAnalysisPass(IRFunction* func) {
    if (!func || !func->blocks) return;
    
    // Iterate through all allocations. If an allocated SSA register is returned,
    // or passed into a foreign/opaque function call, it escapes.
    for (int i = 0; i < func->blockCount; i++) {
        IRInstruction* instr = func->blocks[i]->first;
        while (instr) {
            if (instr->opcode == IR_OP_ALLOCA) {
                // Default: doesn't escape
                instr->escapes = false;
                
                // Scan forward to see if this SSA val is returned
                // (Very naive O(n^2) approach for demonstration of the ultrafast architecture)
                int allocSsa = instr->result;
                bool escapes = false;
                
                for (int j = 0; j < func->blockCount && !escapes; j++) {
                    IRInstruction* runner = func->blocks[j]->first;
                    while (runner && !escapes) {
                        if (runner->opcode == IR_OP_RETURN) {
                            if (runner->operandCount > 0 && 
                                runner->operands[0].type == OPERAND_VAL && 
                                runner->operands[0].as.ssaVal == allocSsa) {
                                escapes = true;
                            }
                        } else if (runner->opcode == IR_OP_STORE_VAR || runner->opcode == IR_OP_SET_MEMBER) {
                            if (runner->operandCount > 1 && 
                                runner->operands[1].type == OPERAND_VAL && 
                                runner->operands[1].as.ssaVal == allocSsa) {
                                escapes = true;
                            }
                        } else if (runner->opcode == IR_OP_CALL || runner->opcode == IR_OP_PHI) {
                            for (int opi = 0; opi < runner->operandCount; opi++) {
                                if (runner->operands[opi].type == OPERAND_VAL &&
                                    runner->operands[opi].as.ssaVal == allocSsa) {
                                    escapes = true;
                                    break;
                                }
                            }
                        }
                        runner = runner->next;
                    }
                }
                instr->escapes = escapes;
            }
            instr = instr->next;
        }
    }
}
