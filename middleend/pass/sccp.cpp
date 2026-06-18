// sccp.cpp
#include <middleend/pass/sccp.h>
#include <middleend/pass/analysis/analysis_manager.h>
#include <middleend/module/ir_operand.h>
#include <algorithm>
#include <cmath>

namespace ME
{
    void SCCPPass::runOnModule(Module& module)
    {
        for (auto* function : module.functions) runOnFunction(*function);
    }

    void SCCPPass::runOnFunction(Function& function)
    {
        bool changed = false;
        do
        {
            changed = runOnce(function);
            if (changed) Analysis::AM.invalidate(function);
        } while (changed);
    }

    bool SCCPPass::runOnce(Function& function)
    {
        // 获取控制流图
        cfg = Analysis::AM.get<Analysis::CFG>(function);
        currentFunc = &function;

        // 清理状态
        valueState.clear();
        executableBlocks.clear();
        executableEdges.clear();
        ssaWorkList.clear();
        flowWorkList.clear();
        instBlockMap.clear();
        defMap.clear();

        // 构建指令到基本块的映射和定义映射
        for (auto& [blockId, block] : cfg->id2block)
        {
            for (auto* inst : block->insts)
            {
                instBlockMap[inst] = blockId;

                // 收集定义
                Operand* def = nullptr;
                switch (inst->opcode)
                {
                    case Operator::LOAD: def = static_cast<LoadInst*>(inst)->res; break;
                    case Operator::ALLOCA: def = static_cast<AllocaInst*>(inst)->res; break;
                    case Operator::ADD:
                    case Operator::SUB:
                    case Operator::MUL:
                    case Operator::DIV:
                    case Operator::MOD:
                    case Operator::FADD:
                    case Operator::FSUB:
                    case Operator::FMUL:
                    case Operator::FDIV: def = static_cast<ArithmeticInst*>(inst)->res; break;
                    case Operator::ICMP: def = static_cast<IcmpInst*>(inst)->res; break;
                    case Operator::FCMP: def = static_cast<FcmpInst*>(inst)->res; break;
                    case Operator::CALL: def = static_cast<CallInst*>(inst)->res; break;
                    case Operator::GETELEMENTPTR: def = static_cast<GEPInst*>(inst)->res; break;
                    case Operator::SITOFP: def = static_cast<SI2FPInst*>(inst)->dest; break;
                    case Operator::FPTOSI: def = static_cast<FP2SIInst*>(inst)->dest; break;
                    case Operator::ZEXT: def = static_cast<ZextInst*>(inst)->dest; break;
                    case Operator::PHI: def = static_cast<PhiInst*>(inst)->res; break;
                    default: break;
                }

                if (def) defMap[def] = inst;
            }
        }

        initialize();
        solve();
        return applyOptimizations();
    }

    void SCCPPass::initialize()
    {
        // 标记入口块为可执行
        if (cfg->id2block.count(0))
        {
            markBlockExecutable(0);
        }
    }
    // 核心求解函数
    void SCCPPass::solve()
    {
        // 主循环，直到工作列表为空
        while (!flowWorkList.empty() || !ssaWorkList.empty())
        {
            processFlowWorkList();
            processSSAWorkList();
        }
    }

    void SCCPPass::processFlowWorkList()
    {
        while (!flowWorkList.empty())
        {
            // 取出一个可执行的基本块
            size_t blockId = flowWorkList.front();
            flowWorkList.pop_front();

            if (cfg->id2block.find(blockId) == cfg->id2block.end()) continue;

            Block* block = cfg->id2block[blockId];

            // 处理基本块中的每条指令
            for (auto* inst : block->insts)
            {
                visitInstruction(inst);
            }
        }
    }

