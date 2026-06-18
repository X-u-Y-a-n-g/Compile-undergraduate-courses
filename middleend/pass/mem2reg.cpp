// mem2reg.cpp
#include <middleend/pass/mem2reg.h>
#include <middleend/pass/analysis/analysis_manager.h>
#include <middleend/pass/analysis/cfg.h>
#include <middleend/pass/analysis/dominfo.h>
#include <middleend/module/ir_operand.h>
#include <algorithm>
#include <deque>
#include <queue>

namespace ME
{
    void Mem2RegPass::runOnModule(Module& module)
    {
        for (auto* function : module.functions)
        {
            runOnFunction(*function);
        }
    }

    void Mem2RegPass::runOnFunction(Function& function)
    {
        currentFunc = &function;
        processFunction(function);
    }

    void Mem2RegPass::processFunction(Function& function)
    {
        cfg     = Analysis::AM.get<Analysis::CFG>(function);
        domInfo = Analysis::AM.get<Analysis::DomInfo>(function);

        allocaInfoMap.clear();
        insertedPhis.clear();
        valueStack.clear();
        instBlockId.clear();

        buildInstBlockMap();
        collectAllocaInfo();
        if (allocaInfoMap.empty()) return;

        handleSimpleCases();
        if (allocaInfoMap.empty()) return;

        promoteAllocas();

        // mem2reg 会改变 CFG 结构，刷新分析缓存
        Analysis::AM.invalidate(function);
    }

    void Mem2RegPass::buildInstBlockMap()
    {
        for (auto& [blockId, block] : cfg->id2block)
        {
            for (auto* inst : block->insts)
            {
                instBlockId[inst] = blockId;
            }
        }
    }

    // 收集 alloca 信息

    void Mem2RegPass::collectAllocaInfo()
    {
        if (cfg->id2block.find(0) == cfg->id2block.end()) return;

        Block* entryBlock = cfg->id2block[0];

        for (auto* inst : entryBlock->insts)
        {
            if (inst->opcode != Operator::ALLOCA) continue;

            auto* allocaInst = static_cast<AllocaInst*>(inst);
            if (!allocaInst->dims.empty()) continue;  // 跳过数组/多维

            AllocaInfo info{};
            info.inst         = allocaInst;
            info.isPromotable = true;

            allocaInfoMap[allocaInst->res] = info;
        }

        if (allocaInfoMap.empty()) return;

        auto markEscape = [&](Operand* op) {
            auto it = allocaInfoMap.find(op);
            if (it != allocaInfoMap.end()) it->second.isPromotable = false;
        };

        for (auto& [blockId, block] : cfg->id2block)
        {
            for (auto* inst : block->insts)
            {
                switch (inst->opcode)
                {
                    case Operator::STORE:
                    {
                        auto* store = static_cast<StoreInst*>(inst);
                        auto  it    = allocaInfoMap.find(store->ptr);
                        if (it != allocaInfoMap.end())
                        {
                            it->second.stores.push_back(store);
                            it->second.defBlocks.insert(blockId);
                        }
                        markEscape(store->val);
                        break;
                    }
                    case Operator::LOAD:
                    {
                        auto* load = static_cast<LoadInst*>(inst);
                        auto  it   = allocaInfoMap.find(load->ptr);
                        if (it != allocaInfoMap.end())
                        {
                            it->second.loads.push_back(load);
                            it->second.useBlocks.insert(blockId);
                        }
                        break;
                    }
                    case Operator::CALL:
                    {
                        auto* call = static_cast<CallInst*>(inst);
                        for (auto& arg : call->args) markEscape(arg.second);
                        break;
                    }
                    case Operator::GETELEMENTPTR:
                    {
                        auto* gep = static_cast<GEPInst*>(inst);
                        markEscape(gep->basePtr);
                        for (auto* idx : gep->idxs) markEscape(idx);
                        break;
                    }
                    case Operator::PHI:
                    {
                        auto* phi = static_cast<PhiInst*>(inst);
                        for (auto& [label, value] : phi->incomingVals) markEscape(value);
                        break;
                    }
                    case Operator::BR_COND:
                    {
                        auto* br = static_cast<BrCondInst*>(inst);
                        markEscape(br->cond);
                        break;
                    }
                    case Operator::RET:
                    {
                        auto* ret = static_cast<RetInst*>(inst);
                        markEscape(ret->res);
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
                        markEscape(arith->lhs);
                        markEscape(arith->rhs);
                        break;
                    }
                    case Operator::ICMP:
                    {
                        auto* icmp = static_cast<IcmpInst*>(inst);
                        markEscape(icmp->lhs);
                        markEscape(icmp->rhs);
                        break;
                    }
                    case Operator::FCMP:
                    {
                        auto* fcmp = static_cast<FcmpInst*>(inst);
                        markEscape(fcmp->lhs);
                        markEscape(fcmp->rhs);
                        break;
                    }
                    case Operator::SITOFP:
                    {
                        auto* si2fp = static_cast<SI2FPInst*>(inst);
                        markEscape(si2fp->src);
                        break;
                    }
                    case Operator::FPTOSI:
                    {
                        auto* fp2si = static_cast<FP2SIInst*>(inst);
                        markEscape(fp2si->src);
                        break;
                    }
                    case Operator::ZEXT:
                    {
                        auto* zext = static_cast<ZextInst*>(inst);
                        markEscape(zext->src);
                        break;
                    }
                    default:
                        break;
                }
            }
        }

        for (auto it = allocaInfoMap.begin(); it != allocaInfoMap.end();)
        {
            if (!it->second.isPromotable)
                it = allocaInfoMap.erase(it);
            else
                ++it;
        }
    }

