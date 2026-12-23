// A pass plugin for Clang 20 when it compiles for Windows (decision 0210 item 9). The
// toolchain file windows-x86_64.cmake beside this one builds it when CMake configures, and
// passes it to every compile with -fpass-plugin.
//
// Windows' unwinder writes a caught object, or a pointer to it, into a slot at a fixed
// distance from the stack frame of the function with the handler. When Clang inlines such a
// function into a coroutine and then splits the coroutine, it may move the slot to the
// coroutine's frame on the heap, and the handler reads garbage. Clang 22.1.7 is the first
// release without the defect (llvm/llvm-project#186728).
//
// - The first pass runs before any inlining and marks each slot "coro.outside.frame",
//   which the splitter obeys. The mark stays on the slot when its function is inlined.
// - The last pass runs after the splitting and fails the compile for each handler whose
//   slot is not on the stack, and for each marked slot read or written in a function that
//   has no handler for it: a slot some code still used after a suspension. It names the
//   function and, with debug information, the line.
//
// With CATCH_ON_STACK_CHECK_ONLY defined there is no first pass, so a test can see the last
// one report the defect.
#include <llvm/ADT/STLExtras.h>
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

// The slot of a handler for a C++ exception: its third argument, null when it names no
// object. Null too for a pad of another kind.
llvm::Value* slot_of(const llvm::Instruction& instruction) {
  const auto* pad = llvm::dyn_cast<llvm::CatchPadInst>(&instruction);
  if (!pad || pad->arg_size() != 3)
    return nullptr;
  llvm::Value* slot = pad->getArgOperand(2)->stripPointerCasts();
  return llvm::isa<llvm::ConstantPointerNull>(slot) ? nullptr : slot;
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
    for (llvm::Function& function : module)
      for (llvm::Instruction& instruction : llvm::instructions(function))
        if (auto* slot = llvm::dyn_cast_or_null<llvm::AllocaInst>(slot_of(instruction)))
          slot->setMetadata(outside_frame, llvm::MDNode::get(module.getContext(), {}));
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
        if (llvm::isa<llvm::AllocaInst>(instruction) && instruction.hasMetadata(outside_frame))
          check_uses(instruction);
      }
    return llvm::PreservedAnalyses::all();
  }
  static void check_uses(const llvm::Instruction& slot) {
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
