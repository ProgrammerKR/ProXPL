#ifdef USE_LLVM_BACKEND

#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/raw_ostream.h>
#include <vector>
#include <map>
#include <iostream>
#include <memory>
#include "../../include/backend_llvm.h"
#include "../../include/object.h"

// ... [rest of the file as before]

// Do NOT use 'using namespace llvm;' due to clash with our 'Value' type.

class LLVMEmitter {
    std::unique_ptr<llvm::LLVMContext> Context;
    std::unique_ptr<llvm::Module> ModuleOb;
    std::unique_ptr<llvm::IRBuilder<>> Builder;
    std::map<IRBasicBlock*, llvm::BasicBlock*> blockMap;
    std::vector<llvm::Value*> ssaValues;

public:
    LLVMEmitter() {
        Context = std::make_unique<llvm::LLVMContext>();
        ModuleOb = std::make_unique<llvm::Module>("ProXPL Module", *Context);
        Builder = std::make_unique<llvm::IRBuilder<>>(*Context);
        
        setupRuntimeTypes();
        setupCoroIntrinsics();
    }

    void setupCoroIntrinsics() {
        // i8* @llvm.coro.begin(token, i8*)
        llvm::FunctionType *CoroBeginType = llvm::FunctionType::get(
            Builder->getPtrTy(),
            {llvm::Type::getTokenTy(*Context), Builder->getPtrTy()},
            false
        );
        llvm::Function::Create(CoroBeginType, llvm::Function::ExternalLinkage, "llvm.coro.begin", ModuleOb.get());

        // token @llvm.coro.id(i32, i8*, i8*, i8*)
        llvm::FunctionType *CoroIdType = llvm::FunctionType::get(
            llvm::Type::getTokenTy(*Context),
            {Builder->getInt32Ty(), Builder->getPtrTy(), Builder->getPtrTy(), Builder->getPtrTy()},
            false
        );
        llvm::Function::Create(CoroIdType, llvm::Function::ExternalLinkage, "llvm.coro.id", ModuleOb.get());

        // i32 @llvm.coro.size.i64()
        llvm::FunctionType *CoroSizeType = llvm::FunctionType::get(
            Builder->getInt64Ty(),
            {},
            false
        );
        llvm::Function::Create(CoroSizeType, llvm::Function::ExternalLinkage, "llvm.coro.size.i64", ModuleOb.get());

        // i8 @llvm.coro.suspend(token, i1)
        llvm::FunctionType *CoroSuspendType = llvm::FunctionType::get(
            Builder->getInt8Ty(),
            {llvm::Type::getTokenTy(*Context), Builder->getInt1Ty()},
            false
        );
        llvm::Function::Create(CoroSuspendType, llvm::Function::ExternalLinkage, "llvm.coro.suspend", ModuleOb.get());
        
        // i1 @llvm.coro.end(i8*, i1)
        llvm::FunctionType *CoroEndType = llvm::FunctionType::get(
            Builder->getInt1Ty(),
            {Builder->getPtrTy(), Builder->getInt1Ty()},
            false
        );
        llvm::Function::Create(CoroEndType, llvm::Function::ExternalLinkage, "llvm.coro.end", ModuleOb.get());
        
        // i8* @llvm.coro.free(token, i8*)
        llvm::FunctionType *CoroFreeType = llvm::FunctionType::get(
            Builder->getPtrTy(),
            {llvm::Type::getTokenTy(*Context), Builder->getPtrTy()},
            false
        );
        llvm::Function::Create(CoroFreeType, llvm::Function::ExternalLinkage, "llvm.coro.free", ModuleOb.get());
        
        // Runtime helper: ObjTask* prox_rt_new_task(void* hdl)
        llvm::FunctionType *NewTaskType = llvm::FunctionType::get(
             Builder->getInt64Ty(), // Value (ObjTask* encoded)
             {Builder->getPtrTy(), Builder->getPtrTy()},
             false
        );
        llvm::Function::Create(NewTaskType, llvm::Function::ExternalLinkage, "prox_rt_new_task", ModuleOb.get());
    }

