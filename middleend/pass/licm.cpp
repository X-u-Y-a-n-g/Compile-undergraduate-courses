#include <middleend/pass/licm.h>
#include <middleend/pass/analysis/analysis_manager.h>
#include <middleend/module/ir_operand.h>
#include <algorithm>
#include <deque>
#include <functional>
#include <limits>
#include <unordered_set>

namespace ME
{
    void LICMPass::runOnModule(Module& module)
    {
        for (auto* function : module.functions) runOnFunction(*function);
    }

    void LICMPass::runOnFunction(Function& function)
    {
        currentFunc = &function;
        cfg         = Analysis::AM.get<Analysis::CFG>(function);
        domInfo     = Analysis::AM.get<Analysis::DomInfo>(function);
        loopInfo    = Analysis::AM.get<Analysis::LoopInfo>(function);

        defMap.clear();
        instBlock.clear();
        collectDefInfo();

        bool modified = false;
        for (const auto& loop : loopInfo->loops)
        {
            if (loop.preheader == std::numeric_limits<size_t>::max()) continue;
            if (!cfg->id2block.count(loop.preheader) || !cfg->id2block.count(loop.header)) continue;

            std::set<Instruction*> invariants;
            bool                   changed = false;
            do
            {
                changed = false;
                for (auto blockId : loop.blocks)
                {
                    auto itBlock = cfg->id2block.find(blockId);
                    if (itBlock == cfg->id2block.end()) continue;

                    for (auto* inst : itBlock->second->insts)
                    {
                        if (invariants.count(inst)) continue;
                        if (!isInvariant(inst, loop, invariants)) continue;
                        invariants.insert(inst);
                        changed = true;
                    }
                }
            } while (changed);

            if (invariants.empty()) continue;
            hoistInvariants(loop, invariants);
            modified = true;
        }

        if (modified) Analysis::AM.invalidate(function);
    }

    void LICMPass::collectDefInfo()
    {
        for (auto& [blockId, block] : cfg->id2block)
        {
            for (auto* inst : block->insts)
            {
                instBlock[inst] = blockId;
                if (auto* def = getDefinedOperand(inst)) defMap[def] = inst;
            }
        }
    }

    // 获取指令定义的左值
    Operand* LICMPass::getDefinedOperand(Instruction* inst)
    {
        switch (inst->opcode)
        {
            case Operator::LOAD: return static_cast<LoadInst*>(inst)->res;
            case Operator::ALLOCA: return static_cast<AllocaInst*>(inst)->res;
            case Operator::ADD:
            case Operator::SUB:
            case Operator::MUL:
            case Operator::DIV:
            case Operator::MOD:
            case Operator::FADD:
            case Operator::FSUB:
            case Operator::FMUL:
            case Operator::FDIV:
            case Operator::BITXOR:
            case Operator::BITAND:
            case Operator::SHL:
            case Operator::ASHR:
            case Operator::LSHR: return static_cast<ArithmeticInst*>(inst)->res;
            case Operator::ICMP: return static_cast<IcmpInst*>(inst)->res;
            case Operator::FCMP: return static_cast<FcmpInst*>(inst)->res;
            case Operator::CALL: return static_cast<CallInst*>(inst)->res;
            case Operator::GETELEMENTPTR: return static_cast<GEPInst*>(inst)->res;
            case Operator::SITOFP: return static_cast<SI2FPInst*>(inst)->dest;
            case Operator::FPTOSI: return static_cast<FP2SIInst*>(inst)->dest;
            case Operator::ZEXT: return static_cast<ZextInst*>(inst)->dest;
            case Operator::PHI: return static_cast<PhiInst*>(inst)->res;
            default: break;
        }
        return nullptr;
    }

