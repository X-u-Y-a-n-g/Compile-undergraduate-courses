// cse.h - Common Subexpression Elimination Pass
#ifndef __MIDDLEEND_PASS_CSE_H__
#define __MIDDLEEND_PASS_CSE_H__

#include <interfaces/middleend/pass.h>
#include <middleend/module/ir_module.h>
#include <middleend/module/ir_function.h>
#include <middleend/module/ir_block.h>
#include <middleend/module/ir_instruction.h>
#include <middleend/pass/analysis/cfg.h>
#include <map>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace ME
{
    /**
     * Common Subexpression Elimination Pass
     * 
     * 对标量运算进行公共子表达式删除优化。
     * 
     * 支持的运算类型：
     * - 算术运算：ADD, SUB, MUL, DIV, MOD, FADD, FSUB, FMUL, FDIV
     * - 位运算：BITAND, BITXOR, SHL, ASHR, LSHR
     * - 比较运算：ICMP, FCMP
     * - 类型转换：ZEXT, FPTOSI, SITOFP
     * 
     * 算法：
     * 1. 对每个基本块进行局部CSE
     * 2. 使用表达式哈希表记录已计算的表达式
     * 3. 当遇到重复表达式时，用之前的结果替换
     */
    class CSEPass : public ModulePass
    {
      public:
        explicit CSEPass(bool aggressive = false) : aggressive(aggressive) {}
        ~CSEPass() = default;

        void runOnModule(Module& module) override;
        void runOnFunction(Function& function) override;

      private:
        bool runOnce(Function& function);
        bool runOnBlock(Block* block);

        // 判断指令是否可以进行CSE
        bool isCSECandidate(Instruction* inst) const;
        
        // 判断指令是否有副作用
        bool hasSideEffect(Instruction* inst) const;
        
        // 生成指令的表达式签名（用于判断两个表达式是否相同）
        std::string getExpressionSignature(Instruction* inst) const;
        
        // 获取指令定义的操作数（结果寄存器）
        Operand* getDefinedOperand(Instruction* inst) const;
        
        // 替换函数内所有对 oldOp 的使用为 newOp
        void replaceUses(Operand* oldOp, Operand* newOp);
        
        // 标记指令为待删除
        void markForDeletion(Instruction* inst);

      private:
        bool aggressive = true;
        
        Analysis::CFG* cfg;
        Function* currentFunc;
        
        // 表达式签名 -> 定义该表达式的操作数
        std::map<std::string, Operand*> exprMap;
        
        // 待删除的指令集合
        std::vector<Instruction*> toDelete;
    };

}  // namespace ME

#endif  // __MIDDLEEND_PASS_CSE_H__

