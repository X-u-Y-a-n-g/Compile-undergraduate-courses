#include <backend/targets/riscv64/passes/lowering/phi_elimination.h>
#include <backend/mir/m_defs.h>
#include <debug.h>
#include <algorithm>
#include <set>
#include <utility>

namespace BE::RV64::Passes::Lowering
{
    using namespace BE;
    using namespace BE::RV64;

    void PhiEliminationPass::runOnModule(BE::Module& module, const BE::Targeting::TargetInstrAdapter* adapter)
    {
        if (module.functions.empty()) return;
        for (auto* func : module.functions) runOnFunction(func, adapter);
    }

    void PhiEliminationPass::runOnFunction(BE::Function* func, const BE::Targeting::TargetInstrAdapter* adapter)
    {
        if (!func || func->blocks.empty()) return;

        BE::MIR::CFGBuilder builder(adapter);
        BE::MIR::CFG*       cfg = builder.buildCFGForFunction(func);
        if (!cfg) return;

        struct MovePair
        {
            Register dest;
            Operand*  src;
        };

        auto resolveParallelCopies = [&](std::vector<MovePair> copies) -> std::vector<MInstruction*> {
            std::vector<MInstruction*> out;
            if (copies.empty()) return out;

            while (!copies.empty())
            {
                bool progressed = false;

                std::set<Register> pendingSrcRegs;
                for (auto& m : copies)
                {
                    auto* srcR = dynamic_cast<RegOperand*>(m.src);
                    if (srcR) pendingSrcRegs.insert(srcR->reg);
                }

                for (size_t i = 0; i < copies.size(); ++i)
                {
                    Operand* srcOp = copies[i].src;
                    auto*    srcR  = dynamic_cast<RegOperand*>(srcOp);
                    if (srcR && srcR->reg == copies[i].dest)
                    {
                        copies.erase(copies.begin() + static_cast<long>(i));
                        progressed = true;
                        break;
                    }
                    if (!srcR || pendingSrcRegs.find(copies[i].dest) == pendingSrcRegs.end())
                    {
                        out.push_back(createMove(new RegOperand(copies[i].dest), srcOp));
                        copies.erase(copies.begin() + static_cast<long>(i));
                        progressed = true;
                        break;
                    }
                }

                if (progressed) continue;

                Register breakReg = copies[0].dest;
                Register tmp      = getVReg(breakReg.dt);
                out.push_back(createMove(new RegOperand(tmp), new RegOperand(breakReg)));
                for (auto& m : copies)
                {
                    auto* srcR = dynamic_cast<RegOperand*>(m.src);
                    if (srcR && srcR->reg == breakReg) m.src = new RegOperand(tmp);
                }
            }

            return out;
        };

        using EdgeKey = std::pair<uint32_t, uint32_t>;  // (pred, succ)
        std::map<EdgeKey, std::vector<MovePair>> edgeMoves;

        std::vector<uint32_t> blockIds;
        blockIds.reserve(func->blocks.size());
        for (auto& [bid, _] : func->blocks) blockIds.push_back(bid);

        for (uint32_t bid : blockIds)
        {
            auto itBlock = func->blocks.find(bid);
            if (itBlock == func->blocks.end()) continue;
            BE::Block* block = itBlock->second;
            if (!block) continue;

            for (auto it = block->insts.begin(); it != block->insts.end();)
            {
                auto* phi = dynamic_cast<BE::PhiInst*>(*it);
                if (!phi)
                {
                    ++it;
                    continue;
                }

                for (auto& [predId, srcOp] : phi->incomingVals)
                {
                    if (!srcOp) continue;
                    edgeMoves[{predId, bid}].push_back(MovePair{phi->resReg, srcOp});
                }

                it = block->insts.erase(it);
                BE::MInstruction::delInst(phi);
            }
        }

        uint32_t nextId = 0;
        if (!func->blocks.empty()) nextId = func->blocks.rbegin()->first + 1;

        auto rewriteBranchTarget = [&](BE::Block* pred, uint32_t oldTarget, uint32_t newTarget) {
            if (!pred) return;
            for (auto* inst : pred->insts)
            {
                if (!inst) continue;
                if (!adapter->isCondBranch(inst) && !adapter->isUncondBranch(inst)) continue;
                int tar = adapter->extractBranchTarget(inst);
                if (tar < 0 || static_cast<uint32_t>(tar) != oldTarget) continue;

                auto* ri = dynamic_cast<BE::RV64::Instr*>(inst);
                if (!ri) continue;
                ri->label     = Label(static_cast<int>(newTarget));
                ri->use_label = true;
            }
        };

        for (auto& [edge, moves] : edgeMoves)
        {
            uint32_t predId = edge.first;
            uint32_t succId = edge.second;

            auto itPred = func->blocks.find(predId);
            auto itSucc = func->blocks.find(succId);
            if (itPred == func->blocks.end() || itSucc == func->blocks.end()) continue;
            BE::Block* pred = itPred->second;
            if (!pred) continue;

            auto loweredMoves = resolveParallelCopies(moves);
            if (loweredMoves.empty()) continue;

            size_t succCount = 0;
            if (predId < cfg->graph_id.size()) succCount = cfg->graph_id[predId].size();

            if (succCount <= 1)
            {
                auto insertPos = pred->insts.end();
                if (!pred->insts.empty())
                {
                    auto last = std::prev(pred->insts.end());
                    if (adapter->isReturn(*last) || adapter->isUncondBranch(*last) || adapter->isCondBranch(*last))
                        insertPos = last;
                }
                pred->insts.insert(insertPos, loweredMoves.begin(), loweredMoves.end());
                continue;
            }

            uint32_t moveBlockId = nextId++;
            auto*    moveBlock   = new BE::Block(moveBlockId);
            func->blocks[moveBlockId] = moveBlock;

            for (auto* mv : loweredMoves) moveBlock->insts.push_back(mv);
            moveBlock->insts.push_back(createJInst(Operator::JAL, PR::x0, Label(static_cast<int>(succId))));

            rewriteBranchTarget(pred, succId, moveBlockId);
        }

        delete cfg;
    }
}  // namespace BE::RV64::Passes::Lowering