    void SCCPPass::processSSAWorkList()
    {
        while (!ssaWorkList.empty())
        {
            // 取出一个操作数
            Operand* operand = ssaWorkList.front();
            ssaWorkList.pop_front();

            // 找到使用这个操作数的所有指令
            for (auto& [blockId, block] : cfg->id2block)
            {
                if (!isBlockExecutable(blockId)) continue;

                for (auto* inst : block->insts)
                {
                    // 检查指令是否使用了这个操作数
                    bool uses = false;

                    switch (inst->opcode)
                    {
                        case Operator::STORE:
                        {
                            auto* store = static_cast<StoreInst*>(inst);
                            uses = (store->ptr == operand || store->val == operand);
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
                            uses = (arith->lhs == operand || arith->rhs == operand);
                            break;
                        }
                        case Operator::ICMP:
                        {
                            auto* icmp = static_cast<IcmpInst*>(inst);
                            uses = (icmp->lhs == operand || icmp->rhs == operand);
                            break;
                        }
                        case Operator::FCMP:
                        {
                            auto* fcmp = static_cast<FcmpInst*>(inst);
                            uses = (fcmp->lhs == operand || fcmp->rhs == operand);
                            break;
                        }
                        case Operator::BR_COND:
                        {
                            auto* br = static_cast<BrCondInst*>(inst);
                            uses = (br->cond == operand);
                            break;
                        }
                        case Operator::PHI:
                        {
                            auto* phi = static_cast<PhiInst*>(inst);
                            for (auto& [label, value] : phi->incomingVals)
                            {
                                if (value == operand)
                                {
                                    uses = true;
                                    break;
                                }
                            }
                            break;
                        }
                        case Operator::RET:
                        {
                            auto* ret = static_cast<RetInst*>(inst);
                            uses = (ret->res == operand);
                            break;
                        }
                        case Operator::SITOFP:
                        {
                            uses = (static_cast<SI2FPInst*>(inst)->src == operand);
                            break;
                        }
                        case Operator::FPTOSI:
                        {
                            uses = (static_cast<FP2SIInst*>(inst)->src == operand);
                            break;
                        }
                        case Operator::ZEXT:
                        {
                            uses = (static_cast<ZextInst*>(inst)->src == operand);
                            break;
                        }
                        default: break;
                    }

                    if (uses)
                    {
                        visitInstruction(inst);
                    }
                }
            }
        }
    }

    void SCCPPass::visitInstruction(Instruction* inst)
    {
        switch (inst->opcode)
        {
            case Operator::LOAD:
            {
                auto* ld = static_cast<LoadInst*>(inst);
                markOverdefined(ld->res);  
                break;
            }
            case Operator::ALLOCA:
            {
                auto* al = static_cast<AllocaInst*>(inst);
                markOverdefined(al->res); 
                break;
            }
            case Operator::GETELEMENTPTR:
            {
                auto* gep = static_cast<GEPInst*>(inst);
                markOverdefined(gep->res);
                break;
            }
            case Operator::PHI:
                visitPHI(static_cast<PhiInst*>(inst));
                break;
            case Operator::ADD:
            case Operator::SUB:
            case Operator::MUL:
            case Operator::DIV:
            case Operator::MOD:
            case Operator::FADD:
            case Operator::FSUB:
            case Operator::FMUL:
            case Operator::FDIV:
                visitBinaryOp(inst); // 计算常量折叠
                break;
            case Operator::ICMP:
            case Operator::FCMP:
                visitCompare(inst); // 计算比较结果
                break;
            case Operator::BR_COND:
            {
                auto* br = static_cast<BrCondInst*>(inst);
                LatticeCell cond = getLatticeCell(br->cond);

                size_t fromBlock = instBlockMap[inst];
                //条件分支处理
                if (cond.state == LatticeValue::CONSTANT)
                {
                    // 条件是常量，只标记一个分支可达
                    bool taken = (cond.intValue != 0);
                    if (br->trueTar && br->trueTar->getType() == OperandType::LABEL)
                    {
                        size_t trueBlock = static_cast<LabelOperand*>(br->trueTar)->lnum;
                        // 标记可达边
                        if (taken) markEdgeExecutable(fromBlock, trueBlock);
                    }
                    if (br->falseTar && br->falseTar->getType() == OperandType::LABEL)
                    {
                        size_t falseBlock = static_cast<LabelOperand*>(br->falseTar)->lnum;
                        // 标记可达边
                        if (!taken) markEdgeExecutable(fromBlock, falseBlock);
                    }
                }
                else if (cond.state == LatticeValue::OVERDEFINED)
                {
                    // 条件不确定，两个分支都可达
                    if (br->trueTar && br->trueTar->getType() == OperandType::LABEL)
                    {
                        size_t trueBlock = static_cast<LabelOperand*>(br->trueTar)->lnum;
                        markEdgeExecutable(fromBlock, trueBlock);
                    }
                    if (br->falseTar && br->falseTar->getType() == OperandType::LABEL)
                    {
                        size_t falseBlock = static_cast<LabelOperand*>(br->falseTar)->lnum;
                        markEdgeExecutable(fromBlock, falseBlock);
                    }
                }
                break;
            }
            case Operator::BR_UNCOND:
            {
                auto* br = static_cast<BrUncondInst*>(inst);
                if (br->target && br->target->getType() == OperandType::LABEL)
                {
                    size_t fromBlock = instBlockMap[inst];
                    // 直接标记后继边
                    size_t toBlock = static_cast<LabelOperand*>(br->target)->lnum;
                    markEdgeExecutable(fromBlock, toBlock);
                }
                break;
            }
            case Operator::CALL:
                visitCall(static_cast<CallInst*>(inst));
                break;
            case Operator::SITOFP:
            case Operator::FPTOSI:
            case Operator::ZEXT:
                visitCast(inst);
                break;
            default:
                break;
        }
    }

