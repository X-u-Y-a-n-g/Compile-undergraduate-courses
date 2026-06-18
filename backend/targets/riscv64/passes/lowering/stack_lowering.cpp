#include <backend/targets/riscv64/passes/lowering/stack_lowering.h>
#include <backend/mir/m_function.h>
#include <backend/mir/m_instruction.h>
#include <backend/mir/m_defs.h>
#include <backend/targets/riscv64/rv64_defs.h>
#include <algorithm>
#include <backend/targets/riscv64/rv64_reg_info.h>
#include <iterator>
#include <set>
#include <map>

namespace BE::RV64::Passes::Lowering
{
    namespace
    {
        inline BE::RV64::Operator pickLoadOp(BE::DataType* dt)
        {
            if (dt == BE::F32) return BE::RV64::Operator::FLW;
            if (dt == BE::F64) return BE::RV64::Operator::FLD;
            if (dt == BE::I32) return BE::RV64::Operator::LW;
            return BE::RV64::Operator::LD;
        }
        inline BE::RV64::Operator pickStoreOp(BE::DataType* dt)
        {
            if (dt == BE::F32) return BE::RV64::Operator::FSW;
            if (dt == BE::F64) return BE::RV64::Operator::FSD;
            if (dt == BE::I32) return BE::RV64::Operator::SW;
            return BE::RV64::Operator::SD;
        }

        static bool isReturnInst(BE::RV64::Instr* inst)
        {
            return inst && inst->op == BE::RV64::Operator::JALR && inst->rd == BE::RV64::PR::x0 &&
                   inst->rs1 == BE::RV64::PR::ra && inst->imme == 0;
        }

        inline int align16(int v) { return (v + 15) & ~15; }
        inline bool imm12(int v) { return v >= -2048 && v <= 2047; }
    }  // namespace

    void StackLoweringPass::runOnModule(BE::Module& module)
    {
        for (auto* func : module.functions) lowerFunction(func);
    }

