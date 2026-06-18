// adce.cpp
#include <middleend/pass/adce.h>
#include <middleend/pass/analysis/analysis_manager.h>
#include <middleend/module/ir_operand.h>
#include <algorithm>
#include <optional>

namespace ME
{
    void ADCEPass::runOnModule(Module& module)
    {
        for (auto* function : module.functions) runOnFunction(*function);
    }

    void ADCEPass::runOnFunction(Function& function)
    {
        bool changed = false;
        do
        {
            changed = runOnce(function);
            if (changed) Analysis::AM.invalidate(function);
        } while (aggressive && changed);
    }

    bool ADCEPass::runOnce(Function& function)
    {
        cfg         = Analysis::AM.get<Analysis::CFG>(function);
        currentFunc = &function;

        defMap.clear();
        instBlock.clear();
        liveInsts.clear();
        liveBlocks.clear();
        instWorklist.clear();
        blockWorklist.clear();
        escapedAllocas.clear();
        loadedAllocas.clear();

        buildDefUse(cfg);
        computeAllocaUseInfo();

        // 默认仅以入口块为起点，后续由真实的活跃指令决定存活的块集合。
        if (cfg->id2block.count(0)) markBlockLive(0);

        for (auto& [blockId, block] : cfg->id2block)
        {
            (void)blockId;
            for (auto* inst : block->insts)
            {
                if (isEssential(inst)) markInstructionLive(inst);
            }
        }

        processWorklists();

        // 如果极端情况下依然没有存活块，至少保留入口块，避免整函数被清空
        if (liveBlocks.empty() && cfg->id2block.count(0))
        {
            markBlockLive(0);
            if (auto* term = getTerminator(cfg->id2block[0])) markInstructionLive(term);
            processWorklists();
        }

        // 确保入口块至少有一个返回指令，防止完全空函数
        if (cfg->id2block.count(0))
        {
            Block* entry = cfg->id2block[0];
            if (!getTerminator(entry))
            {
                auto* ret = createDefaultRet();
                entry->insts.push_back(ret);
                markInstructionLive(ret);
                processWorklists();
            }
        }

        bool                                       modified = false;
        std::unordered_map<size_t, std::set<size_t>> livePreds;
        trimControlFlow(modified, livePreds);

        modified |= cleanPhiNodes(livePreds);
        modified |= removeDeadInstructions();
        if (aggressive) modified |= removeDeadBlocks(function);

        return modified;
    }

    void ADCEPass::buildDefUse(Analysis::CFG* cfg)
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

    Operand* ADCEPass::getDefinedOperand(Instruction* inst)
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
            case Operator::FDIV: return static_cast<ArithmeticInst*>(inst)->res;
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