    void SCCPPass::visitPHI(PhiInst* phi)
    {
        size_t blockId = instBlockMap[phi];
        LatticeCell result;
        result.state = LatticeValue::UNDEFINED;

        // 是否遇到过有效常量值输入
        bool hasValue = false;

        // 遍历所有前驱块输入
        for (auto& [labelOp, valueOp] : phi->incomingVals)
        {
            LabelOperand* label = dynamic_cast<LabelOperand*>(labelOp);
            if (!label) continue;

            size_t predBlock = label->lnum;

            // 只考虑可达边
            if (!isEdgeExecutable(predBlock, blockId)) continue;

            LatticeCell incoming = getLatticeCell(valueOp);

            if (incoming.state == LatticeValue::UNDEFINED)
            {
                continue;  // 忽略未定义的值
            }
            else if (incoming.state == LatticeValue::OVERDEFINED)
            {
                // 只要任意一个可达前驱是OVERDEFINED，PHI节点结果就是OVERDEFINED
                result.state = LatticeValue::OVERDEFINED;
                break;
            }
            else  // CONSTANT
            {
                if (!hasValue)
                {
                    // 有效常量值
                    result = incoming;
                    hasValue = true;
                }
                else
                {
                    // 检查是否与之前的常量相同
                    bool same = false;
                    if (result.dataType == incoming.dataType)
                    {
                        if (result.dataType == DataType::I32)
                            same = (result.intValue == incoming.intValue);
                        else if (result.dataType == DataType::F32)
                            same = (std::fabs(result.floatValue - incoming.floatValue) < 1e-9f);
                    }

                    if (!same)
                    {
                        result.state = LatticeValue::OVERDEFINED;
                        break;
                    }
                }
            }
        }

        if (!hasValue && result.state == LatticeValue::UNDEFINED)
        {
            // 所有输入都是 undefined，保持 undefined
            return;
        }

        updateLatticeCell(phi->res, result);
    }

    void SCCPPass::visitBinaryOp(Instruction* inst)
    {
        auto* arith = static_cast<ArithmeticInst*>(inst);
        LatticeCell lhs = getLatticeCell(arith->lhs);
        LatticeCell rhs = getLatticeCell(arith->rhs);

        if (lhs.state == LatticeValue::UNDEFINED || rhs.state == LatticeValue::UNDEFINED)
        {
            // 如果任一操作数未定义，结果保持未定义
            return;
        }

        if (lhs.state == LatticeValue::OVERDEFINED || rhs.state == LatticeValue::OVERDEFINED)
        {
            // 如果任一操作数不确定值，结果也是不确定的
            markOverdefined(arith->res);
            return;
        }

        // 两个操作数都是常量，计算结果
        LatticeCell result = evaluateBinaryOp(inst->opcode, lhs, rhs);
        updateLatticeCell(arith->res, result);
    }

