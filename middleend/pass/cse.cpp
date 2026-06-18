// cse.cpp - Common Subexpression Elimination Pass Implementation
#include <middleend/pass/cse.h>
#include <middleend/pass/analysis/analysis_manager.h>
#include <middleend/module/ir_operand.h>
#include <algorithm>
#include <sstream>

namespace ME
{
    void CSEPass::runOnModule(Module& module)
    {
        for (auto* function : module.functions)
        {
            runOnFunction(*function);
        }
    }

    void CSEPass::runOnFunction(Function& function)
    {
        bool changed = false;
        do
        {
            changed = runOnce(function);
            if (changed)
            {
                Analysis::AM.invalidate(function);
            }
        } while (aggressive && changed);
    }

    bool CSEPass::runOnce(Function& function)
    {
        cfg = Analysis::AM.get<Analysis::CFG>(function);
        currentFunc = &function;
        
        bool modified = false;
        
        // 对每个基本块进行局部CSE
        for (auto& [blockId, block] : cfg->id2block)
        {
            (void)blockId;
            if (runOnBlock(block))
            {
                modified = true;
            }
        }
        
        return modified;
    }

    bool CSEPass::runOnBlock(Block* block)
    {
        exprMap.clear();
        toDelete.clear();
        
        bool modified = false;
        
        // 遍历基本块中的所有指令
        for (auto it = block->insts.begin(); it != block->insts.end(); ++it)
        {
            Instruction* inst = *it;
            
            // 跳过不能进行CSE的指令
            if (!isCSECandidate(inst))
            {
                continue;
            }
            
            // 对能进行CSE的指令生成表达式签名
            std::string signature = getExpressionSignature(inst);
            
            if (signature.empty())
            {
                continue;
            }
            
            // 检查表达式是否已经计算过
            auto exprIt = exprMap.find(signature);
            
            if (exprIt != exprMap.end())
            {
                // 找到重复的表达式，用之前的结果替换
                Operand* oldResult = getDefinedOperand(inst);
                Operand* newResult = exprIt->second;
                
                if (oldResult && newResult && oldResult != newResult)
                {
                    // 替换函数内所有使用
                    replaceUses(oldResult, newResult);
                    
                    // 标记当前指令为待删除
                    markForDeletion(inst);
                    modified = true;
                }
            }
            else
            {
                // 记录这个表达式
                Operand* result = getDefinedOperand(inst);
                if (result)
                {
                    exprMap[signature] = result;
                }
            }
        }
        
        // 删除被标记的指令
        if (!toDelete.empty())
        {
            auto newEnd = std::remove_if(block->insts.begin(), block->insts.end(),
                                         [this](Instruction* inst) {
                                             return std::find(toDelete.begin(), toDelete.end(), inst) != toDelete.end();
                                         });
            block->insts.erase(newEnd, block->insts.end());
        }
        
        return modified;
    }

    bool CSEPass::isCSECandidate(Instruction* inst) const
    {
        if (!inst || hasSideEffect(inst))
        {
            return false;
        }
        
        // 支持的运算类型
        switch (inst->opcode)
        {
            // 算术运算
            case Operator::ADD:
            case Operator::SUB:
            case Operator::MUL:
            case Operator::DIV:
            case Operator::MOD:
            case Operator::FADD:
            case Operator::FSUB:
            case Operator::FMUL:
            case Operator::FDIV:
            // 位运算
            case Operator::BITAND:
            case Operator::BITXOR:
            case Operator::SHL:
            case Operator::ASHR:
            case Operator::LSHR:
            // 比较运算
            case Operator::ICMP:
            case Operator::FCMP:
            // 类型转换
            case Operator::ZEXT:
            case Operator::FPTOSI:
            case Operator::SITOFP:
                return true;
            default:
                return false;
        }
    }

    bool CSEPass::hasSideEffect(Instruction* inst) const
    {
        if (!inst)
        {
            return true;
        }
        
        //不对下面这些指令进行CSE
        switch (inst->opcode)
        {
            case Operator::LOAD:
            case Operator::STORE:
            case Operator::CALL:
            case Operator::ALLOCA:
            case Operator::BR_COND:
            case Operator::BR_UNCOND:
            case Operator::RET:
            case Operator::PHI:
                return true;
            default:
                return false;
        }
    }

