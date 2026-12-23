// A pass plugin for Clang 20 when it compiles for Windows (decision 0210 item 9). The
// toolchain file windows-x86_64.cmake beside this one builds it when CMake configures, and
// passes it to every compile with -fpass-plugin.
//
// When Clang splits a coroutine it moves the variables that outlive a suspension from the
// stack to the coroutine's frame. For Windows it also moves two that must stay:
//
// - The slot of a caught object. Windows' unwinder writes the object, or a pointer to it,
//   at a fixed distance from the stack frame of the function with the handler. When that
//   function is inlined into a coroutine and its slot moved, the handler reads garbage.
//   Clang 22.1.7 is the first release without this defect (llvm/llvm-project#186728).
// - The slot of the object the coroutine returns to its caller. get_return_object then writes
//   to the frame, and the caller gets what the frame holds after it was freed, or, when the
//   promise has get_return_object_on_allocation_failure, a stack slot nobody wrote. Inlining
//   get_return_object hides it (bug-reports/clang/001-coroutine-return-object-lost).
//
// The first pass runs before any inlining and marks both kinds "coro.outside.frame", which
// the splitter obeys. The mark stays on a slot when its function is inlined.
//
// The last pass runs after the splitting and fails the compile for each handler whose slot
// is not on the stack, and for each caught object's slot read or written in a function that
// has no handler for it: a slot some code still used after a suspension. It names the
// function and, with debug information, the line. It does not check return slots.
//
// With CATCH_ON_STACK_CHECK_ONLY defined there is no first pass, so a test can see the last
// one report the defect.
#include <llvm/ADT/SmallPtrSet.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/Demangle/Demangle.h>
#include <llvm/IR/DiagnosticInfo.h>
#include <llvm/IR/InstIterator.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Metadata.h>
#include <llvm/IR/PassManager.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/PassPlugin.h>

namespace {

constexpr unsigned outside_frame = llvm::LLVMContext::MD_coro_outside_frame;
// Beside that mark on a return slot, which the last pass leaves alone: a coroutine's start,
// inlined, leaves the slot to a caller that uses it as any other variable.
constexpr const char* return_slot = "vtr.return.slot";

// The slot of a handler for a C++ exception: its third argument, null when it names no
// object. Null too for a pad of another kind.
llvm::Value* slot_of(const llvm::Instruction& instruction) {
  const auto* pad = llvm::dyn_cast<llvm::CatchPadInst>(&instruction);
  if (!pad || pad->arg_size() != 3)
    return nullptr;
  llvm::Value* slot = pad->getArgOperand(2)->stripPointerCasts();
  return llvm::isa<llvm::ConstantPointerNull>(slot) ? nullptr : slot;
}

// The stack slots whose loaded value the function returns, through casts and joins.
llvm::SmallPtrSet<llvm::AllocaInst*, 4> returned_slots(llvm::Function& function) {
  llvm::SmallPtrSet<llvm::AllocaInst*, 4> slots;
  llvm::SmallPtrSet<llvm::Value*, 8> seen;
  llvm::SmallVector<llvm::Value*, 8> values;
  for (llvm::Instruction& instruction : llvm::instructions(function))
    if (auto* end = llvm::dyn_cast<llvm::ReturnInst>(&instruction); end && end->getReturnValue())
      values.push_back(end->getReturnValue());
  while (!values.empty()) {
    llvm::Value* value = values.pop_back_val();
    if (!seen.insert(value).second)
      continue;
    if (auto* load = llvm::dyn_cast<llvm::LoadInst>(value)) {
      llvm::Value* from = load->getPointerOperand()->stripInBoundsConstantOffsets();
      if (auto* slot = llvm::dyn_cast<llvm::AllocaInst>(from))
        slots.insert(slot);
    } else if (auto* cast = llvm::dyn_cast<llvm::CastInst>(value)) {
      values.push_back(cast->getOperand(0));
    } else if (auto* join = llvm::dyn_cast<llvm::PHINode>(value)) {
      for (llvm::Value* incoming : join->incoming_values())
        values.push_back(incoming);
    }
  }
  return slots;
}

void fail(const llvm::Instruction& where, const char* what) {
  const llvm::Function& function = *where.getFunction();
  const std::string text =
      std::string(what) + " in " + llvm::demangle(function.getName()) + " (decision 0210 item 9)";
  function.getContext().diagnose(
      llvm::DiagnosticInfoUnsupported(function, text, where.getDebugLoc()));
}

// The first pass.
struct mark_slots : llvm::PassInfoMixin<mark_slots> {
  llvm::PreservedAnalyses run(llvm::Module& module, llvm::ModuleAnalysisManager&) {
    llvm::MDNode* mark = llvm::MDNode::get(module.getContext(), {});
    for (llvm::Function& function : module) {
      for (llvm::Instruction& instruction : llvm::instructions(function))
        if (auto* slot = llvm::dyn_cast_or_null<llvm::AllocaInst>(slot_of(instruction)))
          slot->setMetadata(outside_frame, mark);
      if (function.isPresplitCoroutine())
        for (llvm::AllocaInst* slot : returned_slots(function)) {
          slot->setMetadata(outside_frame, mark);
          slot->setMetadata(return_slot, mark);
        }
    }
    return llvm::PreservedAnalyses::all();
  }
  static bool isRequired() { return true; } // at -O0 and in optnone functions too
};

// The last pass.
struct check_slots : llvm::PassInfoMixin<check_slots> {
  llvm::PreservedAnalyses run(llvm::Module& module, llvm::ModuleAnalysisManager&) {
    for (llvm::Function& function : module)
      for (llvm::Instruction& instruction : llvm::instructions(function)) {
        if (llvm::Value* slot = slot_of(instruction); slot && !llvm::isa<llvm::AllocaInst>(slot))
          fail(instruction, "the caught object is not on the stack");
        if (auto* slot = llvm::dyn_cast<llvm::AllocaInst>(&instruction);
            slot && slot->hasMetadata(outside_frame) && !slot->hasMetadata(return_slot))
          check_uses(*slot);
      }
    return llvm::PreservedAnalyses::all();
  }
  static void check_uses(const llvm::AllocaInst& slot) {
    const llvm::Instruction* access = nullptr;
    for (const llvm::User* user : slot.users()) {
      if (llvm::isa<llvm::CatchPadInst>(user))
        return;
      if (llvm::isa<llvm::LoadInst>(user) || llvm::isa<llvm::StoreInst>(user))
        access = llvm::cast<llvm::Instruction>(user);
    }
    if (access)
      fail(*access, "a caught object is used after a suspension");
  }
  static bool isRequired() { return true; }
};

} // namespace

extern "C" LLVM_ATTRIBUTE_WEAK llvm::PassPluginLibraryInfo llvmGetPassPluginInfo() {
  return {LLVM_PLUGIN_API_VERSION, "catch_on_stack", "1", [](llvm::PassBuilder& builder) {
#ifndef CATCH_ON_STACK_CHECK_ONLY
            builder.registerPipelineStartEPCallback(
                [](llvm::ModulePassManager& passes, llvm::OptimizationLevel) {
                  passes.addPass(mark_slots());
                });
#endif
            builder.registerOptimizerLastEPCallback(
                [](llvm::ModulePassManager& passes, llvm::OptimizationLevel,
                   llvm::ThinOrFullLTOPhase) { passes.addPass(check_slots()); });
          }};
}