    void SCCPPass::visitCompare(Instruction* inst)
    {
        LatticeCell lhs, rhs;
        Operand* result = nullptr;

        if (inst->opcode == Operator::ICMP) // ICMP
        {
            auto* icmp = static_cast<IcmpInst*>(inst);
            lhs = getLatticeCell(icmp->lhs);
            rhs = getLatticeCell(icmp->rhs);
            result = icmp->res;
        }
        else  // FCMP
        {
            auto* fcmp = static_cast<FcmpInst*>(inst);
            lhs = getLatticeCell(fcmp->lhs);
            rhs = getLatticeCell(fcmp->rhs);
            result = fcmp->res;
        }

        if (lhs.state == LatticeValue::UNDEFINED || rhs.state == LatticeValue::UNDEFINED)
        {
            // 如果任一操作数未定义，结果保持未定义
            return;
        }

        if (lhs.state == LatticeValue::OVERDEFINED || rhs.state == LatticeValue::OVERDEFINED)
        {
            // 如果任一操作数不确定值，标记结果为不确定
            markOverdefined(result);
            return;
        }

        LatticeCell cmpResult = evaluateCompare(inst, lhs, rhs);
        updateLatticeCell(result, cmpResult);
    }

    void SCCPPass::visitCall(CallInst* call)
    {
        // 函数调用的结果通常是 overdefined（除非是纯函数且参数都是常量）
        // 暂时标记为overdefined
        if (call->res)
        {
            markOverdefined(call->res);
        }
    }

    void SCCPPass::visitCast(Instruction* inst)
    {
        Operand* src  = nullptr; // 被转换的值
        Operand* dest = nullptr; // 转换结果

        if (inst->opcode == Operator::SITOFP)
        {
            auto* cast = static_cast<SI2FPInst*>(inst);
            src = cast->src;
            dest = cast->dest;
        }
        else if (inst->opcode == Operator::FPTOSI)
        {
            auto* cast = static_cast<FP2SIInst*>(inst);
            src = cast->src;
            dest = cast->dest;
        }
        else if (inst->opcode == Operator::ZEXT)
        {
            auto* cast = static_cast<ZextInst*>(inst);
            src = cast->src;
            dest = cast->dest;
        }

        if (!src || !dest) return;

        LatticeCell srcCell = getLatticeCell(src);

        if (srcCell.state == LatticeValue::UNDEFINED)
        {
            return;
        }

        if (srcCell.state == LatticeValue::OVERDEFINED)
        {
            markOverdefined(dest);
            return;
        }

        // 执行类型转换
        LatticeCell result;
        result.state = LatticeValue::CONSTANT;

        if (inst->opcode == Operator::SITOFP)
        {
            result.dataType  = DataType::F32;
            result.floatValue = static_cast<float>(srcCell.intValue);
        }
        else if (inst->opcode == Operator::FPTOSI)
        {
            result.dataType = DataType::I32;
            result.intValue = static_cast<int32_t>(srcCell.floatValue);
        }
        else  // ZEXT
        {
            result.dataType = DataType::I32;
            result.intValue = srcCell.intValue;
        }

        updateLatticeCell(dest, result);
    }

    SCCPPass::LatticeCell SCCPPass::getLatticeCell(Operand* operand)
    {
        if (!operand)
        {
            LatticeCell cell;
            cell.state = LatticeValue::OVERDEFINED;
            return cell;
        }

        // 如果是立即数，返回常量
        if (operand->getType() == OperandType::IMMEI32)
        {
            auto* imm = static_cast<ImmeI32Operand*>(operand);
            return LatticeCell(imm->value);
        }
        else if (operand->getType() == OperandType::IMMEF32)
        {
            auto* imm = static_cast<ImmeF32Operand*>(operand);
            return LatticeCell(imm->value);
        }

        // 查找已知的格值
        auto it = valueState.find(operand);
        if (it != valueState.end())
        {
            return it->second;
        }

        // 对于没有定义来源的寄存器（形参/外部值），保守为 OVERDEFINED
        if (operand->getType() == OperandType::REG && defMap.find(operand) == defMap.end())
        {
            LatticeCell cell;
            cell.state = LatticeValue::OVERDEFINED;
            return cell;
        }

        // 默认返回 UNDEFINED
        LatticeCell cell;
        cell.state = LatticeValue::UNDEFINED;
        return cell;
    }