    std::string CSEPass::getExpressionSignature(Instruction* inst) const
    {
        if (!inst)
        {
            return "";
        }
        
        std::ostringstream oss;
        
        // 操作码
        oss << static_cast<int>(inst->opcode);
        
        // 根据指令类型生成签名，支持交换律
        if (auto* arith = dynamic_cast<ArithmeticInst*>(inst))
        {
            oss << ":" << static_cast<int>(arith->dt);
            
            // 判断运算符是否满足交换律
            bool isCommutative = false;
            switch (inst->opcode)
            {
                case Operator::ADD:
                case Operator::MUL:
                case Operator::FADD:
                case Operator::FMUL:
                case Operator::BITAND:
                case Operator::BITXOR:
                    isCommutative = true;
                    break;
                default:
                    isCommutative = false;
                    break;
            }
            
            std::string lhsStr = arith->lhs ? arith->lhs->toString() : "null";
            std::string rhsStr = arith->rhs ? arith->rhs->toString() : "null";
            
            if (isCommutative)
            {
                // 对于满足交换律的运算符，按字典序排序操作数
                if (lhsStr > rhsStr)
                {
                    std::swap(lhsStr, rhsStr);
                }
            }
            
            oss << ":" << lhsStr << ":" << rhsStr;
        }
        else if (auto* icmp = dynamic_cast<IcmpInst*>(inst))
        {
            oss << ":" << static_cast<int>(icmp->dt);
            
            std::string lhsStr = icmp->lhs ? icmp->lhs->toString() : "null";
            std::string rhsStr = icmp->rhs ? icmp->rhs->toString() : "null";

            // 规范化：如果交换了操作数，则同时翻转比较条件，保证语义等价
            ICmpOp cond = icmp->cond;
            if (lhsStr > rhsStr)
            {
                std::swap(lhsStr, rhsStr);
                switch (cond)
                {
                    case ICmpOp::EQ: break;
                    case ICmpOp::NE: break;
                    case ICmpOp::UGT: cond = ICmpOp::ULT; break;
                    case ICmpOp::UGE: cond = ICmpOp::ULE; break;
                    case ICmpOp::ULT: cond = ICmpOp::UGT; break;
                    case ICmpOp::ULE: cond = ICmpOp::UGE; break;
                    case ICmpOp::SGT: cond = ICmpOp::SLT; break;
                    case ICmpOp::SGE: cond = ICmpOp::SLE; break;
                    case ICmpOp::SLT: cond = ICmpOp::SGT; break;
                    case ICmpOp::SLE: cond = ICmpOp::SGE; break;
                }
            }

            oss << ":" << static_cast<int>(cond);
            oss << ":" << lhsStr << ":" << rhsStr;
        }
        else if (auto* fcmp = dynamic_cast<FcmpInst*>(inst))
        {
            oss << ":" << static_cast<int>(fcmp->dt);
            
            std::string lhsStr = fcmp->lhs ? fcmp->lhs->toString() : "null";
            std::string rhsStr = fcmp->rhs ? fcmp->rhs->toString() : "null";

            // 规范化：如果交换了操作数，则同时翻转比较条件，保证语义等价
            FCmpOp cond = fcmp->cond;
            if (lhsStr > rhsStr)
            {
                std::swap(lhsStr, rhsStr);
                switch (cond)
                {
                    case FCmpOp::OEQ: break;
                    case FCmpOp::ONE: break;
                    case FCmpOp::ORD: break;
                    case FCmpOp::UEQ: break;
                    case FCmpOp::UNE: break;
                    case FCmpOp::UNO: break;

                    case FCmpOp::OGT: cond = FCmpOp::OLT; break;
                    case FCmpOp::OGE: cond = FCmpOp::OLE; break;
                    case FCmpOp::OLT: cond = FCmpOp::OGT; break;
                    case FCmpOp::OLE: cond = FCmpOp::OGE; break;

                    case FCmpOp::UGT: cond = FCmpOp::ULT; break;
                    case FCmpOp::UGE: cond = FCmpOp::ULE; break;
                    case FCmpOp::ULT: cond = FCmpOp::UGT; break;
                    case FCmpOp::ULE: cond = FCmpOp::UGE; break;
                }
            }

            oss << ":" << static_cast<int>(cond);
            oss << ":" << lhsStr << ":" << rhsStr;
        }
        else if (auto* zext = dynamic_cast<ZextInst*>(inst))
        {
            oss << ":" << static_cast<int>(zext->from);
            oss << ":" << static_cast<int>(zext->to);
            oss << ":" << (zext->src ? zext->src->toString() : "null");
        }
        else if (auto* fptosi = dynamic_cast<FP2SIInst*>(inst))
        {
            oss << ":" << (fptosi->src ? fptosi->src->toString() : "null");
        }
        else if (auto* sitofp = dynamic_cast<SI2FPInst*>(inst))
        {
            oss << ":" << (sitofp->src ? sitofp->src->toString() : "null");
        }
        else
        {
            // 不支持的指令类型
            return "";
        }
        
        return oss.str();
    }