    void setupRuntimeTypes() {
        // Value prox_rt_add(Value a, Value b);
        llvm::FunctionType *BinOpType = llvm::FunctionType::get(
            Builder->getInt64Ty(),
            {Builder->getInt64Ty(), Builder->getInt64Ty()},
            false
        );
        llvm::Function::Create(BinOpType, llvm::Function::ExternalLinkage, "prox_rt_add", ModuleOb.get());
        
        // void prox_rt_print(Value v);
        llvm::FunctionType *PrintType = llvm::FunctionType::get(
            Builder->getVoidTy(),
            {Builder->getInt64Ty()},
            false
        );
        llvm::Function::Create(PrintType, llvm::Function::ExternalLinkage, "prox_rt_print", ModuleOb.get());

        // Value prox_rt_const_string(char* chars, int length);
        llvm::FunctionType *ConstStrType = llvm::FunctionType::get(
            Builder->getInt64Ty(),
            {Builder->getPtrTy(), Builder->getInt32Ty()},
            false
        );
        llvm::Function::Create(ConstStrType, llvm::Function::ExternalLinkage, "prox_rt_const_string", ModuleOb.get());
    }

    void emitModule(IRModule* module) {
        if (!module) return;
        for (int i = 0; i < module->funcCount; i++) {
            if (module->functions[i]) emitFunction(module->functions[i]);
        }

        // Add Optimization passes
        llvm::LoopAnalysisManager LAM;
        llvm::FunctionAnalysisManager FAM;
        llvm::CGSCCAnalysisManager CGAM;
        llvm::ModuleAnalysisManager MAM;
        
        llvm::PassBuilder PB;
        PB.registerModuleAnalyses(MAM);
        PB.registerCGSCCAnalyses(CGAM);
        PB.registerFunctionAnalyses(FAM);
        PB.registerLoopAnalyses(LAM);
        PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);
        
        llvm::ModulePassManager MPM = PB.buildPerModuleDefaultPipeline(llvm::OptimizationLevel::O3);
        MPM.run(*ModuleOb, MAM);

