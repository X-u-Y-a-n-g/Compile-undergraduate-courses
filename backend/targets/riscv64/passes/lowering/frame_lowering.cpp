#include "backend/targets/riscv64/rv64_defs.h"
#include <backend/targets/riscv64/passes/lowering/frame_lowering.h>
#include <debug.h>

namespace BE::RV64::Passes::Lowering
{
    void FrameLoweringPass::runOnModule(BE::Module& module)
    {
        for (auto* func : module.functions) runOnFunction(func);
    }

    void FrameLoweringPass::runOnFunction(BE::Function* func) { 
        // TODO("实现 Frame Lowering"); }
        if (!func) return;
        // 先根据当前已知的局部对象/参数区域计算偏移和栈大小。
        int sz          = func->frameInfo.calculateOffsets();
        func->stackSize = sz;

        auto isStoreOp = [](BE::RV64::Operator op) {
            return op == BE::RV64::Operator::SW || op == BE::RV64::Operator::SD || op == BE::RV64::Operator::FSW ||
                   op == BE::RV64::Operator::FSD;
        };

        for (auto& [bid, block] : func->blocks)
        {
            for (auto it = block->insts.begin(); it != block->insts.end(); ++it)
            {
                auto* inst = dynamic_cast<BE::RV64::Instr*>(*it);
                if (!inst) continue;
                if (!inst->use_ops || !inst->fiop || inst->fiop->ot != BE::Operand::Type::FRAME_INDEX) continue;

                auto* fiOp   = static_cast<BE::FrameIndexOperand*>(inst->fiop);
                int   offset = func->frameInfo.getObjectOffset(fiOp->frameIndex);

                if (offset >= -2048 && offset <= 2047)
                {
                    inst->imme    = offset;
                    inst->use_ops = false;
                    inst->fiop    = nullptr;
                    continue;
                }

                // 立即数超范围：生成 tmp = offset + sp，使用 tmp 作为基址。
                BE::Register tmp = BE::getVReg(BE::I64);
                auto* li         = BE::RV64::createUInst(BE::RV64::Operator::LI, tmp, offset);
                auto* add        = BE::RV64::createRInst(BE::RV64::Operator::ADD, tmp, tmp, BE::RV64::PR::sp);
                it               = block->insts.insert(it, li);
                ++it;
                it = block->insts.insert(it, add);
                ++it;

                if (isStoreOp(inst->op))
                    inst->rs2 = tmp;
                else
                    inst->rs1 = tmp;

                inst->imme    = 0;
                inst->use_ops = false;
                inst->fiop    = nullptr;
            }
        }
    }

}  // namespace BE::RV64::Passes::Lowering
