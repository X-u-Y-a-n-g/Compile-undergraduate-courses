#ifndef __MIDDLEEND_PASS_ADCE_H__
#define __MIDDLEEND_PASS_ADCE_H__

#include <interfaces/middleend/pass.h>
#include <middleend/module/ir_module.h>
#include <middleend/module/ir_function.h>
#include <middleend/module/ir_block.h>
#include <middleend/module/ir_instruction.h>
#include <middleend/pass/analysis/cfg.h>
#include <deque>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ME
{
    // Dead Code Elimination / Aggressive DCE
    class ADCEPass : public ModulePass
    {
      public:
        explicit ADCEPass(bool aggressive = true) : aggressive(aggressive) {}
        ~ADCEPass() = default;

        void runOnModule(Module& module) override;
        void runOnFunction(Function& function) override;

      private:
        bool runOnce(Function& function);

        void buildDefUse(Analysis::CFG* cfg);
        Operand*      getDefinedOperand(Instruction* inst);
        void          collectOperands(Instruction* inst, std::vector<Operand*>& uses);
        Instruction*  getTerminator(Block* block);
        std::vector<size_t> getSuccessors(Instruction* inst);
        Instruction*  createDefaultRet();

        Operand* findBaseAlloca(Operand* op) const;
        void     computeAllocaUseInfo();

        bool isEssential(Instruction* inst) const;
        void markInstructionLive(Instruction* inst);
        void markBlockLive(size_t blockId);
        void processWorklists();

        void trimControlFlow(bool& modified,
                             std::unordered_map<size_t, std::set<size_t>>& livePreds);
        bool cleanPhiNodes(const std::unordered_map<size_t, std::set<size_t>>& livePreds);
        bool removeDeadInstructions();
        bool removeDeadBlocks(Function& function);

      private:
        bool aggressive;

        Analysis::CFG* cfg;
        Function*      currentFunc;

        mutable std::unordered_map<Operand*, Instruction*> defMap;
        std::unordered_map<Instruction*, size_t>   instBlock;

        std::unordered_set<Operand*> escapedAllocas;
        std::unordered_set<Operand*> loadedAllocas;

        std::unordered_set<Instruction*> liveInsts;
        std::unordered_set<size_t>       liveBlocks;

        std::deque<Instruction*> instWorklist;
        std::deque<size_t>       blockWorklist;
    };
}  // namespace ME

#endif  // __MIDDLEEND_PASS_ADCE_H__