        ModuleOb->print(llvm::outs(), nullptr);
    }

    void emitFunction(IRFunction* func) {
        if (!func || !func->blocks || func->blockCount <= 0) return;
        // All functions return Value (Int64)
        llvm::FunctionType *FT = llvm::FunctionType::get(Builder->getInt64Ty(), std::vector<llvm::Type*>(), false);
        llvm::Function *F = llvm::Function::Create(FT, llvm::Function::ExternalLinkage, func->name ? func->name : "anon", ModuleOb.get());

        ssaValues.clear();
        ssaValues.resize(static_cast<size_t>((func->nextSsaVal > 0 ? func->nextSsaVal : 0) + 16), nullptr);
        blockMap.clear();

        // Pass 1: Create all blocks
        for (int i = 0; i < func->blockCount; i++) {
            char name[64];
            snprintf(name, sizeof(name), "block%d", func->blocks[i]->id);
            blockMap[func->blocks[i]] = llvm::BasicBlock::Create(*Context, name, F);
        }
        
        // Async Setup
        llvm::Value* CoroId = nullptr;
        llvm::Value* CoroHdl = nullptr;
        
        if (func->isAsync) {
             llvm::BasicBlock* EntryBB = &F->getEntryBlock();
             Builder->SetInsertPoint(EntryBB);
             
             llvm::Function* FCoroId = ModuleOb->getFunction("llvm.coro.id");
             llvm::Function* FCoroSize = ModuleOb->getFunction("llvm.coro.size.i64");
             llvm::Function* FCoroBegin = ModuleOb->getFunction("llvm.coro.begin");
             
             // %id = call token @llvm.coro.id(i32 0, i8* null, i8* null, i8* null)
             CoroId = Builder->CreateCall(FCoroId, {
                 Builder->getInt32(0),
                 llvm::ConstantPointerNull::get(Builder->getPtrTy()),
                 llvm::ConstantPointerNull::get(Builder->getPtrTy()),
                 llvm::ConstantPointerNull::get(Builder->getPtrTy())
             }, "coro.id");

             // %size = call i32 @llvm.coro.size.i64()
             llvm::Value* Size = Builder->CreateCall(FCoroSize, {}, "coro.size");
             
             // %alloc = call i8* @malloc(i64 %size) -- we need malloc. Use system malloc or our GC alloc?
             // Simplest: just use malloc for now or standard alloc.
             // We can use a dummy alloc for now or just rely on elision if optimization is on.
             // But for -O0 we need an allocator.
             // Let's declare malloc.
             llvm::Function* Malloc = ModuleOb->getFunction("malloc");
             if (!Malloc) {
                 llvm::FunctionType* MallocType = llvm::FunctionType::get(Builder->getPtrTy(), {Builder->getInt64Ty()}, false);
                 Malloc = llvm::Function::Create(MallocType, llvm::Function::ExternalLinkage, "malloc", ModuleOb.get());
             }
             llvm::Value* Alloc = Builder->CreateCall(Malloc, {Size}, "coro.alloc");

             // %hdl = call i8* @llvm.coro.begin(token %id, i8* %alloc)
             CoroHdl = Builder->CreateCall(FCoroBegin, {CoroId, Alloc}, "coro.hdl");
             
             // Create a Task object to return initially
             llvm::Function* NewTask = ModuleOb->getFunction("prox_rt_new_task");
             llvm::Function* ResumeFn = ModuleOb->getFunction("prox_rt_resume");
             // ResumeFn should exist since setupSchedulerHelpers called before emitModule
             llvm::Value* TaskObj = Builder->CreateCall(NewTask, {CoroHdl, ResumeFn}, "taskObj");
             
             // We need to return this TaskObj properly when function 'starts' (suspends at init).
             // But LLVM coroutines split functions. We need to handle `IR_OP_RETURN` specially too.
             // Actually, the initial return happens after the first suspend point if we want to return the handle.
             // Standard practice: Suspend immediately at start?
             // Or rely on implicit behavior.
             // Let's implement manual initial suspend point if needed, or just let 'await' trigger it.
             // Wait, for `async func`, the caller expects a `Task` back immediately.
             // So we MUST suspend at entry to return the Task.
             
             llvm::Function* FCoroSuspend = ModuleOb->getFunction("llvm.coro.suspend");
             // suspend(token, final=false)
             llvm::Value* SuspendResult = Builder->CreateCall(FCoroSuspend, {
                 llvm::ConstantTokenNone::get(*Context), 
                 Builder->getInt1(0)
             });
             
             // Switch on suspend result:
             // 0: Resume (fallthrough to function body)
             // 1: Cleanup (goto cleanup)
             // 2: Suspend (return TaskObj)
             
             llvm::BasicBlock* ResumeBB = llvm::BasicBlock::Create(*Context, "coro.resume", F);
             llvm::BasicBlock* CleanupBB = llvm::BasicBlock::Create(*Context, "coro.cleanup", F);
             llvm::BasicBlock* SuspendBB = llvm::BasicBlock::Create(*Context, "coro.suspend", F);
             
             llvm::SwitchInst* SI = Builder->CreateSwitch(SuspendResult, SuspendBB, 2);
             SI->addCase(Builder->getInt8(0), ResumeBB);
             SI->addCase(Builder->getInt8(1), CleanupBB);
             
             // Suspend Path: Return TaskObj
             Builder->SetInsertPoint(SuspendBB);
             Builder->CreateRet(TaskObj);
             
             // Cleanup Path: Free memory
             Builder->SetInsertPoint(CleanupBB);
             llvm::Function* FCoroFree = ModuleOb->getFunction("llvm.coro.free");
             llvm::Value* MemToFree = Builder->CreateCall(FCoroFree, {CoroId, CoroHdl});
             llvm::Function* Free = ModuleOb->getFunction("free");
             if (!Free) {
                 llvm::FunctionType* FreeType = llvm::FunctionType::get(Builder->getVoidTy(), {Builder->getPtrTy()}, false);
                 Free = llvm::Function::Create(FreeType, llvm::Function::ExternalLinkage, "free", ModuleOb.get());
             }
             Builder->CreateCall(Free, {MemToFree});
             // Return NIL/Undef (caller shouldn't see this)
             Builder->CreateRet(llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_NULL), false))); // NIL

             // Resume Path: Actual function body
             Builder->SetInsertPoint(ResumeBB);
             Builder->CreateBr(blockMap[func->blocks[0]]); 
        }

        // Pass 2: Emit instructions (except Phi operands)
        for (int i = 0; i < func->blockCount; i++) {
            IRBasicBlock* irBlock = func->blocks[i];
            llvm::BasicBlock* llvmBlock = blockMap[irBlock];
            Builder->SetInsertPoint(llvmBlock);

            IRInstruction* instr = irBlock->first;
            while (instr) {
                emitInstruction(instr, CoroHdl); // Pass coroutine handle if needed
                instr = instr->next;
            }
        }

        // Pass 3: Fill in Phi operands
        for (int i = 0; i < func->blockCount; i++) {
            IRInstruction* instr = func->blocks[i]->first;
            while (instr) {
                if (instr->opcode == IR_OP_PHI && instr->result >= 0 &&
                    static_cast<size_t>(instr->result) < ssaValues.size() && ssaValues[instr->result]) {
                    llvm::PHINode* phi = llvm::cast<llvm::PHINode>(ssaValues[instr->result]);
                    for (int k = 0; k + 1 < instr->operandCount; k += 2) {
                        llvm::Value* val = getOperand(instr->operands[k]);
                        if (!val) {
                            val = llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_NULL), false));
                        }
                        llvm::BasicBlock* incomingBB = (instr->operands[k + 1].type == OPERAND_BLOCK)
                            ? blockMap[instr->operands[k + 1].as.block]
                            : nullptr;
                        if (val && incomingBB) {
                            phi->addIncoming(val, incomingBB);
                        }
                    }
                }
                instr = instr->next;
            }
        }

        // Ensure every basic block in the function has a valid terminator
        for (llvm::BasicBlock& bb : *F) {
            if (!bb.getTerminator()) {
                Builder->SetInsertPoint(&bb);
                if (func->isAsync) {
                    llvm::Function* FCoroEnd = ModuleOb->getFunction("llvm.coro.end");
                    Builder->CreateCall(FCoroEnd, {llvm::ConstantPointerNull::get(Builder->getPtrTy()), Builder->getInt1(0)});
                    Builder->CreateUnreachable();
                } else {
                    Builder->CreateRet(llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_NULL), false)));
                }
            }
        }

        // Verify function
        std::string err;
        llvm::raw_string_ostream os(err);
        if (llvm::verifyFunction(*F, &os)) {
            std::cerr << "LLVM Verification Error in " << func->name << ": " << os.str() << "\n";
            // F->dump();
        }
    }

    void emitInstruction(IRInstruction* instr, llvm::Value* CoroHdl = nullptr) {
        if (!instr) return;
        if (instr->result >= 0 && instr->result >= (int)ssaValues.size()) {
            ssaValues.resize(static_cast<size_t>(instr->result) + 256, nullptr);
        }
        auto setResult = [&](llvm::Value* v) {
            if (instr->result >= 0 && static_cast<size_t>(instr->result) < ssaValues.size()) {
                ssaValues[instr->result] = v;
            }
        };
        auto nilConst = [&]() -> llvm::Value* {
            return llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_NULL), false));
        };
        switch (instr->opcode) {
            case IR_OP_NOP:
                break;
            case IR_OP_CONST: {
                llvm::Value* v = nilConst();
                if (instr->operandCount >= 1) {
                    Value c = instr->operands[0].as.constant;
                    if (IS_NUMBER(c)) {
                        double num = AS_NUMBER(c);
                        uint64_t bits;
                        memcpy(&bits, &num, sizeof(double));
                        v = llvm::ConstantInt::get(*Context, llvm::APInt(64, bits, false));
                    } else if (IS_BOOL(c)) {
                        v = llvm::ConstantInt::get(*Context, llvm::APInt(64, AS_BOOL(c) ? (QNAN | TAG_TRUE) : (QNAN | TAG_FALSE), false));
                    } else if (IS_NIL(c)) {
                        v = nilConst();
                    } else if (IS_STRING(c)) {
                        ObjString* strObj = AS_STRING(c);
                        llvm::Constant *StrConstant = llvm::ConstantDataArray::getString(*Context, strObj->chars);
                        llvm::GlobalVariable *ValidStr = new llvm::GlobalVariable(*ModuleOb, StrConstant->getType(), true,
                            llvm::GlobalValue::PrivateLinkage, StrConstant, ".str");
                        
                        llvm::Function *AllocFunc = ModuleOb->getFunction("prox_rt_const_string");
                        llvm::Value* Zero = Builder->getInt32(0);
                        llvm::Value* Args[] = { Zero, Zero };
                        llvm::Value* StrPtr = Builder->CreateInBoundsGEP(StrConstant->getType(), ValidStr, Args);
                        
                        v = Builder->CreateCall(AllocFunc, {
                            StrPtr,
                            Builder->getInt32(strObj->length)
                        }, "strObj");
                    }
                }
                setResult(v);
                break;
            }
            case IR_OP_ADD:
            case IR_OP_SUB:
            case IR_OP_MUL:
            case IR_OP_DIV: {
                if (instr->operandCount < 2) { setResult(nilConst()); break; }
                llvm::Value* L = getOperand(instr->operands[0]);
                llvm::Value* R = getOperand(instr->operands[1]);
                if (!L) L = nilConst();
                if (!R) R = nilConst();
                if (instr->type == IR_TYPE_INT || instr->type == IR_TYPE_FLOAT) {
                    llvm::Value* LF = Builder->CreateBitCast(L, Builder->getDoubleTy(), "l_cast");
                    llvm::Value* RF = Builder->CreateBitCast(R, Builder->getDoubleTy(), "r_cast");
                    llvm::Value* ResF = nullptr;
                    if (instr->opcode == IR_OP_ADD) ResF = Builder->CreateFAdd(LF, RF, "fadd");
                    else if (instr->opcode == IR_OP_SUB) ResF = Builder->CreateFSub(LF, RF, "fsub");
                    else if (instr->opcode == IR_OP_MUL) ResF = Builder->CreateFMul(LF, RF, "fmul");
                    else if (instr->opcode == IR_OP_DIV) ResF = Builder->CreateFDiv(LF, RF, "fdiv");
                    setResult(Builder->CreateBitCast(ResF, Builder->getInt64Ty(), "res_cast"));
                } else {
                    const char* fname = "prox_rt_add";
                    if (instr->opcode == IR_OP_SUB) fname = "prox_rt_sub";
                    else if (instr->opcode == IR_OP_MUL) fname = "prox_rt_mul";
                    else if (instr->opcode == IR_OP_DIV) fname = "prox_rt_div";
                    
                    llvm::Function *OpFunc = ModuleOb->getFunction(fname);
                    if (!OpFunc) {
                        llvm::FunctionType* OpType = llvm::FunctionType::get(Builder->getInt64Ty(), {Builder->getInt64Ty(), Builder->getInt64Ty()}, false);
                        OpFunc = llvm::Function::Create(OpType, llvm::Function::ExternalLinkage, fname, ModuleOb.get());
                    }
                    setResult(Builder->CreateCall(OpFunc, {L, R}, "optmp"));
                }
                break;
            }
            case IR_OP_NEG: {
                llvm::Value* R = (instr->operandCount >= 1) ? getOperand(instr->operands[0]) : nullptr;
                if (!R) { setResult(nilConst()); break; }
                llvm::Value* RF = Builder->CreateBitCast(R, Builder->getDoubleTy(), "neg_cast");
                llvm::Value* Neg = Builder->CreateFNeg(RF, "fneg");
                setResult(Builder->CreateBitCast(Neg, Builder->getInt64Ty(), "neg_box"));
                break;
            }
            case IR_OP_NOT: {
                llvm::Value* R = (instr->operandCount >= 1) ? getOperand(instr->operands[0]) : nullptr;
                if (!R) { setResult(llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_TRUE), false))); break; }
                llvm::Value* isFalse = Builder->CreateICmpEQ(R, llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_FALSE), false)));
                llvm::Value* isNil = Builder->CreateICmpEQ(R, nilConst());
                llvm::Value* isFalsy = Builder->CreateOr(isFalse, isNil, "is_falsy");
                llvm::Value* tVal = llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_TRUE), false));
                llvm::Value* fVal = llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_FALSE), false));
                setResult(Builder->CreateSelect(isFalsy, tVal, fVal, "not_res"));
                break;
            }
            case IR_OP_CMP_LT:
            case IR_OP_CMP_GT:
            case IR_OP_CMP_EQ: {
                if (instr->operandCount < 2) { setResult(nilConst()); break; }
                llvm::Value* L = getOperand(instr->operands[0]);
                llvm::Value* R = getOperand(instr->operands[1]);
                if (!L || !R) { setResult(llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_FALSE), false))); break; }
                llvm::Value* cmp = nullptr;
                if (instr->opcode == IR_OP_CMP_EQ) {
                    cmp = Builder->CreateICmpEQ(L, R, "cmpeq");
                } else {
                    llvm::Value* LF = Builder->CreateBitCast(L, Builder->getDoubleTy(), "cmpl");
                    llvm::Value* RF = Builder->CreateBitCast(R, Builder->getDoubleTy(), "cmpr");
                    cmp = (instr->opcode == IR_OP_CMP_LT)
                        ? Builder->CreateFCmpOLT(LF, RF, "cmplt")
                        : Builder->CreateFCmpOGT(LF, RF, "cmpgt");
                }
                llvm::Value* tVal = llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_TRUE), false));
                llvm::Value* fVal = llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_FALSE), false));
                setResult(Builder->CreateSelect(cmp, tVal, fVal, "cmp_box"));
                break;
            }
            case IR_OP_ALLOCA: {
                if (!instr->escapes) {
                    llvm::Value* stackAlloc = Builder->CreateAlloca(Builder->getInt64Ty(), nullptr, "stack_obj");
                    llvm::Value* ptrAsInt = Builder->CreatePtrToInt(stackAlloc, Builder->getInt64Ty());
                    llvm::Value* objTag = llvm::ConstantInt::get(*Context, llvm::APInt(64, (SIGN_BIT | QNAN), false));
                    setResult(Builder->CreateOr(ptrAsInt, objTag, "boxed_stack_obj"));
                } else {
                    llvm::Function *AllocFunc = ModuleOb->getFunction("prox_rt_allocate");
                    if (!AllocFunc) {
                        llvm::FunctionType* AllocType = llvm::FunctionType::get(Builder->getInt64Ty(), {}, false);
                        AllocFunc = llvm::Function::Create(AllocType, llvm::Function::ExternalLinkage, "prox_rt_allocate", ModuleOb.get());
                    }
                    setResult(Builder->CreateCall(AllocFunc, {}, "heap_obj"));
                }
                break;
            }
            case IR_OP_LOAD_VAR: {
                llvm::Value* Slot = (instr->operandCount >= 1) ? getOperand(instr->operands[0]) : nullptr;
                if (!Slot) { setResult(nilConst()); break; }
                llvm::Value* clearMask = llvm::ConstantInt::get(*Context, llvm::APInt(64, ~(SIGN_BIT | QNAN), false));
                llvm::Value* rawAddr = Builder->CreateAnd(Slot, clearMask, "raw_ptr_int");
                llvm::Value* Ptr = Builder->CreateIntToPtr(rawAddr, Builder->getPtrTy(), "slot_ptr");
                setResult(Builder->CreateLoad(Builder->getInt64Ty(), Ptr, "loadtmp"));
                break;
            }
            case IR_OP_STORE_VAR: {
                if (instr->operandCount >= 2) {
                    llvm::Value* Slot = getOperand(instr->operands[0]);
                    llvm::Value* Val = getOperand(instr->operands[1]);
                    if (Slot && Val) {
                        llvm::Value* clearMask = llvm::ConstantInt::get(*Context, llvm::APInt(64, ~(SIGN_BIT | QNAN), false));
                        llvm::Value* rawAddr = Builder->CreateAnd(Slot, clearMask, "raw_ptr_int");
                        llvm::Value* Ptr = Builder->CreateIntToPtr(rawAddr, Builder->getPtrTy(), "slot_ptr");
                        Builder->CreateStore(Val, Ptr);
                    }
                }
                break;
            }
            
            case IR_OP_AWAIT: {
                if (instr->operandCount < 1) { setResult(nilConst()); break; }
                llvm::Value* TaskToAwait = getOperand(instr->operands[0]);
                if (!TaskToAwait) TaskToAwait = nilConst();

                if (!CoroHdl) {
                    llvm::Function* FRunWait = ModuleOb->getFunction("prox_rt_run_and_wait");
                    if (FRunWait) {
                        setResult(Builder->CreateCall(FRunWait, {TaskToAwait}, "await_res"));
                    } else {
                        setResult(nilConst());
                    }
                    return;
                }
                
                llvm::Function* FAwait = ModuleOb->getFunction("prox_rt_await");
                if (FAwait) {
                    Builder->CreateCall(FAwait, {TaskToAwait});
                }
                
                llvm::Function* FCoroSuspend = ModuleOb->getFunction("llvm.coro.suspend");
                llvm::Value* SuspendResult = Builder->CreateCall(FCoroSuspend, {
                    llvm::ConstantTokenNone::get(*Context), 
                     Builder->getInt1(0)
                });
                
                llvm::BasicBlock* ResumeBB = llvm::BasicBlock::Create(*Context, "await.resume", Builder->GetInsertBlock()->getParent());
                llvm::BasicBlock* CleanupBB = llvm::BasicBlock::Create(*Context, "await.cleanup", Builder->GetInsertBlock()->getParent());
                llvm::BasicBlock* SuspendBB = llvm::BasicBlock::Create(*Context, "await.suspend", Builder->GetInsertBlock()->getParent());
                
                llvm::SwitchInst* SI = Builder->CreateSwitch(SuspendResult, SuspendBB, 2);
                SI->addCase(Builder->getInt8(0), ResumeBB);
                SI->addCase(Builder->getInt8(1), CleanupBB);
                
                Builder->SetInsertPoint(SuspendBB);
                Builder->CreateRet(nilConst());

                Builder->SetInsertPoint(CleanupBB);
                Builder->CreateUnreachable();

                Builder->SetInsertPoint(ResumeBB);
                setResult(TaskToAwait); 
                break;
            }

            case IR_OP_JUMP: {
                if (instr->operandCount >= 1 && instr->operands[0].type == OPERAND_BLOCK &&
                    blockMap[instr->operands[0].as.block]) {
                    Builder->CreateBr(blockMap[instr->operands[0].as.block]);
                }
                break;
            }
            case IR_OP_JUMP_IF: {
                if (instr->operandCount >= 3 &&
                    instr->operands[1].type == OPERAND_BLOCK &&
                    instr->operands[2].type == OPERAND_BLOCK) {
                    llvm::Value* Cond = getOperand(instr->operands[0]);
                    llvm::BasicBlock* Then = blockMap[instr->operands[1].as.block];
                    llvm::BasicBlock* Else = blockMap[instr->operands[2].as.block];
                    if (Cond && Then && Else) {
                        llvm::Value* notZero = Builder->CreateICmpNE(Cond, llvm::ConstantInt::get(*Context, llvm::APInt(64, 0)), "nz");
                        llvm::Value* notFalse = Builder->CreateICmpNE(Cond, llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_FALSE), false)), "nf");
                        llvm::Value* notNil = Builder->CreateICmpNE(Cond, nilConst(), "nn");
                        llvm::Value* truthy = Builder->CreateAnd(notZero, Builder->CreateAnd(notFalse, notNil), "ifcond");
                        Builder->CreateCondBr(truthy, Then, Else);
                    }
                }
                break;
            }
            case IR_OP_PHI: {
                setResult(Builder->CreatePHI(Builder->getInt64Ty(), instr->operandCount / 2, "phitmp"));
                break;
            }
            case IR_OP_RETURN: {
                llvm::Value* V = (instr->operandCount > 0) ? getOperand(instr->operands[0]) : nullptr;
                if (!V) {
                   V = nilConst();
                }
                
                if (CoroHdl) {
                    llvm::Function* FCoroEnd = ModuleOb->getFunction("llvm.coro.end");
                    Builder->CreateCall(FCoroEnd, {llvm::ConstantPointerNull::get(Builder->getPtrTy()), Builder->getInt1(0)});
                    Builder->CreateUnreachable();
                } else {
                    Builder->CreateRet(V);
                }
                break;
            }
            case IR_OP_CALL: {
                if (instr->operandCount < 1) { setResult(nilConst()); break; }
                llvm::Value* CalleeVal = getOperand(instr->operands[0]);
                if (!CalleeVal) { setResult(nilConst()); break; }
                llvm::Value* CalleePtr = CalleeVal->getType()->isPointerTy()
                    ? CalleeVal
                    : Builder->CreateIntToPtr(CalleeVal, Builder->getPtrTy(), "callee_ptr");
                std::vector<llvm::Value*> Args;
                std::vector<llvm::Type*> ArgTypes;
                for (int i = 1; i < instr->operandCount; i++) {
                    llvm::Value* Arg = getOperand(instr->operands[i]);
                    if (!Arg) Arg = nilConst();
                    Args.push_back(Arg);
                    ArgTypes.push_back(Arg->getType());
                }
                
                llvm::FunctionType *FT = llvm::FunctionType::get(Builder->getInt64Ty(), ArgTypes, false);
                llvm::CallInst* Call = Builder->CreateCall(FT, CalleePtr, Args, "calltmp");
                setResult(Call);
                break;
            }
            default:
                break;
        }
    }
    

    void setupSchedulerHelpers() {
        // void prox_rt_resume(i8* hdl)
        llvm::FunctionType *ResumeType = llvm::FunctionType::get(
            Builder->getVoidTy(),
            {Builder->getPtrTy()},
            false
        );
        llvm::Function* FResume = llvm::Function::Create(ResumeType, llvm::Function::ExternalLinkage, "prox_rt_resume", ModuleOb.get());
        
        // Implement prox_rt_resume wrapper
        llvm::BasicBlock* Entry = llvm::BasicBlock::Create(*Context, "entry", FResume);
        llvm::IRBuilder<> ResBuilder(Entry);
        
        // Declare llvm.coro.resume manually instead of Intrinsic::getDeclaration for LLVM 15+ compatibility
        llvm::Function* FCoroResume = ModuleOb->getFunction("llvm.coro.resume");
        if (!FCoroResume) {
            llvm::FunctionType *CoroResumeType = llvm::FunctionType::get(
                Builder->getVoidTy(),
                {Builder->getPtrTy()},
                false
            );
            FCoroResume = llvm::Function::Create(CoroResumeType, llvm::Function::ExternalLinkage, "llvm.coro.resume", ModuleOb.get());
        }
        
        ResBuilder.CreateCall(FCoroResume, {FResume->arg_begin()});
        ResBuilder.CreateRetVoid();

        // void prox_rt_await(Value task)
        llvm::FunctionType *AwaitType = llvm::FunctionType::get(
            Builder->getVoidTy(),
            {Builder->getInt64Ty()},
            false
        );
        llvm::Function::Create(AwaitType, llvm::Function::ExternalLinkage, "prox_rt_await", ModuleOb.get());
    
        // Value prox_rt_run_and_wait(Value task)
        llvm::FunctionType *RunWaitType = llvm::FunctionType::get(
            Builder->getInt64Ty(),
            {Builder->getInt64Ty()},
            false
        );
        llvm::Function::Create(RunWaitType, llvm::Function::ExternalLinkage, "prox_rt_run_and_wait", ModuleOb.get());
    }

    // Call this from setupRuntimeTypes or Constructor
    
    llvm::Value* getOperand(IROperand& op) {
        if (op.type == OPERAND_CONST) {
             if (IS_NUMBER(op.as.constant)) {
                double num = AS_NUMBER(op.as.constant);
                uint64_t bits;
                memcpy(&bits, &num, sizeof(double));
                return llvm::ConstantInt::get(*Context, llvm::APInt(64, bits, false));
            } else if (IS_BOOL(op.as.constant)) {
                return llvm::ConstantInt::get(*Context, llvm::APInt(64, AS_BOOL(op.as.constant) ? (QNAN | TAG_TRUE) : (QNAN | TAG_FALSE), false));
            } else if (IS_NIL(op.as.constant)) {
                return llvm::ConstantInt::get(*Context, llvm::APInt(64, (QNAN | TAG_NULL), false));
            }
            return nullptr;
        } else if (op.type == OPERAND_VAL) {
            if (op.as.ssaVal >= 0 && (size_t)op.as.ssaVal < ssaValues.size()) {
                return ssaValues[op.as.ssaVal];
            }
        }
        return nullptr;
    }
};

extern "C" void emitLLVM(IRModule* module) {
    LLVMEmitter emitter;
    emitter.setupSchedulerHelpers(); // Add helpers
    emitter.emitModule(module);
}

#endif // USE_LLVM_BACKEND