    // 收集指令使用的右值
    void LICMPass::collectOperands(Instruction* inst, std::vector<Operand*>& uses) const
    {
        switch (inst->opcode)
        {
            case Operator::LOAD:
            {
                auto* load = static_cast<LoadInst*>(inst);
                uses.push_back(load->ptr);
                break;
            }
            case Operator::STORE:
            {
                auto* store = static_cast<StoreInst*>(inst);
                uses.push_back(store->ptr);
                uses.push_back(store->val);
                break;
            }
            case Operator::ADD:
            case Operator::SUB:
            case Operator::MUL:
            case Operator::DIV:
            case Operator::MOD:
            case Operator::FADD:
            case Operator::FSUB:
            case Operator::FMUL:
            case Operator::FDIV:
            case Operator::BITXOR:
            case Operator::BITAND:
            case Operator::SHL:
            case Operator::ASHR:
            case Operator::LSHR:
            {
                auto* arith = static_cast<ArithmeticInst*>(inst);
                uses.push_back(arith->lhs);
                uses.push_back(arith->rhs);
                break;
            }
            case Operator::ICMP:
            {
                auto* icmp = static_cast<IcmpInst*>(inst);
                uses.push_back(icmp->lhs);
                uses.push_back(icmp->rhs);
                break;
            }
            case Operator::FCMP:
            {
                auto* fcmp = static_cast<FcmpInst*>(inst);
                uses.push_back(fcmp->lhs);
                uses.push_back(fcmp->rhs);
                break;
            }
            case Operator::BR_COND:
            {
                auto* br = static_cast<BrCondInst*>(inst);
                uses.push_back(br->cond);
                break;
            }
            case Operator::CALL:
            {
                auto* call = static_cast<CallInst*>(inst);
                for (auto& arg : call->args) uses.push_back(arg.second);
                break;
            }
            case Operator::RET:
            {
                auto* ret = static_cast<RetInst*>(inst);
                if (ret->res) uses.push_back(ret->res);
                break;
            }
            case Operator::PHI:
            {
                auto* phi = static_cast<PhiInst*>(inst);
                for (auto& [label, value] : phi->incomingVals)
                {
                    (void)label;
                    uses.push_back(value);
                }
                break;
            }
            case Operator::GETELEMENTPTR:
            {
                auto* gep = static_cast<GEPInst*>(inst);
                uses.push_back(gep->basePtr);
                for (auto* idx : gep->idxs) uses.push_back(idx);
                break;
            }
            case Operator::SITOFP:
            {
                auto* instPtr = static_cast<SI2FPInst*>(inst);
                uses.push_back(instPtr->src);
                break;
            }
            case Operator::FPTOSI:
            {
                auto* instPtr = static_cast<FP2SIInst*>(inst);
                uses.push_back(instPtr->src);
                break;
            }
            case Operator::ZEXT:
            {
                auto* instPtr = static_cast<ZextInst*>(inst);
                uses.push_back(instPtr->src);
                break;
            }
            default:
                break;
        }
    }

    // 检查基本块dom是否支配基本块node
    bool LICMPass::dominates(size_t dom, size_t node) const
    {
        const auto& imm = domInfo->getImmDom();
        if (dom == node) return true;
        if (dom >= imm.size() || node >= imm.size()) return false;

        std::unordered_set<size_t> visited;
        size_t                     cur = node;
        while (cur < imm.size())
        {
            size_t idom = imm[cur];
            if (idom == cur) break;
            if (visited.count(cur)) break;
            visited.insert(cur);
            if (idom == dom) return true;
            cur = idom;
        }
        return false;
    }

    // 判断操作数是否在循环外可用
    bool LICMPass::operandAvailableOutsideLoop(Operand* op,
                                               const std::set<size_t>& loopBlocks,
                                               const std::set<Instruction*>& invariants)
    {
        if (!op) return true;

        if (op->getType() != OperandType::REG) return true;

        auto it = defMap.find(op);
        if (it == defMap.end()) return true;

        Instruction* defInst = it->second;
        auto         blkIt   = instBlock.find(defInst);
        if (blkIt == instBlock.end()) return true;

        if (!loopBlocks.count(blkIt->second)) return true;
        return invariants.count(defInst) != 0;
    }