    // 处理简单情况

    void Mem2RegPass::handleSimpleCases()
    {
        if (allocaInfoMap.empty()) return;

        std::vector<Operand*> toRemove;

        // 1.没有任何 load 的 alloca
        for (auto& [allocaPtr, info] : allocaInfoMap)
        {
            if (!info.loads.empty()) continue;

            std::set<Instruction*> toDelete(info.stores.begin(), info.stores.end());
            toDelete.insert(info.inst);

            for (auto* inst : toDelete)
            {
                auto it = instBlockId.find(inst);
                if (it != instBlockId.end() && cfg->id2block.count(it->second))
                {
                    removeInstruction(inst, cfg->id2block[it->second]);
                }
            }

            toRemove.push_back(allocaPtr);
        }

        for (auto* ptr : toRemove) allocaInfoMap.erase(ptr);
        toRemove.clear();

        // 2.def/use 在同一基本块的 alloca
        for (auto& [allocaPtr, info] : allocaInfoMap)
        {
            if (info.defBlocks.size() == 1 && info.useBlocks.size() == 1 &&
                *info.defBlocks.begin() == *info.useBlocks.begin())
            {
                if (handleSingleBlock(info)) toRemove.push_back(allocaPtr);
            }
        }

        for (auto* ptr : toRemove) allocaInfoMap.erase(ptr);
    }

    bool Mem2RegPass::handleSingleBlock(AllocaInfo& info)
    {
        size_t blockId = *info.defBlocks.begin();
        if (cfg->id2block.find(blockId) == cfg->id2block.end()) return false;
        Block* block = cfg->id2block[blockId];

        std::unordered_map<Operand*, Operand*> replacements;
        Operand*                             currentValue = nullptr;
        std::set<Instruction*>               toDelete;

        for (auto* inst : block->insts)
        {
            if (inst->opcode == Operator::STORE)
            {
                auto* store = static_cast<StoreInst*>(inst);
                if (store->ptr == info.inst->res)
                {
                    currentValue = store->val;
                    toDelete.insert(inst);
                }
            }
            else if (inst->opcode == Operator::LOAD)
            {
                auto* load = static_cast<LoadInst*>(inst);
                if (load->ptr == info.inst->res)
                {
                    Operand* replacement = currentValue;
                    if (!replacement)
                    {
                        replacement = (info.inst->dt == DataType::F32)
                                          ? static_cast<Operand*>(getImmeF32Operand(0.0f))
                                          : static_cast<Operand*>(getImmeI32Operand(0));
                    }
                    replacements[load->res] = replacement;
                    toDelete.insert(inst);
                }
            }
        }

        for (auto& [bid, blk] : cfg->id2block)
        {
            for (auto* inst : blk->insts) applyReplacements(inst, replacements);
        }

        std::deque<Instruction*> newInsts;
        for (auto* inst : block->insts)
        {
            if (toDelete.find(inst) != toDelete.end())
            {
                instBlockId.erase(inst);
                delete inst;
                continue;
            }
            newInsts.push_back(inst);
        }
        block->insts = std::move(newInsts);

        // 移除入口块中的 alloca
        Block* entryBlock = cfg->id2block[0];
        std::deque<Instruction*> newEntryInsts;
        for (auto* inst : entryBlock->insts)
        {
            if (inst == info.inst)
            {
                instBlockId.erase(inst);
                delete inst;
                continue;
            }
            newEntryInsts.push_back(inst);
        }
        entryBlock->insts = std::move(newEntryInsts);

        return true;
    }