    void SCCPPass::markConstant(Operand* operand, const LatticeCell& cell)
    {
        updateLatticeCell(operand, cell);
    }

    void SCCPPass::markOverdefined(Operand* operand)
    {
        LatticeCell cell;
        cell.state = LatticeValue::OVERDEFINED;
        updateLatticeCell(operand, cell);
    }

    bool SCCPPass::updateLatticeCell(Operand* operand, const LatticeCell& newCell)
    {
        if (!operand || operand->getType() != OperandType::REG)
        {
            return false;
        }

        auto it = valueState.find(operand);
        if (it == valueState.end())
        {
            // 新值
            valueState[operand] = newCell;
            if (newCell.state != LatticeValue::UNDEFINED)
            {
                ssaWorkList.push_back(operand);
            }
            return true;
        }

        LatticeCell& oldCell = it->second;

        // 检查是否需要更新（格值向下移动）
        if (oldCell.state == LatticeValue::UNDEFINED && newCell.state != LatticeValue::UNDEFINED)
        {
            oldCell = newCell;
            ssaWorkList.push_back(operand);
            return true;
        }
        else if (oldCell.state == LatticeValue::CONSTANT && newCell.state == LatticeValue::OVERDEFINED)
        {
            oldCell.state = LatticeValue::OVERDEFINED;
            ssaWorkList.push_back(operand);
            return true;
        }
        else if (oldCell.state == LatticeValue::CONSTANT && newCell.state == LatticeValue::CONSTANT)
        {
            // 检查常量值是否相同
            bool different = false;
            if (oldCell.dataType != newCell.dataType)
            {
                different = true;
            }
            else if (oldCell.dataType == DataType::I32 && oldCell.intValue != newCell.intValue)
            {
                different = true;
            }
            else if (oldCell.dataType == DataType::F32 &&
                     std::fabs(oldCell.floatValue - newCell.floatValue) > 1e-9f)
            {
                different = true;
            }

            if (different)
            {
                oldCell.state = LatticeValue::OVERDEFINED;
                ssaWorkList.push_back(operand);
                return true;
            }
        }

        return false;
    }

    void SCCPPass::markBlockExecutable(size_t blockId)
    {
        if (executableBlocks.insert(blockId).second)
        {
            flowWorkList.push_back(blockId);
        }
    }

    void SCCPPass::markEdgeExecutable(size_t from, size_t to)
    {
        auto edge = std::make_pair(from, to);
        if (executableEdges.insert(edge).second)
        {
            // 如果目标块之前不可达，标记为可达
            if (!isBlockExecutable(to))
            {
                markBlockExecutable(to);
            }
            else
            {
                // 目标块已可达，但新边可能影响 PHI 节点
                if (cfg->id2block.find(to) != cfg->id2block.end())
                {
                    Block* block = cfg->id2block[to];
                    for (auto* inst : block->insts)
                    {
                        if (inst->opcode == Operator::PHI)
                        {
                            visitPHI(static_cast<PhiInst*>(inst));
                        }
                        else
                        {
                            break;  // PHI 节点都在开头
                        }
                    }
                }
            }
        }
    }

    bool SCCPPass::isBlockExecutable(size_t blockId) const
    {
        return executableBlocks.count(blockId) > 0;
    }

    bool SCCPPass::isEdgeExecutable(size_t from, size_t to) const
    {
        return executableEdges.count(std::make_pair(from, to)) > 0;
    }

