// Names each PHI that WinEHPrepare of LLVM 20 would replace by poison (LLVM #230940): a plugin that
// looks at the optimized code and changes nothing. Built against LLVM 20 with
// `$(llvm-config-20 --cxxflags) -shared -fPIC`, and loaded with `-fpass-plugin=find_lost_values.so`.
#include <llvm/Demangle/Demangle.h>
#include <llvm/IR/CFG.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/PassManager.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/PassPlugin.h>
#include <llvm/Support/raw_ostream.h>
#include <set>

using namespace llvm;

namespace {

// A block that has no room for a load: a catchswitch.
bool terminal(const BasicBlock* b) { return b->isEHPad() && b->getFirstNonPHI()->isTerminator(); }

struct finder : PassInfoMixin<finder> {
  PreservedAnalyses run(Module& m, ModuleAnalysisManager&) {
    unsigned pads = 0;
    for (Function& f : m) {
      DenseMap<const BasicBlock*, unsigned> place;
      unsigned n = 0;
      for (BasicBlock& b : f)
        place[&b] = n++;
      for (BasicBlock& b : f) {
        if (!b.isEHPad())
          continue;
        for (PHINode& q : b.phis()) {
          ++pads;
          if (terminal(&b)) { // it has a slot only for an ordinary use
            bool used = false;
            for (User* u : q.users()) {
              auto* p = dyn_cast<PHINode>(u);
              used |= !p || !p->getParent()->isEHPad();
            }
            if (!used)
              continue;
          }
          std::set<std::pair<BasicBlock*, Value*>> seen;
          SmallVector<std::pair<BasicBlock*, Value*>> work{{&b, &q}};
          // As insertPHIStore: past a block without room, to the ones before it.
          auto store = [&](BasicBlock* at, Value* v) {
            if (terminal(at)) {
              if (seen.insert({at, v}).second)
                work.push_back({at, v});
              return;
            }
            // Its own slot was made before this store, which so gets no load.
            auto* p = dyn_cast<PHINode>(v);
            if (p && p != &q && terminal(p->getParent()) && place[p->getParent()] < place[&b]) {
              errs() << "LOST " << demangle(f.getName()) << " in " << m.getSourceFileName();
              if (auto* s = f.getSubprogram())
                errs() << " (" << s->getFilename() << ":" << s->getLine() << ")";
              errs() << " type " << *p->getType() << " values";
              for (Value* i : p->incoming_values()) {
                errs() << " ";
                i->printAsOperand(errs(), false);
              }
              errs() << "\n";
            }
          };
          while (!work.empty()) {
            auto [at, v] = work.pop_back_val();
            if (auto* p = dyn_cast<PHINode>(v); p && p->getParent() == at) {
              for (unsigned i = 0; i < p->getNumIncomingValues(); ++i)
                if (!isa<UndefValue>(p->getIncomingValue(i)))
                  store(p->getIncomingBlock(i), p->getIncomingValue(i));
            } else {
              for (BasicBlock* pred : predecessors(at))
                store(pred, v);
            }
          }
        }
      }
    }
    // So that no finding is told from no look.
    errs() << "SCANNED " << m.getSourceFileName() << " pad-phis " << pads << "\n";
    return PreservedAnalyses::all();
  }
  static bool isRequired() { return true; }
};

} // namespace

extern "C" LLVM_ATTRIBUTE_WEAK PassPluginLibraryInfo llvmGetPassPluginInfo() {
  return {LLVM_PLUGIN_API_VERSION, "find-lost-values", "1", [](PassBuilder& b) {
            b.registerOptimizerLastEPCallback([](ModulePassManager& p, OptimizationLevel,
                                                 ThinOrFullLTOPhase) { p.addPass(finder()); });
          }};
}