    // 完整 SSA 转换

    void Mem2RegPass::promoteAllocas()
    {
        for (auto& [allocaPtr, info] : allocaInfoMap)
        {
            insertPhiNodes(allocaPtr, info);
        }

        renameVariables();

        // 移除入口块中的 alloca
        if (cfg->id2block.find(0) == cfg->id2block.end()) return;
        Block* entryBlock = cfg->id2block[0];

        std::deque<Instruction*> newInsts;
        for (auto* inst : entryBlock->insts)
        {
            if (inst->opcode == Operator::ALLOCA)
            {
                auto* allocaInst = static_cast<AllocaInst*>(inst);
                if (allocaInfoMap.find(allocaInst->res) != allocaInfoMap.end())
                {
                    instBlockId.erase(inst);
                    delete inst;
                    continue;
                }
            }
            newInsts.push_back(inst);
        }
        entryBlock->insts = std::move(newInsts);
    }

    void Mem2RegPass::insertPhiNodes(Operand* allocaPtr, AllocaInfo& info)
    {
        const auto& domFrontier = domInfo->getDomFrontier();

        std::set<size_t>   phiBlocks;
        std::queue<size_t> workList;

        for (size_t defBlock : info.defBlocks) workList.push(defBlock);

        while (!workList.empty())
        {
            size_t block = workList.front();
            workList.pop();

            if (block < domFrontier.size())
            {
                for (int frontierBlock : domFrontier[block])
                {
                    size_t fb = static_cast<size_t>(frontierBlock);

                    if (phiBlocks.find(fb) == phiBlocks.end())
                    {
                        Block*   targetBlock = cfg->id2block[fb];
                        Operand* phiResult   = getRegOperand(currentFunc->getNewRegId());
                        auto*    phiInst     = new PhiInst(info.inst->dt, phiResult);

                        auto it = targetBlock->insts.begin();
                        while (it != targetBlock->insts.end() && (*it)->opcode == Operator::PHI) ++it;
                        targetBlock->insts.insert(it, phiInst);
                        instBlockId[phiInst] = fb;

                        insertedPhis[allocaPtr][fb] = phiInst;
                        phiBlocks.insert(fb);

                        workList.push(fb);
                    }
                }
            }
        }
    }

    void Mem2RegPass::renameVariables()
    {
        for (auto& [allocaPtr, _] : allocaInfoMap)
        {
            valueStack[allocaPtr] = std::stack<Operand*>();
        }

        if (allocaInfoMap.empty()) return;

        std::set<size_t>                        visited;
        std::unordered_map<Operand*, Operand*> replacements;
        renameInBlock(0, visited, replacements);
    }