    SCCPPass::LatticeCell SCCPPass::evaluateBinaryOp(Operator op, const LatticeCell& lhs, const LatticeCell& rhs)
    {
        LatticeCell result;
        result.state = LatticeValue::CONSTANT;

        // 整数运算
        if (lhs.dataType == DataType::I32 && rhs.dataType == DataType::I32)
        {
            result.dataType = DataType::I32;
            int32_t l = lhs.intValue;
            int32_t r = rhs.intValue;

            switch (op)
            {
                case Operator::ADD: result.intValue = l + r; break;
                case Operator::SUB: result.intValue = l - r; break;
                case Operator::MUL: result.intValue = l * r; break;
                case Operator::DIV:
                    if (r == 0)
                    {
                        result.state = LatticeValue::OVERDEFINED;
                    }
                    else
                    {
                        result.intValue = l / r;
                    }
                    break;
                case Operator::MOD:
                    if (r == 0)
                    {
                        result.state = LatticeValue::OVERDEFINED;
                    }
                    else
                    {
                        result.intValue = l % r;
                    }
                    break;
                default: result.state = LatticeValue::OVERDEFINED; break;
            }
        }
        // 浮点运算
        else if (lhs.dataType == DataType::F32 && rhs.dataType == DataType::F32)
        {
            result.dataType = DataType::F32;
            float l = lhs.floatValue;
            float r = rhs.floatValue;

            switch (op)
            {
                case Operator::FADD: result.floatValue = l + r; break;
                case Operator::FSUB: result.floatValue = l - r; break;
                case Operator::FMUL: result.floatValue = l * r; break;
                case Operator::FDIV:
                    if (std::fabs(r) < 1e-9f)
                    {
                        result.state = LatticeValue::OVERDEFINED;
                    }
                    else
                    {
                        result.floatValue = l / r;
                    }
                    break;
                default: result.state = LatticeValue::OVERDEFINED; break;
            }
        }
        else
        {
            result.state = LatticeValue::OVERDEFINED;
        }

        return result;
    }

    SCCPPass::LatticeCell SCCPPass::evaluateCompare(Instruction* inst, const LatticeCell& lhs, const LatticeCell& rhs)
    {
        LatticeCell result;
        result.state = LatticeValue::CONSTANT;
        result.dataType = DataType::I32;  // 比较结果是 i1，我们用 i32 表示

        if (inst->opcode == Operator::ICMP)
        {
            auto* icmp = static_cast<IcmpInst*>(inst);
            if (lhs.dataType != DataType::I32 || rhs.dataType != DataType::I32)
            {
                result.state = LatticeValue::OVERDEFINED;
                return result;
            }

            int32_t l = lhs.intValue;
            int32_t r = rhs.intValue;
            bool cmpRes = false;

            switch (icmp->cond)
            {
                case ICmpOp::EQ: cmpRes = (l == r); break;
                case ICmpOp::NE: cmpRes = (l != r); break;
                case ICmpOp::SGT: cmpRes = (l > r); break;
                case ICmpOp::SGE: cmpRes = (l >= r); break;
                case ICmpOp::SLT: cmpRes = (l < r); break;
                case ICmpOp::SLE: cmpRes = (l <= r); break;
                case ICmpOp::UGT: cmpRes = (static_cast<uint32_t>(l) > static_cast<uint32_t>(r)); break;
                case ICmpOp::UGE: cmpRes = (static_cast<uint32_t>(l) >= static_cast<uint32_t>(r)); break;
                case ICmpOp::ULT: cmpRes = (static_cast<uint32_t>(l) < static_cast<uint32_t>(r)); break;
                case ICmpOp::ULE: cmpRes = (static_cast<uint32_t>(l) <= static_cast<uint32_t>(r)); break;
                default: result.state = LatticeValue::OVERDEFINED; return result;
            }

            result.intValue = cmpRes ? 1 : 0;
        }
        else if (inst->opcode == Operator::FCMP)
        {
            auto* fcmp = static_cast<FcmpInst*>(inst);
            if (lhs.dataType != DataType::F32 || rhs.dataType != DataType::F32)
            {
                result.state = LatticeValue::OVERDEFINED;
                return result;
            }

            float l = lhs.floatValue;
            float r = rhs.floatValue;
            bool cmp = false;
            bool isNaN = std::isnan(l) || std::isnan(r);

            switch (fcmp->cond)
            {
                case FCmpOp::OEQ: cmp = !isNaN && (std::fabs(l - r) < 1e-9f); break;
                case FCmpOp::OGT: cmp = !isNaN && (l > r); break;
                case FCmpOp::OGE: cmp = !isNaN && (l >= r); break;
                case FCmpOp::OLT: cmp = !isNaN && (l < r); break;
                case FCmpOp::OLE: cmp = !isNaN && (l <= r); break;
                case FCmpOp::ONE: cmp = !isNaN && (std::fabs(l - r) >= 1e-9f); break;
                case FCmpOp::ORD: cmp = !isNaN; break;
                case FCmpOp::UEQ: cmp = isNaN || (std::fabs(l - r) < 1e-9f); break;
                case FCmpOp::UGT: cmp = isNaN || (l > r); break;
                case FCmpOp::UGE: cmp = isNaN || (l >= r); break;
                case FCmpOp::ULT: cmp = isNaN || (l < r); break;
                case FCmpOp::ULE: cmp = isNaN || (l <= r); break;
                case FCmpOp::UNE: cmp = isNaN || (std::fabs(l - r) >= 1e-9f); break;
                case FCmpOp::UNO: cmp = isNaN; break;
                default: result.state = LatticeValue::OVERDEFINED; return result;
            }

            result.intValue = cmp ? 1 : 0;
        }
        else
        {
            result.state = LatticeValue::OVERDEFINED;
        }

        return result;
    }