    void StackLoweringPass::lowerFunction(BE::Function* func) { 
        // TODO("实现 Stack Lowering"); }
        if (!func) return;

        BE::Targeting::RV64::RegInfo regInfo;
        const auto&                   calleeInt   = regInfo.calleeSavedIntRegs();
        const auto&                   calleeFloat = regInfo.calleeSavedFloatRegs();
        std::set<int>                 calleeIntSet(calleeInt.begin(), calleeInt.end());
        std::set<int>                 calleeFloatSet(calleeFloat.begin(), calleeFloat.end());

        bool             hasCall       = false;
        std::set<int>    usedCalleeInt = {static_cast<int>(BE::RV64::PR::fp.rId)};  // 默认保存 fp
        std::set<int>    usedCalleeFloat;
        std::map<int, int> calleeSaveFI;

        auto isCalleeSaved = [&](int rid, bool isFloat) {
            return isFloat ? calleeFloatSet.count(rid) > 0 : calleeIntSet.count(rid) > 0;
        };

        auto recordUse = [&](const BE::Register& r) {
            if (r.isVreg || !r.dt) return;
            bool isFloat = (r.dt == BE::F32 || r.dt == BE::F64);
            if (isCalleeSaved(static_cast<int>(r.rId), isFloat))
            {
                if (isFloat)
                    usedCalleeFloat.insert(static_cast<int>(r.rId));
                else
                    usedCalleeInt.insert(static_cast<int>(r.rId));
            }
        };

        auto pickAddrTmp = [&](const BE::Register& val) {
            if (val.dt && !val.isVreg && static_cast<int>(val.rId) == static_cast<int>(BE::RV64::PR::t3.rId))
                return BE::RV64::PR::t2;
            return BE::RV64::PR::t3;
        };

        // 扫描指令：找出被实际使用的 callee-saved，以及记录已有的 FI（若 RA 已经生成）。
        for (auto& [bid, block] : func->blocks)
        {
            for (auto it = block->insts.begin(); it != block->insts.end(); ++it)
            {
                if (auto* fiLoad = dynamic_cast<BE::FILoadInst*>(*it))
                {
                    recordUse(fiLoad->dest);
                    bool isFloat = (fiLoad->dest.dt == BE::F32 || fiLoad->dest.dt == BE::F64);
                    if (isCalleeSaved(static_cast<int>(fiLoad->dest.rId), isFloat) && !calleeSaveFI.count(fiLoad->dest.rId))
                        calleeSaveFI[fiLoad->dest.rId] = fiLoad->frameIndex;
                    continue;
                }
                if (auto* fiStore = dynamic_cast<BE::FIStoreInst*>(*it))
                {
                    recordUse(fiStore->src);
                    bool isFloat = (fiStore->src.dt == BE::F32 || fiStore->src.dt == BE::F64);
                    if (isCalleeSaved(static_cast<int>(fiStore->src.rId), isFloat) && !calleeSaveFI.count(fiStore->src.rId))
                        calleeSaveFI[fiStore->src.rId] = fiStore->frameIndex;
                    continue;
                }

                if (auto* inst = dynamic_cast<BE::RV64::Instr*>(*it))
                {
                    if (inst->op == BE::RV64::Operator::CALL) hasCall = true;
                    recordUse(inst->rd);
                    recordUse(inst->rs1);
                    recordUse(inst->rs2);
                }
            }
        }

        // 需要保存 ra（函数内有调用时）
        if (hasCall) usedCalleeInt.insert(regInfo.raRegId());

        // 为需要的寄存器分配槽位（若未在 RA 阶段生成）。
        auto ensureSlot = [&](int rid, bool isFloat) {
            if (calleeSaveFI.count(rid)) return;
            calleeSaveFI[rid] = func->frameInfo.createSpillSlot(8);
        };
        for (int r : usedCalleeInt) ensureSlot(r, false);
        for (int r : usedCalleeFloat) ensureSlot(r, true);

        // 重新计算偏移，得到最终 frame 大小与栈大小（含 outgoing args / spill / callee-saved）。
        func->frameInfo.calculateOffsets();
        int totalSize   = align16(func->frameInfo.getStackSize());
        func->stackSize  = totalSize;

        // 预先计算每个 callee-saved 的保存/恢复偏移（相对"已下调"后的 sp）。
        std::map<int, int> calleeSaveOffset;
        for (auto& [rid, fi] : calleeSaveFI)
        {
            int off = func->frameInfo.getSpillSlotOffset(fi);
            calleeSaveOffset[rid] = off;  // 先调 sp 后保存 -> 使用正偏移
        }

        // 清理入口里旧的序言（占位调整 / ra/fp 保存）。
        BE::Block* entry = nullptr;
        if (func->blocks.count(0))
            entry = func->blocks[0];
        else if (!func->blocks.empty())
            entry = func->blocks.begin()->second;

        if (entry)
        {
            auto& insts = entry->insts;
            for (auto it = insts.begin(); it != insts.end();)
            {
                auto* inst = dynamic_cast<BE::RV64::Instr*>(*it);
                bool  erase = false;
                if (inst)
                {
                    if (inst->op == BE::RV64::Operator::ADDI && inst->rd == BE::RV64::PR::sp && inst->rs1 == BE::RV64::PR::sp)
                        erase = true;
                    if (inst->op == BE::RV64::Operator::ADDI && inst->rd == BE::RV64::PR::fp && inst->rs1 == BE::RV64::PR::sp)
                        erase = true;
                    if (inst->op == BE::RV64::Operator::SD && inst->rs2 == BE::RV64::PR::sp &&
                        (inst->rs1 == BE::RV64::PR::ra || inst->rs1 == BE::RV64::PR::fp))
                        erase = true;
                }
                if (auto* fiStore = dynamic_cast<BE::FIStoreInst*>(*it))
                {
                    int rid = static_cast<int>(fiStore->src.rId);
                    if (calleeSaveOffset.count(rid) && fiStore->frameIndex == calleeSaveFI[rid]) erase = true;
                }

                if (erase)
                {
                    it = insts.erase(it);
                    continue;
                }
                ++it;
            }

            // 新的序言：先下调 sp，再保存所有需要的 callee-saved，最后设 fp。
            //
            // 重要：超过 a0-a7 的"入参栈参数"位于进入函数时的 old sp 上方 (old sp + 0/8/16...).
            // 而 prologue 会把 sp 下调 totalSize，且 fp 被设为 new sp。
            // 因此 old sp = fp + totalSize。
            //
            // 我们在这里用启发式把入口块里“首次从正偏移 off(sp) 读取且此前未写过该 off”的 load 视作 stack-arg load，
            // 并把它改写为从 (fp + totalSize + off) 读取，从而不需要占用额外 scratch 寄存器，也不会被 RA clobber。
            auto isLoadOp = [](BE::RV64::Operator op) {
                return op == BE::RV64::Operator::LW || op == BE::RV64::Operator::LD || op == BE::RV64::Operator::FLW ||
                       op == BE::RV64::Operator::FLD;
            };
            auto isStoreOp2 = [](BE::RV64::Operator op) {
                return op == BE::RV64::Operator::SW || op == BE::RV64::Operator::SD || op == BE::RV64::Operator::FSW ||
                       op == BE::RV64::Operator::FSD;
            };

            std::vector<BE::MInstruction*> prologue;

            auto emitSPAdd = [&](int delta) {
                if (delta == 0) return;
                if (imm12(delta))
                    prologue.push_back(
                        BE::RV64::createIInst(BE::RV64::Operator::ADDI, BE::RV64::PR::sp, BE::RV64::PR::sp, delta));
                else
                {
                    // sp = sp + delta (delta may be large)
                    prologue.push_back(BE::RV64::createUInst(BE::RV64::Operator::LI, BE::RV64::PR::t0, delta));
                    prologue.push_back(BE::RV64::createRInst(BE::RV64::Operator::ADD, BE::RV64::PR::sp, BE::RV64::PR::sp,
                        BE::RV64::PR::t0));
                }
            };

            auto emitMemAtSPOffset = [&](bool isStore, BE::RV64::Operator op, BE::Register reg, int offset) {
                BE::Register addrTmp = pickAddrTmp(reg);
                // When offset is out of 12-bit range, materialize address into t0:
                //   li t0, offset
                //   add t0, sp, t0
                //   ld/sd reg, 0(t0)
                if (imm12(offset))
                {
                    if (isStore)
                        prologue.push_back(BE::RV64::createSInst(op, reg, BE::RV64::PR::sp, offset));
                    else
                        prologue.push_back(BE::RV64::createIInst(op, reg, BE::RV64::PR::sp, offset));
                    return;
                }
                prologue.push_back(BE::RV64::createUInst(BE::RV64::Operator::LI, addrTmp, offset));
                prologue.push_back(
                    BE::RV64::createRInst(BE::RV64::Operator::ADD, addrTmp, BE::RV64::PR::sp, addrTmp));
                if (isStore)
                    prologue.push_back(BE::RV64::createSInst(op, reg, addrTmp, 0));
                else
                    prologue.push_back(BE::RV64::createIInst(op, reg, addrTmp, 0));
            };

            // 正确的 prologue 顺序：
            // 1. 先下调 sp
            // 2. 然后保存 callee-saved 寄存器（此时偏移量相对于调整后的 sp）
            // 3. 设置 fp
            emitSPAdd(-totalSize);
            for (auto& [rid, off] : calleeSaveOffset)
            {
                BE::Register reg(rid, rid < 32 ? BE::I64 : BE::F64, false);
                emitMemAtSPOffset(true, pickStoreOp(reg.dt), reg, off);
            }
            prologue.push_back(BE::RV64::createIInst(BE::RV64::Operator::ADDI, BE::RV64::PR::fp, BE::RV64::PR::sp, 0));
            entry->insts.insert(entry->insts.begin(), prologue.begin(), prologue.end());

            // Rewrite probable stack-arg loads after prologue insertion (fp is available now).
            // 策略：在 prologue 之后，扫描指令序列。
            // 1. 在遇到第一条 store 到栈帧内部（正偏移）之前，所有从 sp 正偏移加载的指令都是栈参数加载
            // 2. 之后的 load 需要检查是否之前被写过
            std::set<int> writtenPosOff;
            bool seenFirstStore = false;
            size_t prologueSize = prologue.size();
            size_t idx = 0;
            
            for (auto it = insts.begin(); it != insts.end(); ++it, ++idx)
            {
                auto* ri = dynamic_cast<BE::RV64::Instr*>(*it);
                if (!ri) continue;

                // 跳过 prologue 部分（已经插入的）
                if (idx < prologueSize) continue;

                // Track stores to new stack frame slots (positive offsets from sp).
                if (isStoreOp2(ri->op) && (ri->rs2 == BE::RV64::PR::sp) && ri->imme >= 0)
                {
                    writtenPosOff.insert(ri->imme);
                    seenFirstStore = true;
                }

                // 栈参数加载的识别：
                // - 在第一次 store 之前，所有正偏移的 load 都是栈参数
                // - 之后需要检查是否被写过
                bool isStackArgLoad = false;
                if (isLoadOp(ri->op) && (ri->rs1 == BE::RV64::PR::sp) && ri->imme >= 0)
                {
                    if (!seenFirstStore || !writtenPosOff.count(ri->imme))
                    {
                        isStackArgLoad = true;
                    }
                }

                if (isStackArgLoad)
                {
                    int newOff = ri->imme + totalSize;
                    // Expand if out of 12-bit range.
                    if (imm12(newOff))
                    {
                        ri->rs1  = BE::RV64::PR::fp;
                        ri->imme = newOff;
                    }
                    else
                    {
                        // t0 = fp + newOff; load rd, 0(t0)
                        std::vector<BE::MInstruction*> prefix;
                        prefix.push_back(BE::RV64::createUInst(BE::RV64::Operator::LI, BE::RV64::PR::t0, newOff));
                        prefix.push_back(BE::RV64::createRInst(
                            BE::RV64::Operator::ADD, BE::RV64::PR::t0, BE::RV64::PR::fp, BE::RV64::PR::t0));
                        ri->rs1  = BE::RV64::PR::t0;
                        ri->imme = 0;
                        it       = insts.insert(it, prefix.begin(), prefix.end());
                        std::advance(it, static_cast<long>(prefix.size()));
                        idx += prefix.size();
                    }
                }
            }
        }

        // Lower frame indices / spill slots，并删除旧的 callee-saved FI（已由新序言/尾声处理）。
        for (auto& [bid, block] : func->blocks)
        {
            auto& insts = block->insts;
            for (auto it = insts.begin(); it != insts.end();)
            {
                if (auto* fiLoad = dynamic_cast<BE::FILoadInst*>(*it))
                {
                    int rid = static_cast<int>(fiLoad->dest.rId);
                    if (calleeSaveOffset.count(rid) && calleeSaveFI[rid] == fiLoad->frameIndex)
                    {
                        it = insts.erase(it);
                        continue;
                    }
                    int off = func->frameInfo.getSpillSlotOffset(fiLoad->frameIndex);
                    std::vector<BE::MInstruction*> repl;
                    if (imm12(off))
                        repl.push_back(BE::RV64::createIInst(pickLoadOp(fiLoad->dest.dt), fiLoad->dest, BE::RV64::PR::sp, off));
                    else
                    {
                        BE::Register addrTmp = pickAddrTmp(fiLoad->dest);
                        repl.push_back(BE::RV64::createUInst(BE::RV64::Operator::LI, addrTmp, off));
                        repl.push_back(
                            BE::RV64::createRInst(BE::RV64::Operator::ADD, addrTmp, BE::RV64::PR::sp, addrTmp));
                        repl.push_back(BE::RV64::createIInst(pickLoadOp(fiLoad->dest.dt), fiLoad->dest, addrTmp, 0));
                    }
                    it      = insts.erase(it);
                    it      = insts.insert(it, repl.begin(), repl.end());
                    std::advance(it, static_cast<long>(repl.size()));
                    continue;
                }
                if (auto* fiStore = dynamic_cast<BE::FIStoreInst*>(*it))
                {
                    int rid = static_cast<int>(fiStore->src.rId);
                    if (calleeSaveOffset.count(rid) && calleeSaveFI[rid] == fiStore->frameIndex)
                    {
                        it = insts.erase(it);
                        continue;
                    }
                    int off = func->frameInfo.getSpillSlotOffset(fiStore->frameIndex);
                    std::vector<BE::MInstruction*> repl;
                    if (imm12(off))
                        repl.push_back(BE::RV64::createSInst(pickStoreOp(fiStore->src.dt), fiStore->src, BE::RV64::PR::sp, off));
                    else
                    {
                        BE::Register addrTmp = pickAddrTmp(fiStore->src);
                        repl.push_back(BE::RV64::createUInst(BE::RV64::Operator::LI, addrTmp, off));
                        repl.push_back(
                            BE::RV64::createRInst(BE::RV64::Operator::ADD, addrTmp, BE::RV64::PR::sp, addrTmp));
                        repl.push_back(BE::RV64::createSInst(pickStoreOp(fiStore->src.dt), fiStore->src, addrTmp, 0));
                    }
                    it       = insts.erase(it);
                    it       = insts.insert(it, repl.begin(), repl.end());
                    std::advance(it, static_cast<long>(repl.size()));
                    continue;
                }

                if (auto* inst = dynamic_cast<BE::RV64::Instr*>(*it))
                {
                    if (inst->use_ops && inst->fiop && inst->fiop->ot == BE::Operand::Type::FRAME_INDEX)
                    {
                        auto* fiOp   = static_cast<BE::FrameIndexOperand*>(inst->fiop);
                        int   offset = func->frameInfo.getObjectOffset(fiOp->frameIndex);
                        inst->imme    = offset;
                        inst->use_ops = false;
                        inst->fiop    = nullptr;

                        // If a memory instruction ends up with an out-of-range offset, expand:
                        //   li t0, offset
                        //   add t0, sp, t0
                        //   ld/sd ..., 0(t0)
                        auto isMemOp = [](BE::RV64::Operator op) {
                            return op == BE::RV64::Operator::LW || op == BE::RV64::Operator::LD || op == BE::RV64::Operator::FLW ||
                                   op == BE::RV64::Operator::FLD || op == BE::RV64::Operator::SW || op == BE::RV64::Operator::SD ||
                                   op == BE::RV64::Operator::FSW || op == BE::RV64::Operator::FSD;
                        };
                        auto isStoreOp = [](BE::RV64::Operator op) {
                            return op == BE::RV64::Operator::SW || op == BE::RV64::Operator::SD || op == BE::RV64::Operator::FSW ||
                                   op == BE::RV64::Operator::FSD;
                        };
                        if (isMemOp(inst->op) && !imm12(offset))
                        {
                            std::vector<BE::MInstruction*> prefix;
                            BE::Register addrTmp =
                                isStoreOp(inst->op) ? pickAddrTmp(inst->rs1) : pickAddrTmp(inst->rd);
                            prefix.push_back(BE::RV64::createUInst(BE::RV64::Operator::LI, addrTmp, offset));
                            prefix.push_back(
                                BE::RV64::createRInst(BE::RV64::Operator::ADD, addrTmp, BE::RV64::PR::sp, addrTmp));
                            if (isStoreOp(inst->op))
                                inst->rs2 = addrTmp;
                            else
                                inst->rs1 = addrTmp;
                            inst->imme = 0;

                            it = insts.insert(it, prefix.begin(), prefix.end());
                            std::advance(it, static_cast<long>(prefix.size() + 1));  // skip prefix + current inst
                            continue;
                        }
                    }

                    if (isReturnInst(inst))
                    {
                        // 清理旧的尾声片段（恢复 ra/fp 或调整 sp）。
                        auto retIt = it;
                        while (retIt != insts.begin())
                        {
                            auto prev = std::prev(retIt);
                            auto* pi  = dynamic_cast<BE::RV64::Instr*>(*prev);
                            if (!pi) break;
                            bool erase = false;
                            if (pi->op == BE::RV64::Operator::ADDI && pi->rd == BE::RV64::PR::sp && pi->rs1 == BE::RV64::PR::sp)
                                erase = true;
                            if (pi->op == BE::RV64::Operator::LD && pi->rs1 == BE::RV64::PR::sp &&
                                (pi->rd == BE::RV64::PR::ra || pi->rd == BE::RV64::PR::fp))
                                erase = true;
                            if (!erase) break;
                            retIt = insts.erase(prev);  // erase 返回值指向 return（或下一元素），保持 retIt 有效
                        }

                        std::vector<BE::MInstruction*> epilogue;
                        
                        // 正确的 epilogue 顺序：
                        // 1. 先恢复 callee-saved 寄存器（从调整后的栈位置）
                        // 2. 然后上调 sp（恢复栈指针）
                        for (auto rit = calleeSaveOffset.rbegin(); rit != calleeSaveOffset.rend(); ++rit)
                        {
                            int rid   = rit->first;
                            int off   = rit->second;
                            BE::Register reg(rid, rid < 32 ? BE::I64 : BE::F64, false);
                            if (imm12(off))
                                epilogue.push_back(BE::RV64::createIInst(pickLoadOp(reg.dt), reg, BE::RV64::PR::sp, off));
                            else
                            {
                                BE::Register addrTmp = pickAddrTmp(reg);
                                epilogue.push_back(BE::RV64::createUInst(BE::RV64::Operator::LI, addrTmp, off));
                                epilogue.push_back(BE::RV64::createRInst(BE::RV64::Operator::ADD, addrTmp,
                                    BE::RV64::PR::sp, addrTmp));
                                epilogue.push_back(BE::RV64::createIInst(pickLoadOp(reg.dt), reg, addrTmp, 0));
                            }
                        }
                        
                        if (totalSize)
                        {
                            if (imm12(totalSize))
                                epilogue.push_back(BE::RV64::createIInst(
                                    BE::RV64::Operator::ADDI, BE::RV64::PR::sp, BE::RV64::PR::sp, totalSize));
                            else
                            {
                                epilogue.push_back(BE::RV64::createUInst(BE::RV64::Operator::LI, BE::RV64::PR::t0, totalSize));
                                epilogue.push_back(BE::RV64::createRInst(BE::RV64::Operator::ADD, BE::RV64::PR::sp,
                                    BE::RV64::PR::sp, BE::RV64::PR::t0));
                            }
                        }
                        
                        // deque 在中间插入会使旧迭代器失效，使用返回值重新定位
                        auto insertPos = insts.insert(retIt, epilogue.begin(), epilogue.end());
                        std::advance(insertPos, static_cast<long>(epilogue.size() + 1));  // 跳过新尾声和 return
                        it = insertPos;
                        continue;
                    }
                }

                ++it;
            }
        }
    }
}  // namespace BE::RV64::Passes::Lowering