    void Mem2RegPass::renameInBlock(size_t blockId,
                                    std::set<size_t>& visited,
                                    std::unordered_map<Operand*, Operand*>& replacements)
    {
        if (visited.find(blockId) != visited.end()) return;
        if (cfg->id2block.find(blockId) == cfg->id2block.end()) return;

        visited.insert(blockId);
        Block* block = cfg->id2block[blockId];

        std::map<Operand*, size_t> stackDepths;
        for (auto& [allocaPtr, _] : allocaInfoMap)
        {
            stackDepths[allocaPtr] = valueStack[allocaPtr].size();
        }

        auto getDefaultValue = [&](Operand* allocaPtr) -> Operand* {
            return (allocaInfoMap[allocaPtr].inst->dt == DataType::F32)
                       ? static_cast<Operand*>(getImmeF32Operand(0.0f))
                       : static_cast<Operand*>(getImmeI32Operand(0));
        };

        std::deque<Instruction*> newInsts;

        for (auto* inst : block->insts)
        {
            applyReplacements(inst, replacements);

            bool eraseInst = false;

            if (inst->opcode == Operator::STORE)
            {
                auto* store = static_cast<StoreInst*>(inst);
                if (allocaInfoMap.find(store->ptr) != allocaInfoMap.end())
                {
                    valueStack[store->ptr].push(store->val);
                    eraseInst = true;
                }
            }
            else if (inst->opcode == Operator::LOAD)
            {
                auto* load = static_cast<LoadInst*>(inst);
                if (allocaInfoMap.find(load->ptr) != allocaInfoMap.end())
                {
                    Operand* currentValue = valueStack[load->ptr].empty() ? getDefaultValue(load->ptr)
                                                                          : valueStack[load->ptr].top();
                    replacements[load->res] = currentValue;
                    eraseInst               = true;
                }
            }
            else if (inst->opcode == Operator::PHI)
            {
                auto* phi = static_cast<PhiInst*>(inst);
                for (auto& [allocaPtr, phiMap] : insertedPhis)
                {
                    auto it = phiMap.find(blockId);
                    if (it != phiMap.end() && it->second == phi)
                    {
                        valueStack[allocaPtr].push(phi->res);
                        break;
                    }
                }
            }

            if (eraseInst)
            {
                instBlockId.erase(inst);
                delete inst;
            }
            else
            {
                newInsts.push_back(inst);
            }
        }

        block->insts = std::move(newInsts);

        if (blockId < cfg->G_id.size())
        {
            for (size_t succId : cfg->G_id[blockId])
            {
                if (cfg->id2block.find(succId) == cfg->id2block.end()) continue;

                Block* succBlock = cfg->id2block[succId];

                for (auto* inst : succBlock->insts)
                {
                    if (inst->opcode != Operator::PHI) break;
                    auto* phi = static_cast<PhiInst*>(inst);

                    for (auto& [allocaPtr, phiMap] : insertedPhis)
                    {
                        auto it = phiMap.find(succId);
                        if (it != phiMap.end() && it->second == phi)
                        {
                            Operand* incomingValue = valueStack[allocaPtr].empty()
                                                         ? getDefaultValue(allocaPtr)
                                                         : valueStack[allocaPtr].top();
                            phi->addIncoming(incomingValue, getLabelOperand(blockId));
                        }
                    }
                }
            }
        }

        const auto& domTree = domInfo->getDomTree();
        if (blockId < domTree.size())
        {
            for (int childId : domTree[blockId])
            {
                renameInBlock(static_cast<size_t>(childId), visited, replacements);
            }
        }

        for (auto& [allocaPtr, depth] : stackDepths)
        {
            while (valueStack[allocaPtr].size() > depth) valueStack[allocaPtr].pop();
        }
    }

    // 辅助函数

    size_t Mem2RegPass::getBlockId(Instruction* inst)
    {
        auto it = instBlockId.find(inst);
        if (it != instBlockId.end()) return it->second;

        for (auto& [blockId, block] : cfg->id2block)
        {
            auto iter = std::find(block->insts.begin(), block->insts.end(), inst);
            if (iter != block->insts.end()) return blockId;
        }
        return static_cast<size_t>(-1);
    }

    void Mem2RegPass::removeInstruction(Instruction* inst, Block* block)
    {
        auto it = std::find(block->insts.begin(), block->insts.end(), inst);
        if (it != block->insts.end())
        {
            block->insts.erase(it);
            instBlockId.erase(inst);
            delete inst;
        }
    }

