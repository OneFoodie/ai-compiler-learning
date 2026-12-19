#include "mini_passes.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/Alignment.h"

#include <utility>

using namespace llvm;

namespace mini {
namespace {

void collectBlocksPreorder(BasicBlock *BB, SmallPtrSetImpl<BasicBlock *> &Visited,
                           SmallVectorImpl<BasicBlock *> &Order) {
  if (!Visited.insert(BB).second) return;
  Order.push_back(BB);
  for (BasicBlock *Succ : successors(BB))
    collectBlocksPreorder(Succ, Visited, Order);
}

bool isSupportedCallee(Function *Callee) {
  if (!Callee || Callee->isDeclaration() || Callee->isVarArg() ||
      Callee->isIntrinsic() || Callee->hasPersonalityFn())
    return false;
  if (Callee->getInstructionCount() > 64) return false;  // 简单代码体积上限

  Type *RetTy = Callee->getReturnType();
  if (!RetTy->isVoidTy() && !(RetTy->isIntegerTy() ||
                              RetTy->isFloatingPointTy() ||
                              RetTy->isPointerTy()))
    return false;

  for (Argument &Arg : Callee->args()) {
    if (Arg.hasByValAttr() || Arg.hasStructRetAttr() || Arg.hasInAllocaAttr())
      return false;
    if (!(Arg.getType()->isIntegerTy() || Arg.getType()->isFloatingPointTy() ||
          Arg.getType()->isPointerTy()))
      return false;
  }

  if (Callee->empty()) return false;
  SmallPtrSet<BasicBlock *, 8> Visited;
  SmallVector<BasicBlock *, 8> Order;
  collectBlocksPreorder(&Callee->getEntryBlock(), Visited, Order);
  if (Visited.size() != Callee->size()) return false;  // 有不可达块，保守跳过

  for (BasicBlock &BB : *Callee) {
    if (BB.empty()) return false;
    for (Instruction &I : BB) {
      if (isa<PHINode>(&I)) continue;
      if (isa<BinaryOperator>(&I)) continue;
      unsigned Op = I.getOpcode();
      if (Op == Instruction::FNeg) continue;
      if (isa<ICmpInst>(&I) || isa<FCmpInst>(&I) || isa<SelectInst>(&I))
        continue;
      if (Instruction::isCast(Op)) continue;
      if (auto *LI = dyn_cast<LoadInst>(&I)) {
        if (!LI->isSimple()) return false;
        continue;
      }
      if (auto *SI = dyn_cast<StoreInst>(&I)) {
        if (!SI->isSimple()) return false;
        continue;
      }
      if (isa<GetElementPtrInst>(&I)) continue;
      if (auto *AI = dyn_cast<AllocaInst>(&I)) {
        if (!AI->isStaticAlloca() || AI->getAddressSpace() != 0) return false;
        continue;
      }
      if (isa<SwitchInst>(&I)) continue;
      if (auto *CI = dyn_cast<CallInst>(&I)) {
        if (CI->isInlineAsm() || CI->isMustTailCall() ||
            CI->hasOperandBundles() || CI->getFunctionType()->isVarArg())
          return false;
        Function *InnerCallee = CI->getCalledFunction();
        if (!InnerCallee || InnerCallee->isIntrinsic()) return false;
        Type *CTy = CI->getType();
        if (!CTy->isVoidTy() && !(CTy->isIntegerTy() ||
                                  CTy->isFloatingPointTy() ||
                                  CTy->isPointerTy()))
          return false;
        continue;
      }
      if (isa<UncondBrInst>(&I) || isa<CondBrInst>(&I) ||
          isa<ReturnInst>(&I))
        continue;
      // 排除 call / alloca / switch / invoke / 异常等，保持叶子函数限制
      return false;
    }
  }
  return true;
}

bool isRecursiveCallee(Function *Callee) {
  SmallPtrSet<Function *, 16> Visited;
  SmallVector<Function *, 16> Stack;
  for (BasicBlock &BB : *Callee) {
    for (Instruction &I : BB) {
      if (auto *CB = dyn_cast<CallBase>(&I)) {
        if (Function *F = CB->getCalledFunction()) {
          if (F == Callee) return true;
          if (Visited.insert(F).second) Stack.push_back(F);
        }
      }
    }
  }
  while (!Stack.empty()) {
    Function *F = Stack.pop_back_val();
    if (F->isDeclaration()) continue;
    for (BasicBlock &BB : *F) {
      for (Instruction &I : BB) {
        if (auto *CB = dyn_cast<CallBase>(&I)) {
          if (Function *G = CB->getCalledFunction()) {
            if (G == Callee) return true;
            if (Visited.insert(G).second) Stack.push_back(G);
          }
        }
      }
    }
  }
  return false;
}

bool inlineCall(CallInst *CI, Function *Callee) {
  Function *Caller = CI->getFunction();
  if (!Caller || !Callee) return false;
  BasicBlock *OrigBB = CI->getParent();
  LLVMContext &Ctx = Caller->getContext();

  SmallPtrSet<BasicBlock *, 8> Visited;
  SmallVector<BasicBlock *, 8> Order;
  collectBlocksPreorder(&Callee->getEntryBlock(), Visited, Order);

  DenseMap<const BasicBlock *, BasicBlock *> BBMap;
  for (BasicBlock *OldBB : Order) {
    BasicBlock *NewBB =
        BasicBlock::Create(Ctx, OldBB->getName() + ".inl", Caller);
    BBMap[OldBB] = NewBB;
  }
  BasicBlock *Cont = BasicBlock::Create(Ctx, OrigBB->getName() + ".cont", Caller);

  DenseMap<Value *, Value *> VMap;
  for (unsigned i = 0; i < Callee->arg_size(); ++i)
    VMap[Callee->getArg(i)] = CI->getArgOperand(i);

  auto mapValue = [&](Value *V) -> Value * {
    auto It = VMap.find(V);
    return It != VMap.end() ? It->second : V;
  };

  // 1. 先克隆 phi 节点（填入值需要等所有指令克隆完）
  for (BasicBlock *OldBB : Order) {
    BasicBlock *NewBB = BBMap[OldBB];
    for (Instruction &I : *OldBB) {
      auto *Phi = dyn_cast<PHINode>(&I);
      if (!Phi) break;
      auto *NewPhi = PHINode::Create(Phi->getType(), Phi->getNumIncomingValues(),
                                     Phi->getName() + ".inl");
      NewPhi->insertBefore(*NewBB, NewBB->begin());
      VMap[Phi] = NewPhi;
    }
  }

  // 2. 按前序（支配者在前）克隆普通指令；return 改为跳转到 Cont
  SmallVector<std::pair<Value *, BasicBlock *>, 4> Returns;
  for (BasicBlock *OldBB : Order) {
    BasicBlock *NewBB = BBMap[OldBB];
    IRBuilder<> B(NewBB);
    for (Instruction &I : *OldBB) {
      if (isa<PHINode>(&I)) continue;

      if (auto *AI = dyn_cast<AllocaInst>(&I)) {
        // 静态 alloca 移到调用者入口块顶部，保证其生命周期覆盖整个调用者
        BasicBlock &CallerEntry = Caller->getEntryBlock();
        IRBuilder<> EntryB(&*CallerEntry.getFirstInsertionPt());
        Value *ArraySize = AI->getArraySize() ? mapValue(AI->getArraySize())
                                              : nullptr;
        AllocaInst *NA = EntryB.CreateAlloca(
            AI->getAllocatedType(), ArraySize, AI->getName() + ".inl");
        NA->setAlignment(AI->getAlign());
        VMap[&I] = NA;
        continue;
      }
      if (auto *BO = dyn_cast<BinaryOperator>(&I)) {
        Value *L = mapValue(BO->getOperand(0));
        Value *R = mapValue(BO->getOperand(1));
        Value *NV = B.CreateBinOp(static_cast<Instruction::BinaryOps>(I.getOpcode()), L, R);
        VMap[&I] = NV;
        continue;
      }
      if (I.getOpcode() == Instruction::FNeg) {
        Value *NV = B.CreateFNeg(mapValue(I.getOperand(0)));
        VMap[&I] = NV;
        continue;
      }
      if (auto *Cmp = dyn_cast<ICmpInst>(&I)) {
        Value *NV = B.CreateICmp(Cmp->getPredicate(), mapValue(Cmp->getOperand(0)),
                                 mapValue(Cmp->getOperand(1)));
        VMap[&I] = NV;
        continue;
      }
      if (auto *Cmp = dyn_cast<FCmpInst>(&I)) {
        Value *NV = B.CreateFCmp(Cmp->getPredicate(), mapValue(Cmp->getOperand(0)),
                                 mapValue(Cmp->getOperand(1)));
        VMap[&I] = NV;
        continue;
      }
      if (auto *Sel = dyn_cast<SelectInst>(&I)) {
        Value *NV = B.CreateSelect(mapValue(Sel->getCondition()),
                                   mapValue(Sel->getTrueValue()),
                                   mapValue(Sel->getFalseValue()));
        VMap[&I] = NV;
        continue;
      }
      if (Instruction::isCast(I.getOpcode())) {
        Value *NV = B.CreateCast(static_cast<Instruction::CastOps>(I.getOpcode()),
                                 mapValue(I.getOperand(0)), I.getType());
        VMap[&I] = NV;
        continue;
      }
      if (auto *LI = dyn_cast<LoadInst>(&I)) {
        Value *Ptr = mapValue(LI->getPointerOperand());
        LoadInst *NL = B.CreateAlignedLoad(LI->getType(), Ptr,
                                           MaybeAlign(LI->getAlign()));
        VMap[&I] = NL;
        continue;
      }
      if (auto *SI = dyn_cast<StoreInst>(&I)) {
        Value *Val = mapValue(SI->getValueOperand());
        Value *Ptr = mapValue(SI->getPointerOperand());
        B.CreateAlignedStore(Val, Ptr, MaybeAlign(SI->getAlign()));
        continue;
      }
      if (auto *GEP = dyn_cast<GetElementPtrInst>(&I)) {
        SmallVector<Value *, 4> Idx;
        for (unsigned i = 1; i < GEP->getNumOperands(); ++i)
          Idx.push_back(mapValue(GEP->getOperand(i)));
        Value *Base = mapValue(GEP->getPointerOperand());
        Value *NV = GEP->isInBounds()
                        ? B.CreateInBoundsGEP(GEP->getSourceElementType(), Base, Idx)
                        : B.CreateGEP(GEP->getSourceElementType(), Base, Idx);
        VMap[&I] = NV;
        continue;
      }
      if (auto *Call = dyn_cast<CallInst>(&I)) {
        SmallVector<Value *, 8> Args;
        for (Value *Arg : Call->args()) Args.push_back(mapValue(Arg));
        CallInst *NewCall = B.CreateCall(Call->getFunctionType(),
                                         Call->getCalledFunction(), Args);
        NewCall->setAttributes(Call->getAttributes());
        NewCall->setCallingConv(Call->getCallingConv());
        VMap[&I] = NewCall;
        continue;
      }
      if (auto *Br = dyn_cast<UncondBrInst>(&I)) {
        auto It = BBMap.find(Br->getSuccessor(0));
        if (It == BBMap.end()) return false;
        B.CreateBr(It->second);
        continue;
      }
      if (auto *Br = dyn_cast<CondBrInst>(&I)) {
        Value *Cond = mapValue(Br->getCondition());
        auto TIt = BBMap.find(Br->getSuccessor(0));
        auto FIt = BBMap.find(Br->getSuccessor(1));
        if (TIt == BBMap.end() || FIt == BBMap.end()) return false;
        B.CreateCondBr(Cond, TIt->second, FIt->second);
        continue;
      }
      if (auto *Sw = dyn_cast<SwitchInst>(&I)) {
        Value *Cond = mapValue(Sw->getCondition());
        auto DefIt = BBMap.find(Sw->getDefaultDest());
        if (DefIt == BBMap.end()) return false;
        SwitchInst *NS = B.CreateSwitch(Cond, DefIt->second, Sw->getNumCases());
        for (auto &Case : Sw->cases()) {
          auto CIt = BBMap.find(Case.getCaseSuccessor());
          if (CIt == BBMap.end()) return false;
          NS->addCase(Case.getCaseValue(), CIt->second);
        }
        continue;
      }
      if (auto *Ret = dyn_cast<ReturnInst>(&I)) {
        Value *RV = Ret->getReturnValue() ? mapValue(Ret->getReturnValue())
                                          : nullptr;
        Returns.push_back({RV, NewBB});
        B.CreateBr(Cont);
        continue;
      }
      return false;
    }
  }

  // 3. 填充克隆 phi 的入边
  for (BasicBlock *OldBB : Order) {
    for (Instruction &I : *OldBB) {
      auto *Phi = dyn_cast<PHINode>(&I);
      if (!Phi) break;
      auto *NewPhi = cast<PHINode>(VMap[Phi]);
      for (unsigned i = 0; i < Phi->getNumIncomingValues(); ++i) {
        auto BIt = BBMap.find(Phi->getIncomingBlock(i));
        if (BIt == BBMap.end()) return false;
        NewPhi->addIncoming(mapValue(Phi->getIncomingValue(i)), BIt->second);
      }
    }
  }

  // 4. 拆分原调用块：call 之后的指令移到 Cont，原块改为跳转到被调入口
  auto CallIt = CI->getIterator();
  Cont->splice(Cont->end(), OrigBB, std::next(CallIt), OrigBB->end());

  Type *RetTy = Callee->getReturnType();
  if (!RetTy->isVoidTy()) {
    if (Returns.empty()) return false;
    PHINode *RetPhi = PHINode::Create(
        RetTy, static_cast<unsigned>(Returns.size()), CI->getName() + ".inl");
    RetPhi->insertBefore(*Cont, Cont->begin());
    for (auto &R : Returns) RetPhi->addIncoming(R.first, R.second);
    CI->replaceAllUsesWith(RetPhi);
  }
  CI->eraseFromParent();

  // Cont 内的旧终结指令原本属于 OrigBB，需要把后继 phi 中的前驱块改名为 Cont
  Instruction *ContTerm = Cont->getTerminator();
  for (unsigned i = 0; i < ContTerm->getNumSuccessors(); ++i) {
    BasicBlock *Succ = ContTerm->getSuccessor(i);
    for (PHINode &Phi : Succ->phis()) {
      for (unsigned j = 0; j < Phi.getNumIncomingValues(); ++j) {
        if (Phi.getIncomingBlock(j) == OrigBB)
          Phi.setIncomingBlock(j, Cont);
      }
    }
  }

  BasicBlock *CloneEntry = BBMap[&Callee->getEntryBlock()];
  IRBuilder<> OrigB(OrigBB);
  OrigB.CreateBr(CloneEntry);
  return true;
}

}  // namespace

PreservedAnalyses MiniInlinePass::run(Module &M, ModuleAnalysisManager &) {
  DenseMap<Function *, bool> RecursiveCache;
  unsigned Inlined = 0;

  // 多轮：内联后会克隆出被调函数内部的调用点，下一轮可继续内联调用链
  for (unsigned Round = 0; Round < 8 && Inlined < 128; ++Round) {
    SmallVector<CallInst *, 16> Calls;
    for (Function &F : M) {
      if (F.isDeclaration()) continue;
      for (BasicBlock &BB : F) {
        for (Instruction &I : BB) {
          if (auto *CI = dyn_cast<CallInst>(&I)) Calls.push_back(CI);
        }
      }
    }

    bool Progress = false;
    for (CallInst *CI : Calls) {
      if (!CI->getParent()) continue;
      if (CI->isInlineAsm() || CI->hasOperandBundles() || CI->isMustTailCall())
        continue;
      Function *Callee = CI->getCalledFunction();
      if (!Callee || !isSupportedCallee(Callee)) continue;
      auto It = RecursiveCache.find(Callee);
      bool Recursive;
      if (It == RecursiveCache.end()) {
        Recursive = isRecursiveCallee(Callee);
        RecursiveCache[Callee] = Recursive;
      } else {
        Recursive = It->second;
      }
      if (Recursive) continue;
      if (inlineCall(CI, Callee)) {
        ++Inlined;
        Progress = true;
      }
    }
    if (!Progress) break;
  }

  // 清理内联后已无使用者的 internal/private 函数定义
  SmallVector<Function *, 8> DeadFunctions;
  for (Function &F : M) {
    if (!F.isDeclaration() && F.hasLocalLinkage() && F.use_empty())
      DeadFunctions.push_back(&F);
  }
  for (Function *F : DeadFunctions) F->eraseFromParent();

  if (Stats) Stats->inlinedCalls += Inlined;
  if (Inlined == 0 && DeadFunctions.empty()) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