    // 判断指令是否是循环不变指令
    bool LICMPass::isInvariant(Instruction* inst,
                               const Analysis::Loop& loop,
                               const std::set<Instruction*>& invariants)
    {
        auto blkIt = instBlock.find(inst);
        if (blkIt == instBlock.end()) return false;
        size_t blockId = blkIt->second;
        if (!loop.blocks.count(blockId)) return false;

        if (!blockDominatesLatches(blockId, loop)) return false;

        switch (inst->opcode)
        {
            case Operator::ADD:
            case Operator::SUB:
            case Operator::MUL:
            case Operator::DIV:
            case Operator::MOD:
            case Operator::FADD:
            case Operator::FSUB:
            case Operator::FMUL:
            case Operator::FDIV:
            case Operator::BITXOR:
            case Operator::BITAND:
            case Operator::SHL:
            case Operator::ASHR:
            case Operator::LSHR:
            case Operator::ICMP:
            case Operator::FCMP:
            case Operator::SITOFP:
            case Operator::FPTOSI:
            case Operator::ZEXT:
            case Operator::GETELEMENTPTR: break;
            default: return false;
        }

        std::vector<Operand*> uses;
        collectOperands(inst, uses);

        // 检查所有操作数是否在循环外可用
        for (auto* op : uses)
        {
            if (!operandAvailableOutsideLoop(op, loop.blocks, invariants)) return false;
        }
        return true;
    }

    // 检查基本块是否支配所有latch节点
    bool LICMPass::blockDominatesLatches(size_t blockId, const Analysis::Loop& loop) const
    {
        for (auto latch : loop.latches)
        {
            if (!dominates(blockId, latch)) return false;
        }
        return true;
    }

    // 外提循环不变指令到循环的preheader
    void LICMPass::hoistInvariants(const Analysis::Loop& loop, const std::set<Instruction*>& invariants)
    {
        Block* preheader = cfg->id2block.at(loop.preheader);

        std::vector<size_t> blockOrder(loop.blocks.begin(), loop.blocks.end());
        std::sort(blockOrder.begin(), blockOrder.end());

        std::unordered_set<Instruction*> moved;
        std::vector<Instruction*>        order;

        std::function<void(Instruction*)> dfs = [&](Instruction* inst) {
            if (!invariants.count(inst) || moved.count(inst)) return;

            std::vector<Operand*> uses;
            collectOperands(inst, uses);
            for (auto* op : uses)
            {
                if (!op || op->getType() != OperandType::REG) continue;
                auto it = defMap.find(op);
                if (it == defMap.end()) continue;
                Instruction* defInst = it->second;
                if (invariants.count(defInst)) dfs(defInst);
            }

            moved.insert(inst);
            order.push_back(inst);
        };

        // 遍历循环内所有基本块，收集需要外提的指令
        for (auto blockId : blockOrder)
        {
            auto itBlock = cfg->id2block.find(blockId);
            if (itBlock == cfg->id2block.end()) continue;
            for (auto* inst : itBlock->second->insts)
            {
                if (invariants.count(inst)) dfs(inst);
            }
        }

        // 找到preheader中的终止指令（通常是跳转指令）
        Instruction* terminator = nullptr;
        for (auto* inst : preheader->insts)
        {
            if (inst->isTerminator())
            {
                terminator = inst;
                break;
            }
        }
        
        // 将指令移动到preheader中
        for (auto* inst : order)
        {
            Block* origBlock = getBlock(instBlock[inst]);
            if (origBlock) removeFromBlock(origBlock, inst);

            if (terminator)
            {
                auto pos = std::find(preheader->insts.begin(), preheader->insts.end(), terminator);
                preheader->insts.insert(pos, inst);
            }
            else
            {
                preheader->insts.push_back(inst);
            }

            instBlock[inst] = loop.preheader;
        }
    }

    Block* LICMPass::getBlock(size_t blockId) const
    {
        auto it = cfg->id2block.find(blockId);
        if (it != cfg->id2block.end()) return it->second;
        return nullptr;
    }

    void LICMPass::removeFromBlock(Block* block, Instruction* inst)
    {
        auto it = std::find(block->insts.begin(), block->insts.end(), inst);
        if (it != block->insts.end()) block->insts.erase(it);
    }
}  // namespace ME