    void Mem2RegPass::replaceOperand(Operand* oldOp, Operand* newOp, Instruction* inst)
    {
        switch (inst->opcode)
        {
            case Operator::LOAD:
            {
                auto* load = static_cast<LoadInst*>(inst);
                if (load->ptr == oldOp) load->ptr = newOp;
                break;
            }
            case Operator::STORE:
            {
                auto* store = static_cast<StoreInst*>(inst);
                if (store->ptr == oldOp) store->ptr = newOp;
                if (store->val == oldOp) store->val = newOp;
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
                if (arith->lhs == oldOp) arith->lhs = newOp;
                if (arith->rhs == oldOp) arith->rhs = newOp;
                break;
            }
            case Operator::ICMP:
            {
                auto* icmp = static_cast<IcmpInst*>(inst);
                if (icmp->lhs == oldOp) icmp->lhs = newOp;
                if (icmp->rhs == oldOp) icmp->rhs = newOp;
                break;
            }
            case Operator::FCMP:
            {
                auto* fcmp = static_cast<FcmpInst*>(inst);
                if (fcmp->lhs == oldOp) fcmp->lhs = newOp;
                if (fcmp->rhs == oldOp) fcmp->rhs = newOp;
                break;
            }
            case Operator::BR_COND:
            {
                auto* br = static_cast<BrCondInst*>(inst);
                if (br->cond == oldOp) br->cond = newOp;
                break;
            }
            case Operator::CALL:
            {
                auto* call = static_cast<CallInst*>(inst);
                for (auto& arg : call->args)
                {
                    if (arg.second == oldOp) arg.second = newOp;
                }
                break;
            }
            case Operator::RET:
            {
                auto* ret = static_cast<RetInst*>(inst);
                if (ret->res == oldOp) ret->res = newOp;
                break;
            }
            case Operator::PHI:
            {
                auto* phi = static_cast<PhiInst*>(inst);
                for (auto& [label, value] : phi->incomingVals)
                {
                    if (value == oldOp) phi->incomingVals[label] = newOp;
                }
                break;
            }
            case Operator::GETELEMENTPTR:
            {
                auto* gep = static_cast<GEPInst*>(inst);
                if (gep->basePtr == oldOp) gep->basePtr = newOp;
                for (auto& idx : gep->idxs)
                {
                    if (idx == oldOp) idx = newOp;
                }
                break;
            }
            case Operator::SITOFP:
            {
                auto* si2fp = static_cast<SI2FPInst*>(inst);
                if (si2fp->src == oldOp) si2fp->src = newOp;
                break;
            }
            case Operator::FPTOSI:
            {
                auto* fp2si = static_cast<FP2SIInst*>(inst);
                if (fp2si->src == oldOp) fp2si->src = newOp;
                break;
            }
            case Operator::ZEXT:
            {
                auto* zext = static_cast<ZextInst*>(inst);
                if (zext->src == oldOp) zext->src = newOp;
                break;
            }
            default:
                break;
        }
    }

    void Mem2RegPass::applyReplacements(
        Instruction* inst, const std::unordered_map<Operand*, Operand*>& replacements)
    {
        auto replace = [&](Operand*& op) {
            auto it = replacements.find(op);
            if (it != replacements.end()) op = it->second;
        };

        switch (inst->opcode)
        {
            case Operator::LOAD:
            {
                auto* load = static_cast<LoadInst*>(inst);
                replace(load->ptr);
                break;
            }
            case Operator::STORE:
            {
                auto* store = static_cast<StoreInst*>(inst);
                replace(store->ptr);
                replace(store->val);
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
                replace(arith->lhs);
                replace(arith->rhs);
                break;
            }
            case Operator::ICMP:
            {
                auto* icmp = static_cast<IcmpInst*>(inst);
                replace(icmp->lhs);
                replace(icmp->rhs);
                break;
            }
            case Operator::FCMP:
            {
                auto* fcmp = static_cast<FcmpInst*>(inst);
                replace(fcmp->lhs);
                replace(fcmp->rhs);
                break;
            }
            case Operator::BR_COND:
            {
                auto* br = static_cast<BrCondInst*>(inst);
                replace(br->cond);
                break;
            }
            case Operator::CALL:
            {
                auto* call = static_cast<CallInst*>(inst);
                for (auto& arg : call->args) replace(arg.second);
                break;
            }
            case Operator::RET:
            {
                auto* ret = static_cast<RetInst*>(inst);
                replace(ret->res);
                break;
            }
            case Operator::PHI:
            {
                auto* phi = static_cast<PhiInst*>(inst);
                for (auto& [label, value] : phi->incomingVals) replace(value);
                break;
            }
            case Operator::GETELEMENTPTR:
            {
                auto* gep = static_cast<GEPInst*>(inst);
                replace(gep->basePtr);
                for (auto& idx : gep->idxs) replace(idx);
                break;
            }
            case Operator::SITOFP:
            {
                auto* si2fp = static_cast<SI2FPInst*>(inst);
                replace(si2fp->src);
                break;
            }
            case Operator::FPTOSI:
            {
                auto* fp2si = static_cast<FP2SIInst*>(inst);
                replace(fp2si->src);
                break;
            }
            case Operator::ZEXT:
            {
                auto* zext = static_cast<ZextInst*>(inst);
                replace(zext->src);
                break;
            }
            default:
                break;
        }
    }

}  // namespace ME