    void ADCEPass::collectOperands(Instruction* inst, std::vector<Operand*>& uses)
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
                for (auto& [label, value] : phi->incomingVals) uses.push_back(value);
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
                uses.push_back(static_cast<SI2FPInst*>(inst)->src);
                break;
            }
            case Operator::FPTOSI:
            {
                uses.push_back(static_cast<FP2SIInst*>(inst)->src);
                break;
            }
            case Operator::ZEXT:
            {
                uses.push_back(static_cast<ZextInst*>(inst)->src);
                break;
            }
            default:
                break;
        }
    }

    Instruction* ADCEPass::getTerminator(Block* block)
    {
        for (auto it = block->insts.rbegin(); it != block->insts.rend(); ++it)
        {
            if ((*it)->isTerminator()) return *it;
        }
        return nullptr;
    }

    std::vector<size_t> ADCEPass::getSuccessors(Instruction* inst)
    {
        std::vector<size_t> succs;
        if (!inst) return succs;

        if (inst->opcode == Operator::BR_COND)
        {
            auto* br = static_cast<BrCondInst*>(inst);
            if (br->trueTar && br->trueTar->getType() == OperandType::LABEL)
                succs.push_back(static_cast<LabelOperand*>(br->trueTar)->lnum);
            if (br->falseTar && br->falseTar->getType() == OperandType::LABEL)
                succs.push_back(static_cast<LabelOperand*>(br->falseTar)->lnum);
        }
        else if (inst->opcode == Operator::BR_UNCOND)
        {
            auto* br = static_cast<BrUncondInst*>(inst);
            if (br->target && br->target->getType() == OperandType::LABEL)
                succs.push_back(static_cast<LabelOperand*>(br->target)->lnum);
        }
        return succs;
    }

    Instruction* ADCEPass::createDefaultRet()
    {
        DataType retType = currentFunc->funcDef->retType;
        if (retType == DataType::VOID) return new RetInst(DataType::VOID, nullptr);

        Operand* zero = (retType == DataType::F32) ? static_cast<Operand*>(getImmeF32Operand(0.0f))
                                                   : static_cast<Operand*>(getImmeI32Operand(0));
        return new RetInst(retType, zero);
    }

    Operand* ADCEPass::findBaseAlloca(Operand* op) const
    {
        Operand* cur = op;
        std::unordered_set<Operand*> visited;
        while (cur && cur->getType() == OperandType::REG)
        {
            if (!visited.insert(cur).second) break;
            auto it = defMap.find(cur);
            if (it == defMap.end()) break;

            Instruction* def = it->second;
            switch (def->opcode)
            {
                case Operator::ALLOCA: return static_cast<AllocaInst*>(def)->res;
                case Operator::GETELEMENTPTR:
                    cur = static_cast<GEPInst*>(def)->basePtr;
                    continue;
                default: return nullptr;
            }
        }
        return nullptr;
    }

    void ADCEPass::computeAllocaUseInfo()
    {
        for (auto& [blockId, block] : cfg->id2block)
        {
            (void)blockId;
            for (auto* inst : block->insts)
            {
                switch (inst->opcode)
                {
                    case Operator::LOAD:
                    {
                        auto* load = static_cast<LoadInst*>(inst);
                        if (auto* base = findBaseAlloca(load->ptr)) loadedAllocas.insert(base);
                        break;
                    }
                    case Operator::CALL:
                    {
                        auto* call = static_cast<CallInst*>(inst);
                        for (auto& arg : call->args)
                        {
                            if (auto* base = findBaseAlloca(arg.second)) escapedAllocas.insert(base);
                        }
                        break;
                    }
                    case Operator::STORE:
                    {
                        auto* store = static_cast<StoreInst*>(inst);
                        if (auto* base = findBaseAlloca(store->val)) escapedAllocas.insert(base);
                        break;
                    }
                    case Operator::RET:
                    {
                        auto* ret = static_cast<RetInst*>(inst);
                        if (ret->res)
                        {
                            if (auto* base = findBaseAlloca(ret->res)) escapedAllocas.insert(base);
                        }
                        break;
                    }
                    case Operator::PHI:
                    {
                        auto* phi = static_cast<PhiInst*>(inst);
                        for (auto& [label, value] : phi->incomingVals)
                        {
                            (void)label;
                            if (auto* base = findBaseAlloca(value)) escapedAllocas.insert(base);
                        }
                        break;
                    }
                    default: break;
                }
            }
        }
    }

    bool ADCEPass::isEssential(Instruction* inst) const
    {
        switch (inst->opcode)
        {
            case Operator::STORE:
            {
                auto* store = static_cast<StoreInst*>(inst);
                Operand* base = findBaseAlloca(store->ptr);
                if (!base) return true;  // unknown memory or global
                if (escapedAllocas.count(base)) return true;  // address may escape
                if (loadedAllocas.count(base)) return true;   // later loads rely on it
                return false;                                 // purely local, never read
            }
            case Operator::CALL:
            case Operator::RET: return true;
            default: break;
        }
        return false;
    }

    void ADCEPass::markInstructionLive(Instruction* inst)
    {
        if (!liveInsts.insert(inst).second) return;

        auto it = instBlock.find(inst);
        if (it != instBlock.end()) markBlockLive(it->second);

        instWorklist.push_back(inst);
    }

    void ADCEPass::markBlockLive(size_t blockId)
    {
        if (!liveBlocks.insert(blockId).second) return;
        blockWorklist.push_back(blockId);
    }

    void ADCEPass::processWorklists()
    {
        while (!instWorklist.empty() || !blockWorklist.empty())
        {
            while (!instWorklist.empty())
            {
                Instruction* inst = instWorklist.front();
                instWorklist.pop_front();

                std::vector<Operand*> uses;
                collectOperands(inst, uses);
                for (auto* op : uses)
                {
                    if (!op || op->getType() != OperandType::REG) continue;
                    auto it = defMap.find(op);
                    if (it != defMap.end()) markInstructionLive(it->second);
                }
            }

            while (!blockWorklist.empty())
            {
                size_t blockId = blockWorklist.front();
                blockWorklist.pop_front();

                auto itBlock = cfg->id2block.find(blockId);
                if (itBlock == cfg->id2block.end()) continue;

                Block*        block = itBlock->second;
                Instruction*  term  = getTerminator(block);
                if (term) markInstructionLive(term);

                // 为了保留通向活跃指令的控制流，向前标记所有前驱基本块为存活。
                if (blockId < cfg->invG_id.size())
                {
                    for (size_t predId : cfg->invG_id[blockId]) markBlockLive(predId);
                }
            }
        }
    }

    void ADCEPass::trimControlFlow(bool& modified,
                                   std::unordered_map<size_t, std::set<size_t>>& livePreds)
    {
        auto replaceInst = [&](Block* block, Instruction* oldInst, Instruction* newInst) {
            for (auto it = block->insts.begin(); it != block->insts.end(); ++it)
            {
                if (*it == oldInst)
                {
                    *it = newInst;
                    break;
                }
            }
            liveInsts.erase(oldInst);
            instBlock.erase(oldInst);
            delete oldInst;
            liveInsts.insert(newInst);
            instBlock[newInst] = block->blockId;
        };

        auto findLiveSucc = [&](size_t start) -> std::optional<size_t> {
            std::deque<size_t> q;
            std::unordered_set<size_t> vis;
            if (start < cfg->G_id.size())
            {
                for (auto succ : cfg->G_id[start]) q.push_back(succ);
            }
            while (!q.empty())
            {
                size_t cur = q.front();
                q.pop_front();
                if (!vis.insert(cur).second) continue;
                if (liveBlocks.count(cur)) return cur;
                if (cur < cfg->G_id.size())
                {
                    for (auto nxt : cfg->G_id[cur]) q.push_back(nxt);
                }
            }
            return std::nullopt;
        };

        for (auto blockId : liveBlocks)
        {
            if (cfg->id2block.find(blockId) == cfg->id2block.end()) continue;
            Block*       block = cfg->id2block[blockId];
            Instruction* term  = getTerminator(block);

            auto succs = getSuccessors(term);
            std::vector<size_t> kept;
            for (auto succ : succs)
            {
                if (liveBlocks.count(succ))
                {
                    kept.push_back(succ);
                    livePreds[succ].insert(blockId);
                }
            }

            if (!aggressive || !term) continue;

            if (term->opcode == Operator::BR_COND)
            {
                if (kept.size() == 1)
                {
                    auto* newBr = new BrUncondInst(getLabelOperand(kept[0]));
                    replaceInst(block, term, newBr);
                    modified = true;
                }
                else if (kept.empty())
                {
                    if (auto tgt = findLiveSucc(blockId))
                    {
                        auto* newBr = new BrUncondInst(getLabelOperand(*tgt));
                        replaceInst(block, term, newBr);
                    }
                    else
                    {
                        auto* newRet = createDefaultRet();
                        replaceInst(block, term, newRet);
                    }
                    modified = true;
                }
            }
            else if (term->opcode == Operator::BR_UNCOND)
            {
                if (kept.empty())
                {
                    if (auto tgt = findLiveSucc(blockId))
                    {
                        auto* newBr = new BrUncondInst(getLabelOperand(*tgt));
                        replaceInst(block, term, newBr);
                    }
                    else
                    {
                        auto* newRet = createDefaultRet();
                        replaceInst(block, term, newRet);
                    }
                    modified = true;
                }
                else if (succs.empty() || kept[0] != succs[0])
                {
                    auto* newBr = new BrUncondInst(getLabelOperand(kept[0]));
                    replaceInst(block, term, newBr);
                    modified = true;
                }
            }
        }
    }

    bool ADCEPass::cleanPhiNodes(const std::unordered_map<size_t, std::set<size_t>>& livePreds)
    {
        bool modified = false;

        for (auto& [blockId, block] : currentFunc->blocks)
        {
            if (!liveBlocks.count(blockId)) continue;

            auto predIt     = livePreds.find(blockId);
            auto* validPred = (predIt == livePreds.end()) ? nullptr : &predIt->second;

            std::deque<Instruction*> newInsts;
            for (auto* inst : block->insts)
            {
                if (inst->opcode != Operator::PHI)
                {
                    newInsts.push_back(inst);
                    continue;
                }

                auto* phi = static_cast<PhiInst*>(inst);
                for (auto it = phi->incomingVals.begin(); it != phi->incomingVals.end();)
                {
                    LabelOperand* label = dynamic_cast<LabelOperand*>(it->first);
                    size_t        pred  = label ? label->lnum : static_cast<size_t>(-1);

                    bool keep = validPred && validPred->count(pred) && liveBlocks.count(pred);
                    if (!keep)
                    {
                        it = phi->incomingVals.erase(it);
                        modified = true;
                    }
                    else
                    {
                        ++it;
                    }
                }

                if (phi->incomingVals.empty())
                {
                    if (!liveInsts.count(phi))
                    {
                        liveInsts.erase(phi);
                        delete phi;
                        modified = true;
                    }
                    else
                    {
                        newInsts.push_back(phi);
                    }
                    continue;
                }

                newInsts.push_back(phi);
            }

            block->insts = std::move(newInsts);
        }

        return modified;
    }

    bool ADCEPass::removeDeadInstructions()
    {
        bool modified = false;

        for (auto& [blockId, block] : currentFunc->blocks)
        {
            if (aggressive && !liveBlocks.count(blockId)) continue;

            std::deque<Instruction*> newInsts;
            for (auto* inst : block->insts)
            {
                bool keep = liveInsts.count(inst) || inst->isTerminator();
                if (!keep)
                {
                    delete inst;
                    modified = true;
                }
                else
                {
                    newInsts.push_back(inst);
                }
            }
            block->insts = std::move(newInsts);
        }

        return modified;
    }

    bool ADCEPass::removeDeadBlocks(Function& function)
    {
        bool modified = false;

        for (auto it = function.blocks.begin(); it != function.blocks.end();)
        {
            if (!liveBlocks.count(it->first))
            {
                delete it->second;
                it        = function.blocks.erase(it);
                modified  = true;
            }
            else
            {
                ++it;
            }
        }

        return modified;
    }
}  // namespace ME
