// mem2reg.h
#ifndef __MIDDLEEND_PASS_MEM2REG_H__
#define __MIDDLEEND_PASS_MEM2REG_H__

#include <interfaces/middleend/pass.h>
#include <middleend/module/ir_module.h>
#include <middleend/module/ir_function.h>
#include <middleend/module/ir_block.h>
#include <middleend/module/ir_instruction.h>
#include <middleend/pass/analysis/cfg.h>
#include <middleend/pass/analysis/dominfo.h>
#include <map>
#include <set>
#include <stack>
#include <unordered_map>
#include <vector>

namespace ME
{
    /*
     * Mem2Reg Pass - SSA 形式转换
     *
     * 将 alloca/load/store 指令转换为 SSA 形式（使用寄存器和 phi 指令）
     *
     * 算法流程：
     * 1. 识别可提升的 alloca 指令（不能是数组，指针未逃逸）
     * 2. 处理简单情况：
     *    - alloca 指针没有被使用
     *    - 所有 def 和 use 在同一基本块中
     * 3. 完整 SSA 转换：
     *    - 在支配前沿插入 phi 指令
     *    - 变量重命名（使用支配树遍历）
     * 4. 删除冗余的 alloca/load/store 指令
     */
    class Mem2RegPass : public ModulePass
    {
      public:
        Mem2RegPass()  = default;
        ~Mem2RegPass() = default;

        void runOnModule(Module& module) override;
        void runOnFunction(Function& function) override;

      private:
        // 当前函数的分析信息
        Analysis::CFG*     cfg;
        Analysis::DomInfo* domInfo;
        Function*          currentFunc;
        std::unordered_map<Instruction*, size_t> instBlockId;  // instruction -> block id map

        // alloca 信息
        struct AllocaInfo
        {
            AllocaInst*             inst;
            std::vector<StoreInst*> stores;     // 所有写入该 alloca 的 store 指令
            std::vector<LoadInst*>  loads;      // 所有从该 alloca 读取的 load 指令
            std::set<size_t>        defBlocks;  // 定义（store）所在的基本块
            std::set<size_t>        useBlocks;  // 使用（load）所在的基本块
            bool                    isPromotable;
        };

        std::map<Operand*, AllocaInfo> allocaInfoMap;

        // phi 节点插入相关
        std::map<Operand*, std::map<size_t, PhiInst*>> insertedPhis;  // alloca -> blockId -> phi

        // 变量重命名相关
        std::map<Operand*, std::stack<Operand*>> valueStack;  // alloca -> 当前值栈

        // 主要步骤
        void processFunction(Function& function);
        void buildInstBlockMap();

        // 收集 alloca 信息
        void collectAllocaInfo();

        // 处理简单情况
        void handleSimpleCases();
        bool handleSingleBlock(AllocaInfo& info);

        // 完整 SSA 转换
        void promoteAllocas();
        void insertPhiNodes(Operand* allocaPtr, AllocaInfo& info);
        void renameVariables();
        void renameInBlock(size_t blockId,
                           std::set<size_t>& visited,
                           std::unordered_map<Operand*, Operand*>& replacements);

        // 辅助函数
        size_t getBlockId(Instruction* inst);
        void   removeInstruction(Instruction* inst, Block* block);
        void   replaceOperand(Operand* oldOp, Operand* newOp, Instruction* inst);
        void   applyReplacements(Instruction* inst,
                                 const std::unordered_map<Operand*, Operand*>& replacements);
    };

}  // namespace ME

#endif  // __MIDDLEEND_PASS_MEM2REG_H__
