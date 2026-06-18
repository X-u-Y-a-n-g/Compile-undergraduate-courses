#ifndef __MIDDLEEND_PASS_LICM_H__
#define __MIDDLEEND_PASS_LICM_H__

#include <interfaces/middleend/pass.h>
#include <middleend/module/ir_block.h>
#include <middleend/module/ir_function.h>
#include <middleend/module/ir_instruction.h>
#include <middleend/module/ir_module.h>
#include <middleend/pass/analysis/cfg.h>
#include <middleend/pass/analysis/dominfo.h>
#include <middleend/pass/analysis/loop_analysis.h>
#include <set>
#include <unordered_map>
#include <vector>

namespace ME
{
    class LICMPass : public ModulePass
    {
      public:
        LICMPass()  = default;
        ~LICMPass() = default;

        void runOnModule(Module& module) override;
        void runOnFunction(Function& function) override;

      private:
        Analysis::CFG*       cfg{nullptr};
        Analysis::DomInfo*   domInfo{nullptr};
        Analysis::LoopInfo*  loopInfo{nullptr};
        Function*            currentFunc{nullptr};
        std::unordered_map<Operand*, Instruction*> defMap;
        std::unordered_map<Instruction*, size_t>   instBlock;

      private:
        void collectDefInfo();
        Operand* getDefinedOperand(Instruction* inst);
        void     collectOperands(Instruction* inst, std::vector<Operand*>& uses) const;
        bool     dominates(size_t dom, size_t node) const;

        bool operandAvailableOutsideLoop(Operand* op,
                                         const std::set<size_t>& loopBlocks,
                                         const std::set<Instruction*>& invariants);
        bool isInvariant(Instruction* inst,
                         const Analysis::Loop& loop,
                         const std::set<Instruction*>& invariants);
        bool blockDominatesLatches(size_t blockId, const Analysis::Loop& loop) const;

        void hoistInvariants(const Analysis::Loop& loop, const std::set<Instruction*>& invariants);
        Block* getBlock(size_t blockId) const;
        void   removeFromBlock(Block* block, Instruction* inst);
    };
}  // namespace ME

#endif  // __MIDDLEEND_PASS_LICM_H__
