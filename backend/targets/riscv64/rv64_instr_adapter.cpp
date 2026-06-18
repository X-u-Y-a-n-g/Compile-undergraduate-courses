#include <backend/targets/riscv64/rv64_instr_adapter.h>
#include <backend/targets/riscv64/rv64_defs.h>
#include <algorithm>

namespace BE::Targeting::RV64
{
    using namespace BE::RV64;

    bool InstrAdapter::isCall(BE::MInstruction* inst) const { 
        // TODO("判断是否为调用指令"); }
        auto* ri = dynamic_cast<Instr*>(inst);
        return ri && ri->op == Operator::CALL;
    }

    bool InstrAdapter::isReturn(BE::MInstruction* inst) const { 
        // TODO("判断是否为返回指令"); }
        auto* ri = dynamic_cast<Instr*>(inst);
        if (!ri) return false;
        if (ri->op == Operator::RET) return true;
        return ri->op == Operator::JALR && ri->rd == PR::x0 && ri->rs1 == PR::ra && ri->imme == 0;
    }

    bool InstrAdapter::isUncondBranch(BE::MInstruction* inst) const { 
        // TODO("判断是否为无条件跳转指令"); }
        auto* ri = dynamic_cast<Instr*>(inst);
        if (!ri) return false;
        return ri->op == Operator::JAL && ri->rd == PR::x0;
    }

    bool InstrAdapter::isCondBranch(BE::MInstruction* inst) const { 
        // TODO("判断是否为条件跳转指令"); }
        auto* ri = dynamic_cast<Instr*>(inst);
        if (!ri) return false;
        return ri->op == Operator::BEQ || ri->op == Operator::BNE || ri->op == Operator::BLT || ri->op == Operator::BGE ||
               ri->op == Operator::BLTU || ri->op == Operator::BGEU;
    }

    int InstrAdapter::extractBranchTarget(BE::MInstruction* inst) const { 
        // TODO("从分支指令中提取目标基本块标签 ID"); }
        auto* ri = dynamic_cast<Instr*>(inst);
        if (!ri) return -1;
        if (ri->use_label)
        {
            if (ri->label.jmp_label >= 0) return ri->label.jmp_label;
            if (ri->label.lnum > 0) return static_cast<int>(ri->label.lnum);
        }
        return ri->imme;
    }

    void InstrAdapter::enumUses(BE::MInstruction* inst, std::vector<BE::Register>& out) const
    {
        // TODO("统计指令使用的寄存器，存入vector out中");
        out.clear();
        auto* ri = dynamic_cast<Instr*>(inst);
        if (!ri) return;
        if (ri->rs1.dt) out.push_back(ri->rs1);
        if (ri->rs2.dt) out.push_back(ri->rs2);
    }

    void InstrAdapter::enumDefs(BE::MInstruction* inst, std::vector<BE::Register>& out) const
    {
        // TODO("统计指令定义的寄存器，存入vector out中(可能为空集)");
        out.clear();
        auto* ri = dynamic_cast<Instr*>(inst);
        if (!ri) return;
        if (ri->rd.dt && ri->op != Operator::CALL && ri->op != Operator::JAL && ri->op != Operator::JALR &&
            ri->op != Operator::RET)
            out.push_back(ri->rd);
        if (ri->op == Operator::CALL)
        {
            if (ri->call_ireg_cnt > 0) out.push_back(PR::a0);
            if (ri->call_freg_cnt > 0) out.push_back(PR::fa0);
        }
        if (ri->op == Operator::JALR && ri->rd == PR::x0 && ri->rs1.dt) out.push_back(ri->rs1);  // implicit def: none
    }

    static void replaceReg(BE::Register& slot, const BE::Register& from, const BE::Register& to)
    {
        if (slot == from) slot = to;
    }

    void InstrAdapter::replaceUse(BE::MInstruction* inst, const BE::Register& from, const BE::Register& to) const
    {
        auto* ri = dynamic_cast<Instr*>(inst);
        if (!ri) return;
        replaceReg(ri->rs1, from, to);
        replaceReg(ri->rs2, from, to);
    }

    void InstrAdapter::replaceDef(BE::MInstruction* inst, const BE::Register& from, const BE::Register& to) const
    {
        auto* ri = dynamic_cast<Instr*>(inst);
        if (!ri) return;
        replaceReg(ri->rd, from, to);
    }

    void InstrAdapter::enumPhysRegs(BE::MInstruction* inst, std::vector<BE::Register>& out) const
    {
        // TODO("统计该指令中出现的“物理寄存器，存入vector out中");
        out.clear();
        auto* ri = dynamic_cast<Instr*>(inst);
        if (!ri) return;
        auto addIfPhys = [&](const BE::Register& r) {
            if (!r.isVreg) out.push_back(r);
        };
        addIfPhys(ri->rd);
        addIfPhys(ri->rs1);
        addIfPhys(ri->rs2);
    }

    void InstrAdapter::insertReloadBefore(
        BE::Block* block, std::deque<BE::MInstruction*>::iterator it, const BE::Register& physReg, int frameIndex) const
    {
        // TODO("实现 insertReloadBefore");
        auto* reload = new BE::FILoadInst(physReg, frameIndex);
        block->insts.insert(it, reload);
    }

    void InstrAdapter::insertSpillAfter(
        BE::Block* block, std::deque<BE::MInstruction*>::iterator it, const BE::Register& physReg, int frameIndex) const
    {
        // TODO("实现 insertSpillAfter");
        auto pos = it;
        ++pos;
        auto* spill = new BE::FIStoreInst(physReg, frameIndex);
        block->insts.insert(pos, spill);
    }
}  // namespace BE::Targeting::RV64