    bool SCCPPass::applyOptimizations()
    {
        //真正应用优化的地方
        bool modified = false;
        modified |= replaceConstants(); //把已经在lattice中确定为CONSTANT的SSA值，真正替换成常量操作数
        modified |= simplifyControlFlow(); //简化控制流
        return modified;
    }

    bool SCCPPass::replaceConstants()
    {
        bool modified = false;

        for (auto& [blockId, block] : currentFunc->blocks)
        {
            if (!isBlockExecutable(blockId)) continue;

            for (auto* inst : block->insts)
            {
                // 检查是否有定义可以替换为常量
                Operand* def = nullptr;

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
                        def = static_cast<ArithmeticInst*>(inst)->res;
                        break;
                    case Operator::ICMP:
                        def = static_cast<IcmpInst*>(inst)->res;
                        break;
                    case Operator::FCMP:
                        def = static_cast<FcmpInst*>(inst)->res;
                        break;
                    case Operator::PHI:
                        def = static_cast<PhiInst*>(inst)->res;
                        break;
                    case Operator::SITOFP:
                        def = static_cast<SI2FPInst*>(inst)->dest;
                        break;
                    case Operator::FPTOSI:
                        def = static_cast<FP2SIInst*>(inst)->dest;
                        break;
                    case Operator::ZEXT:
                        def = static_cast<ZextInst*>(inst)->dest;
                        break;
                    default:
                        break;
                }

                if (!def) continue;

                auto it = valueState.find(def);
                if (it != valueState.end() && it->second.state == LatticeValue::CONSTANT)
                {
                    // 找到一个常量定义，替换所有使用
                    Operand* constOp = createConstantOperand(it->second);

                    // 替换所有使用这个值的地方
                    for (auto& [bid, blk] : currentFunc->blocks)
                    {
                        for (auto* useInst : blk->insts)
                        {
                            // 替换操作数
                            switch (useInst->opcode)
                            {
                                case Operator::STORE:
                                {
                                    auto* store = static_cast<StoreInst*>(useInst);
                                    if (store->val == def)
                                    {
                                        store->val = constOp;
                                        modified   = true;
                                    }
                                    if (store->ptr == def)
                                    {
                                        store->ptr = constOp;
                                        modified   = true;
                                    }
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
                                    auto* arith = static_cast<ArithmeticInst*>(useInst);
                                    if (arith->lhs == def)
                                    {
                                        arith->lhs = constOp;
                                        modified = true;
                                    }
                                    if (arith->rhs == def)
                                    {
                                        arith->rhs = constOp;
                                        modified = true;
                                    }
                                    break;
                                }
                                case Operator::ICMP:
                                {
                                    auto* icmp = static_cast<IcmpInst*>(useInst);
                                    if (icmp->lhs == def)
                                    {
                                        icmp->lhs = constOp;
                                        modified = true;
                                    }
                                    if (icmp->rhs == def)
                                    {
                                        icmp->rhs = constOp;
                                        modified = true;
                                    }
                                    break;
                                }
                                case Operator::FCMP:
                                {
                                    auto* fcmp = static_cast<FcmpInst*>(useInst);
                                    if (fcmp->lhs == def)
                                    {
                                        fcmp->lhs = constOp;
                                        modified = true;
                                    }
                                    if (fcmp->rhs == def)
                                    {
                                        fcmp->rhs = constOp;
                                        modified = true;
                                    }
                                    break;
                                }
                                case Operator::BR_COND:
                                {
                                    auto* br = static_cast<BrCondInst*>(useInst);
                                    if (br->cond == def)
                                    {
                                        br->cond = constOp;
                                        modified = true;
                                    }
                                    break;
                                }
                                case Operator::PHI:
                                {
                                    auto* phi = static_cast<PhiInst*>(useInst);
                                    for (auto& [label, value] : phi->incomingVals)
                                    {
                                        if (value == def)
                                        {
                                            value    = constOp;
                                            modified = true;
                                        }
                                    }
                                    break;
                                }
                                case Operator::RET:
                                {
                                    auto* ret = static_cast<RetInst*>(useInst);
                                    if (ret->res == def)
                                    {
                                        ret->res = constOp;
                                        modified = true;
                                    }
                                    break;
                                }
                                case Operator::SITOFP:
                                {
                                    auto* cast = static_cast<SI2FPInst*>(useInst);
                                    if (cast->src == def)
                                    {
                                        cast->src = constOp;
                                        modified  = true;
                                    }
                                    break;
                                }
                                case Operator::FPTOSI:
                                {
                                    auto* cast = static_cast<FP2SIInst*>(useInst);
                                    if (cast->src == def)
                                    {
                                        cast->src = constOp;
                                        modified  = true;
                                    }
                                    break;
                                }
                                case Operator::ZEXT:
                                {
                                    auto* cast = static_cast<ZextInst*>(useInst);
                                    if (cast->src == def)
                                    {
                                        cast->src = constOp;
                                        modified  = true;
                                    }
                                    break;
                                }
                                default:
                                    break;
                            }
                        }
                    }
                }
            }
        }

