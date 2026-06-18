#include <backend/targets/riscv64/rv64_target.h>
#include <backend/target/registry.h>

#include <backend/targets/riscv64/isel/rv64_dag_isel.h>
#include <backend/targets/riscv64/passes/lowering/frame_lowering.h>
#include <backend/targets/riscv64/passes/lowering/stack_lowering.h>
#include <backend/targets/riscv64/passes/lowering/phi_elimination.h>
#include <backend/targets/riscv64/rv64_codegen.h>

#include <backend/common/cfg_builder.h>
#include <backend/ra/linear_scan.h>
#include <backend/targets/riscv64/rv64_reg_info.h>
#include <backend/targets/riscv64/rv64_instr_adapter.h>
#include <backend/targets/riscv64/isel/rv64_ir_isel.h>
#include <backend/dag/dag_builder.h>
#include <backend/targets/riscv64/dag/rv64_dag_legalize.h>
#include <backend/mir/m_defs.h>

#include <debug.h>

#include <map>
#include <vector>
#include <cstring>
#include <iterator>
namespace BE
{
    namespace RA
    {
        void setTargetInstrAdapter(const BE::Targeting::TargetInstrAdapter* adapter);
    }
}  // namespace BE

namespace BE::Targeting::RV64
{
    namespace
    {
        struct AutoRegister
        {
            AutoRegister()
            {
                BE::Targeting::TargetRegistry::registerTargetFactory("riscv64", []() { return new Target(); });
                BE::Targeting::TargetRegistry::registerTargetFactory("riscv", []() { return new Target(); });
                BE::Targeting::TargetRegistry::registerTargetFactory("rv64", []() { return new Target(); });
            }
        } s_auto_register;
    }  // namespace

    namespace
    {
        static bool immFits12(int v) { return v >= -2048 && v <= 2047; }

        static std::vector<BE::MInstruction*> lowerMove(BE::MoveInst* mv)
        {
            using BE::F32Operand;
            using BE::I32Operand;
            using BE::MInstruction;
            using BE::RegOperand;
            using BE::Register;
            using BE::getVReg;
            using BE::RV64::Operator;

            std::vector<MInstruction*> repl;
            if (!mv) return repl;

            auto* dstOp = dynamic_cast<RegOperand*>(mv->dest);
            if (!dstOp) return repl;

            Register dst = dstOp->reg;

            auto emitRegMove = [&](const Register& src) {
                if (dst.dt == BE::F32 || dst.dt == BE::F64)
                {
                    Operator op = (dst.dt == BE::F32) ? Operator::FMV_S : Operator::FMV_D;
                    repl.push_back(createR2Inst(op, dst, src));
                }
                else
                {
                    Operator op = (dst.dt == BE::I32) ? Operator::ADDIW : Operator::ADDI;
                    repl.push_back(createIInst(op, dst, src, 0));
                }
            };

            if (auto* srcReg = dynamic_cast<RegOperand*>(mv->src))
            {
                emitRegMove(srcReg->reg);
                return repl;
            }

            if (auto* imm = dynamic_cast<I32Operand*>(mv->src))
            {
                int val = imm->val;
                if (dst.dt == BE::F32 || dst.dt == BE::F64)
                {
                    uint32_t bits = static_cast<uint32_t>(val);
                    Register tmp  = getVReg(BE::I32);
                    repl.push_back(createUInst(Operator::LI, tmp, static_cast<int>(bits)));
                    repl.push_back(createR2Inst(Operator::FMV_W_X, dst, tmp));
                    return repl;
                }

                Operator addOp = (dst.dt == BE::I32) ? Operator::ADDIW : Operator::ADDI;
                if (immFits12(val))
                    repl.push_back(createIInst(addOp, dst, BE::RV64::PR::x0, val));
                else
                    repl.push_back(createUInst(Operator::LI, dst, val));
                return repl;
            }

            if (auto* fimm = dynamic_cast<F32Operand*>(mv->src))
            {
                uint32_t bits = 0;
                std::memcpy(&bits, &fimm->val, sizeof(bits));
                Register tmp = getVReg(BE::I32);
                repl.push_back(createUInst(Operator::LI, tmp, static_cast<int>(bits)));
                repl.push_back(createR2Inst(Operator::FMV_W_X, dst, tmp));
                return repl;
            }

            return repl;
        }

        static void lowerPseudoMoves(BE::Module& m)
        {
            for (auto* func : m.functions)
            {
                if (!func) continue;
                for (auto& [bid, block] : func->blocks)
                {
                    auto& insts = block->insts;
                    for (auto it = insts.begin(); it != insts.end();)
                    {
                        auto* mv = dynamic_cast<BE::MoveInst*>(*it);
                        if (!mv)
                        {
                            ++it;
                            continue;
                        }

                        auto replacements = lowerMove(mv);
                        if (replacements.empty())
                        {
                            ++it;
                            continue;
                        }

                        it = insts.erase(it);
                        auto insertPos = insts.insert(it, replacements.begin(), replacements.end());
                        std::advance(insertPos, static_cast<long>(replacements.size()));
                        it = insertPos;

                        BE::MInstruction::delInst(mv);
                    }
                }
            }
        }

        static void runPreRAPasses(BE::Module& m, const BE::Targeting::TargetInstrAdapter* adapter)
        {
            BE::RV64::Passes::Lowering::FrameLoweringPass frameLowering;
            frameLowering.runOnModule(m);

            // 对实现了 mem2reg 优化的同学，还需完成 Phi Elimination
            BE::RV64::Passes::Lowering::PhiEliminationPass phiElim;
            phiElim.runOnModule(m, adapter);

            // TODO("如有需要，需在寄存器分配前完成其它伪指令的消解，如移动指令的消解");
            lowerPseudoMoves(m);
        }
        static void runRAPipeline(BE::Module& m, const BE::Targeting::RV64::RegInfo& regInfo)
        {
            // TODO("使用你实现的寄存器分配器进行寄存器分配");
            BE::RA::LinearScanRA ls;
            ls.allocate(m, regInfo);
        }
        static void runPostRAPasses(BE::Module& m)
        {
            BE::RV64::Passes::Lowering::StackLoweringPass stackLowering;
            stackLowering.runOnModule(m);
        }
    }  // namespace

    void Target::runPipeline(ME::Module* ir, BE::Module* backend, std::ostream* out)
    {
        static BE::Targeting::RV64::InstrAdapter s_adapter;
        static BE::Targeting::RV64::RegInfo      s_regInfo;
        BE::Targeting::setTargetInstrAdapter(&s_adapter);

        // TODO("选择一种 Instruction Selector 实现，并完成指令选择");
        // BE::RV64::DAGIsel isel(ir, backend, this);
        BE::RV64::IRIsel isel(ir, backend, this);
        isel.run();

        runPreRAPasses(*backend, &s_adapter);
        runRAPipeline(*backend, s_regInfo);
        runPostRAPasses(*backend);

        BE::RV64::CodeGen codegen(backend, *out);
        codegen.generateAssembly();
    }
}  // namespace BE::Targeting::RV64