    Operand* CSEPass::getDefinedOperand(Instruction* inst) const
    {
        if (!inst)
        {
            return nullptr;
        }
        
        if (auto* arith = dynamic_cast<ArithmeticInst*>(inst))
        {
            return arith->res;
        }
        else if (auto* icmp = dynamic_cast<IcmpInst*>(inst))
        {
            return icmp->res;
        }
        else if (auto* fcmp = dynamic_cast<FcmpInst*>(inst))
        {
            return fcmp->res;
        }
        else if (auto* zext = dynamic_cast<ZextInst*>(inst))
        {
            return zext->dest;
        }
        else if (auto* fptosi = dynamic_cast<FP2SIInst*>(inst))
        {
            return fptosi->dest;
        }
        else if (auto* sitofp = dynamic_cast<SI2FPInst*>(inst))
        {
            return sitofp->dest;
        }
        
        return nullptr;
    }

    void CSEPass::replaceUses(Operand* oldOp, Operand* newOp)
    {
        if (!oldOp || !newOp || !currentFunc)
        {
            return;
        }
        
        // 遍历当前函数内的所有指令，替换对oldOp的使用
        for (auto& [bid, blk] : cfg->id2block)
        {
            (void)bid;
            for (auto* inst : blk->insts)
            {
                // 算术指令
                if (auto* arith = dynamic_cast<ArithmeticInst*>(inst))
                {
                    if (arith->lhs == oldOp) arith->lhs = newOp;
                    if (arith->rhs == oldOp) arith->rhs = newOp;
                }
                // 比较指令
                else if (auto* icmp = dynamic_cast<IcmpInst*>(inst))
                {
                    if (icmp->lhs == oldOp) icmp->lhs = newOp;
                    if (icmp->rhs == oldOp) icmp->rhs = newOp;
                }
                else if (auto* fcmp = dynamic_cast<FcmpInst*>(inst))
                {
                    if (fcmp->lhs == oldOp) fcmp->lhs = newOp;
                    if (fcmp->rhs == oldOp) fcmp->rhs = newOp;
                }
                // Store指令
                else if (auto* store = dynamic_cast<StoreInst*>(inst))
                {
                    if (store->val == oldOp) store->val = newOp;
                    if (store->ptr == oldOp) store->ptr = newOp;
                }
                // Load指令
                else if (auto* load = dynamic_cast<LoadInst*>(inst))
                {
                    if (load->ptr == oldOp) load->ptr = newOp;
                }
                // 分支指令
                else if (auto* br = dynamic_cast<BrCondInst*>(inst))
                {
                    if (br->cond == oldOp) br->cond = newOp;
                }
                // 返回指令
                else if (auto* ret = dynamic_cast<RetInst*>(inst))
                {
                    if (ret->res == oldOp) ret->res = newOp;
                }
                // Call指令
                else if (auto* call = dynamic_cast<CallInst*>(inst))
                {
                    for (auto& arg : call->args)
                    {
                        if (arg.second == oldOp) arg.second = newOp;
                    }
                }
                // Phi指令
                else if (auto* phi = dynamic_cast<PhiInst*>(inst))
                {
                    for (auto& [label, val] : phi->incomingVals)
                    {
                        (void)label;
                        if (val == oldOp) val = newOp;
                    }
                }
                // GEP指令
                else if (auto* gep = dynamic_cast<GEPInst*>(inst))
                {
                    if (gep->basePtr == oldOp) gep->basePtr = newOp;
                    for (auto& idx : gep->idxs)
                    {
                        if (idx == oldOp) idx = newOp;
                    }
                }
                // 类型转换指令
                else if (auto* zext = dynamic_cast<ZextInst*>(inst))
                {
                    if (zext->src == oldOp) zext->src = newOp;
                }
                else if (auto* fptosi = dynamic_cast<FP2SIInst*>(inst))
                {
                    if (fptosi->src == oldOp) fptosi->src = newOp;
                }
                else if (auto* sitofp = dynamic_cast<SI2FPInst*>(inst))
                {
                    if (sitofp->src == oldOp) sitofp->src = newOp;
                }
            }
        }
    }

    void CSEPass::markForDeletion(Instruction* inst)
    {
        if (inst)
        {
            toDelete.push_back(inst);
        }
    }

}  // namespace ME