        return modified;
    }

    bool SCCPPass::simplifyControlFlow()
    {
        bool modified = false;

        for (auto& [blockId, block] : currentFunc->blocks)
        {
            if (!isBlockExecutable(blockId)) continue;

            Instruction* term = getTerminator(block);
            if (!term) continue;

            if (term->opcode == Operator::BR_COND)
            {
                auto*       br   = static_cast<BrCondInst*>(term);
                LatticeCell cond = getLatticeCell(br->cond);

                if (cond.state == LatticeValue::CONSTANT)
                {
                    // 条件分支可以简化为无条件分支
                    bool     taken  = (cond.intValue != 0);
                    Operand* target = taken ? br->trueTar : br->falseTar;

                    if (target && target->getType() == OperandType::LABEL)
                    {
                        // 替换为无条件分支
                        auto* newBr = new BrUncondInst(target);

                        // 在指令列表中替换
                        for (auto it = block->insts.begin(); it != block->insts.end(); ++it)
                        {
                            if (*it == term)
                            {
                                delete term;
                                *it      = newBr;
                                modified = true;
                                break;
                            }
                        }
                    }
                }
            }
        }

        return modified;
    }

    Operand* SCCPPass::createConstantOperand(const LatticeCell& cell)
    {
        if (cell.dataType == DataType::I32)
        {
            return getImmeI32Operand(cell.intValue);
        }
        else if (cell.dataType == DataType::F32)
        {
            return getImmeF32Operand(cell.floatValue);
        }
        return nullptr;
    }

    size_t SCCPPass::getBlockId(Instruction* inst)
    {
        auto it = instBlockMap.find(inst);
        if (it != instBlockMap.end()) return it->second;
        return static_cast<size_t>(-1);
    }

    Instruction* SCCPPass::getTerminator(Block* block)
    {
        for (auto it = block->insts.rbegin(); it != block->insts.rend(); ++it)
        {
            if ((*it)->isTerminator()) return *it;
        }
        return nullptr;
    }

    std::vector<size_t> SCCPPass::getSuccessors(Instruction* inst)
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

}  // namespace ME

