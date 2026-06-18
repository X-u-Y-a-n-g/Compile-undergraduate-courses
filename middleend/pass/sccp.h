// sccp.h
#ifndef __MIDDLEEND_PASS_SCCP_H__
#define __MIDDLEEND_PASS_SCCP_H__

#include <interfaces/middleend/pass.h>
#include <middleend/module/ir_module.h>
#include <middleend/module/ir_function.h>
#include <middleend/module/ir_block.h>
#include <middleend/module/ir_instruction.h>
#include <middleend/pass/analysis/cfg.h>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace ME
{
    /*
     * SCCP Pass - 稀疏条件常量传播 (Sparse Conditional Constant Propagation)
     *
     * 结合常量传播、条件可达性、控制流简化：
     * - 格值：UNDEFINED / CONSTANT / OVERDEFINED
     * - 控制流：仅在条件为常量时开启对应边
     * - 优化：替换常量、简化条件跳转
     */
    class SCCPPass : public ModulePass
    {
      public:
        SCCPPass()  = default;
        ~SCCPPass() = default;
        
        void runOnModule(Module& module) override;
        void runOnFunction(Function& function) override;

      private:
        //格状态
        enum class LatticeValue
        {
            UNDEFINED,   //⊤ (未知/未初始化)
            CONSTANT,    //具体常量值
            OVERDEFINED  //⊥ (非恒定/多值)
        };

        //格单元
        struct LatticeCell
        {
            LatticeValue state = LatticeValue::UNDEFINED;
            int32_t      intValue{0}; // 整数常量值（当state=CONSTANT且为整数类型时有效）
            float        floatValue{0.0f}; // 浮点数常量值，同理
            DataType     dataType{DataType::I32};

            LatticeCell() = default; //默认状态：UNDEFINED
            explicit LatticeCell(int32_t v) : state(LatticeValue::CONSTANT), intValue(v), dataType(DataType::I32) {}
            explicit LatticeCell(float v) : state(LatticeValue::CONSTANT), floatValue(v), dataType(DataType::F32) {}
        };

        // 主流程
        bool runOnce(Function& function);  //单次SCCP迭代
        void initialize();
        void solve();
        bool applyOptimizations();

        // 工作列表
        void processSSAWorkList();  // 处理SSA工作列表，处理数据依赖
        void processFlowWorkList(); // 处理控制流工作列表，处理控制依赖

        // 指令求值
        void visitInstruction(Instruction* inst);
        void visitPHI(PhiInst* phi);
        void visitBinaryOp(Instruction* inst);
        void visitCompare(Instruction* inst);
        void visitCall(CallInst* call);
        void visitCast(Instruction* inst);

        // 格值操作
        LatticeCell getLatticeCell(Operand* operand);
        void        markConstant(Operand* operand, const LatticeCell& cell);
        void        markOverdefined(Operand* operand);
        bool        updateLatticeCell(Operand* operand, const LatticeCell& newCell);

        // 控制流
        void markBlockExecutable(size_t blockId);
        void markEdgeExecutable(size_t from, size_t to);
        bool isBlockExecutable(size_t blockId) const;
        bool isEdgeExecutable(size_t from, size_t to) const;

        // 常量求值
        LatticeCell evaluateBinaryOp(Operator op, const LatticeCell& lhs, const LatticeCell& rhs);
        LatticeCell evaluateCompare(Instruction* inst, const LatticeCell& lhs, const LatticeCell& rhs);

        // 优化应用
        bool replaceConstants();
        bool simplifyControlFlow();

        // 辅助函数
        Operand*            createConstantOperand(const LatticeCell& cell);
        size_t              getBlockId(Instruction* inst);
        Instruction*        getTerminator(Block* block);
        std::vector<size_t> getSuccessors(Instruction* inst);

      private:
        Analysis::CFG* cfg{nullptr};
        Function*      currentFunc{nullptr};

        std::unordered_map<Operand*, LatticeCell> valueState;
        std::unordered_set<size_t>                executableBlocks;
        std::set<std::pair<size_t, size_t>>       executableEdges;

        std::deque<Operand*> ssaWorkList;
        std::deque<size_t>   flowWorkList;

        std::unordered_map<Instruction*, size_t> instBlockMap;
        std::unordered_map<Operand*, Instruction*> defMap;
    };

}  // namespace ME

#endif  // __MIDDLEEND_PASS_SCCP_H__

