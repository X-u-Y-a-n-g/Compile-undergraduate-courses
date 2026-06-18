#include <backend/ra/linear_scan.h>
#include <backend/mir/m_function.h>
#include <backend/mir/m_instruction.h>
#include <backend/mir/m_block.h>
#include <backend/mir/m_defs.h>
#include <backend/target/target_reg_info.h>
#include <backend/target/target_instr_adapter.h>
#include <backend/common/cfg.h>
#include <backend/common/cfg_builder.h>
#include <utils/dynamic_bitset.h>
#include <debug.h>

#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <algorithm>

namespace BE::RA
{
    /*
     * 线性扫描寄存器分配（Linear Scan）教学版说明
     *
     * 目标：将每个虚拟寄存器（vreg）的活跃区间映射到目标机的物理寄存器或栈槽（溢出）。
     *
     * 核心步骤（整数/浮点分开执行，流程相同）：
     * 1) 指令线性化与编号：为函数内所有指令分配全局顺序号，记录每个基本块的 [start, end) 区间，
     *    同时收集调用点（callPoints），用于偏好分配被调用者保存寄存器（callee-saved）。
     * 2) 构建 USE/DEF：枚举每条指令的使用与定义寄存器，聚合到基本块级的 USE/DEF 集合。
     * 3) 活跃性分析：在 CFG 上迭代 IN/OUT，满足 IN = USE ∪ (OUT − DEF) 直至收敛。
     * 4) 活跃区间构建：按基本块从后向前，根据 IN/OUT 与指令次序，累积每个 vreg 的若干 [start, end) 段并合并。
     * 5) 标记跨调用：若区间与任意调用点重叠（交叉），标记 crossesCall=true，以便后续优先使用被调用者保存寄存器。
     * 6) 线性扫描分配：将区间按起点排序，维护活动集合 active；到达新区间时先移除已过期区间，然后
     *    尝试选择空闲物理寄存器；若无空闲则选择一个区间溢出（常见启发：溢出“结束点更远”的区间）。
     * 7) 重写 MIR：对未分配物理寄存器的 use/def，在指令前/后插入 reload/spill，并用临时物理寄存器替换操作数。
     *
     * 提示：
     * - 通过 TargetInstrAdapter 提供的接口完成目标无关的指令读写。
     * - TargetRegInfo 提供了可分配寄存器集合、被调用者保存寄存器、保留寄存器等信息。
     */
    namespace
    {
        struct Segment
        {
            int start;
            int end;
            Segment(int s = 0, int e = 0) : start(s), end(e) {}
        };
        struct Interval
        {
            BE::Register         vreg;
            std::vector<Segment> segs;
            bool                 crossesCall = false;

            void addSegment(int s, int e)
            {
                if (s >= e) return;
                segs.emplace_back(s, e);
            }
            void merge() { 
                // TODO("考虑如何合并区间"); }
                if (segs.empty()) return;
                std::sort(segs.begin(), segs.end(), [](const Segment& a, const Segment& b) {
                    if (a.start != b.start) return a.start < b.start;
                    return a.end < b.end;
                });
                std::vector<Segment> merged;
                merged.push_back(segs.front());
                for (size_t i = 1; i < segs.size(); ++i)
                {
                    auto& last = merged.back();
                    if (segs[i].start <= last.end)
                        last.end = std::max(last.end, segs[i].end);
                    else
                        merged.push_back(segs[i]);
                }
                segs.swap(merged);
            }
        };

        struct IntervalOrder
        {
            bool operator()(const Interval* a, const Interval* b) const { 
                // TODO("实现 IntervalOrder 的比较"); }
                if (a->segs.empty() || b->segs.empty()) return a < b;
                if (a->segs[0].start != b->segs[0].start) return a->segs[0].start < b->segs[0].start;
                return a->segs.back().end < b->segs.back().end;
            }
        };
    }  // namespace

    static std::vector<int> buildAllocatableInt(const BE::Targeting::TargetRegInfo& ri)
    {
        // TODO("收集可分配的 GPR 集合");
        std::vector<int> regs = ri.intRegs();
        const auto&      reserved = ri.reservedRegs();
        const auto&      argRegs = ri.intArgRegs();  // 参数寄存器也不分配
        regs.erase(std::remove_if(regs.begin(), regs.end(),
                           [&](int r) { 
                               return std::find(reserved.begin(), reserved.end(), r) != reserved.end() ||
                                      std::find(argRegs.begin(), argRegs.end(), r) != argRegs.end();
                           }),
            regs.end());
        return regs;
    }
    static std::vector<int> buildAllocatableFloat(const BE::Targeting::TargetRegInfo& ri)
    {
        // TODO("收集可分配的 FPR 集合");
        std::vector<int> regs = ri.floatRegs();
        const auto&      reserved = ri.reservedRegs();
        const auto&      argRegs = ri.floatArgRegs();  // 参数寄存器也不分配
        regs.erase(std::remove_if(regs.begin(), regs.end(),
                           [&](int r) { 
                               return std::find(reserved.begin(), reserved.end(), r) != reserved.end() ||
                                      std::find(argRegs.begin(), argRegs.end(), r) != argRegs.end();
                           }),
            regs.end());
        return regs;
    }

    void LinearScanRA::allocateFunction(BE::Function& func, const BE::Targeting::TargetRegInfo& regInfo)
    {
        ASSERT(BE::Targeting::g_adapter && "TargetInstrAdapter is not set");

        std::map<BE::Block*, std::pair<int, int>>                                   blockRange;
        std::vector<std::pair<BE::Block*, std::deque<BE::MInstruction*>::iterator>> id2iter;
        std::set<int>                                                               callPoints;
        int                                                                         ins_id = 0;
        for (auto& [bid, block] : func.blocks)
        {
            int start = ins_id;
            for (auto it = block->insts.begin(); it != block->insts.end(); ++it, ++ins_id)
            {
                id2iter.emplace_back(block, it);
                if (BE::Targeting::g_adapter->isCall(*it)) callPoints.insert(ins_id);
            }
            blockRange[block] = {start, ins_id};
        }

        std::map<BE::Block*, std::set<BE::Register>> USE, DEF;
        for (auto& [bid, block] : func.blocks)
        {
            std::set<BE::Register> use, def;
            for (auto it = block->insts.begin(); it != block->insts.end(); ++it)
            {
                std::vector<BE::Register> uses, defs;
                BE::Targeting::g_adapter->enumUses(*it, uses);
                BE::Targeting::g_adapter->enumDefs(*it, defs);
                for (auto& d : defs)
                    if (!def.count(d)) def.insert(d);
                for (auto& u : uses)
                    if (!def.count(u)) use.insert(u);
            }
            USE[block] = std::move(use);
            DEF[block] = std::move(def);
        }

        // ============================================================================
        // 构建 CFG 后继关系
        // ============================================================================
        // 作用：搭建活跃性数据流的图结构。
        // 如何做：可直接用 MIR::CFGBuilder 生成 CFG，再转换为 succs 映射。
        BE::MIR::CFG*                                 cfg = nullptr;
        std::map<BE::Block*, std::vector<BE::Block*>> succs;
        // TODO("RA: 构建 CFG 并获取后继关系");
        {
            BE::MIR::CFGBuilder builder(BE::Targeting::g_adapter);
            cfg = builder.buildCFGForFunction(&func);
            if (cfg)
            {
                for (auto& [bid, block] : func.blocks)
                {
                    if (bid < cfg->graph.size())
                        succs[block] = cfg->graph[bid];
                    else
                        succs[block] = {};
                }
            }
        }

        // ============================================================================
        // 活跃性分析（IN/OUT）
        // ============================================================================
        // IN[b] = USE[b] ∪ (OUT[b] − DEF[b])，OUT[b] = ⋃ IN[s]，其中 s ∈ succs[b]
        // 迭代执行上述操作直到不变为止
        std::map<BE::Block*, std::set<BE::Register>> IN, OUT;
        bool                                         changed = true;
        while (changed)
        {
            changed = false;
            for (auto& [bid, block] : func.blocks)
            {
                std::set<BE::Register> newOUT;
                for (auto* s : succs[block])
                {
                    auto it = IN.find(s);
                    if (it != IN.end()) newOUT.insert(it->second.begin(), it->second.end());
                }
                std::set<BE::Register> newIN = USE[block];

                for (auto& r : newOUT)
                    if (!DEF[block].count(r)) newIN.insert(r);

                if (!(newOUT != OUT[block] || newIN != IN[block])) continue;

                OUT[block] = std::move(newOUT);
                IN[block]  = std::move(newIN);
                changed    = true;
            }
        }

        delete cfg;

        // ============================================================================
        // 构建活跃区间（Intervals）
        // ============================================================================
        // 作用：得到每个 vreg 的若干 [start,end) 段并合并（interval.merge()）。
        // 如何做：对每个基本块，反向遍历其指令序列，根据 IN/OUT/uses/defs 更新段的开始/结束。
        // TODO("RA: 构建活跃区间");
        std::map<BE::Register, Interval> vreg2Interval;
        for (auto& [bid, block] : func.blocks)
        {
            auto [start, end] = blockRange[block];
            std::set<BE::Register>      live;
            std::map<BE::Register, int> liveEnd;
            for (auto& r : OUT[block])
            {
                if (!r.isVreg) continue;
                live.insert(r);
                liveEnd[r] = end;
            }

            for (int idx = end - 1; idx >= start; --idx)
            {
                auto* inst = *id2iter[idx].second;
                std::vector<BE::Register> uses, defs;
                BE::Targeting::g_adapter->enumUses(inst, uses);
                BE::Targeting::g_adapter->enumDefs(inst, defs);

                // Add uses into the live set and set their current end if first seen.
                for (auto& u : uses)
                {
                    if (!u.isVreg) continue;
                    if (!live.count(u))
                    {
                        live.insert(u);
                        liveEnd[u] = idx + 1;
                    }
                }
                
                // Defs start a segment up to their current live end.
                for (auto& d : defs)
                {
                    if (!d.isVreg) continue;
                    int endPos = liveEnd.count(d) ? liveEnd[d] : (idx + 1);
                    auto& itv  = vreg2Interval[d];
                    itv.vreg   = d;
                    itv.addSegment(idx, endPos);
                    live.erase(d);
                    liveEnd.erase(d);
                }

                // All currently live values extend through this instruction.
                for (auto& r : live)
                    liveEnd[r] = std::max(liveEnd[r], idx + 1);
            }

            // Values still live at block entry span from block start to their last end.
            for (auto& r : live)
            {
                auto& itv = vreg2Interval[r];
                itv.vreg  = r;
                int endPos = liveEnd.count(r) ? liveEnd[r] : end;
                itv.addSegment(start, endPos);
            }
        }
        std::vector<Interval*> intervals;
        intervals.reserve(vreg2Interval.size());
        for (auto& [_, itv] : vreg2Interval)
        {
            itv.merge();
            for (int cp : callPoints)
            {
                for (auto& seg : itv.segs)
                {
                    if (cp >= seg.start && cp < seg.end)
                    {
                        itv.crossesCall = true;
                        break;
                    }
                }
                if (itv.crossesCall) break;
            }
            intervals.push_back(&itv);
        }
        std::sort(intervals.begin(), intervals.end(), IntervalOrder());

        // ============================================================================
        // 识别参数寄存器使用的危险区域
        // ============================================================================
        // 作用：找出以下两种情况，在这些位置参数寄存器"活跃"，不应被分配给其他虚拟寄存器：
        // 1. 函数入口块中从参数物理寄存器（a0-a7/fa0-fa7）复制到虚拟寄存器
        // 2. 函数调用前向参数寄存器复制参数值的序列
        std::set<int> prologueArgCopyPositions;
        std::set<int> argIntRegs = {10, 11, 12, 13, 14, 15, 16, 17};    // a0-a7
        std::set<int> argFloatRegs = {42, 43, 44, 45, 46, 47, 48, 49};  // fa0-fa7
        
        // 1. 识别函数入口的参数复制
        BE::Block* entryBlock = nullptr;
        if (func.blocks.count(0))
            entryBlock = func.blocks[0];
        else if (!func.blocks.empty())
            entryBlock = func.blocks.begin()->second;
        
        if (entryBlock)
        {
            auto it = blockRange.find(entryBlock);
            if (it != blockRange.end())
            {
                int entryStart = it->second.first;
                int entryEnd   = it->second.second;
                
                // 扫描入口块的前面若干条指令，识别参数复制模式
                for (int pos = entryStart; pos < entryEnd && pos < entryStart + 50; ++pos)
                {
                    if (pos >= static_cast<int>(id2iter.size())) break;
                    auto* inst = *id2iter[pos].second;
                    
                    std::vector<BE::Register> uses, defs;
                    BE::Targeting::g_adapter->enumUses(inst, uses);
                    BE::Targeting::g_adapter->enumDefs(inst, defs);
                    
                    // 检测是否为 "vreg ← phys_arg_reg" 或 "phys_arg_reg ← something" 模式
                    bool isArgRelated = false;
                    for (auto& u : uses)
                    {
                        if (!u.isVreg && u.dt)
                        {
                            int rid = static_cast<int>(u.rId);
                            if (argIntRegs.count(rid) || argFloatRegs.count(rid))
                            {
                                isArgRelated = true;
                                break;
                            }
                        }
                    }
                    for (auto& d : defs)
                    {
                        if (!d.isVreg && d.dt)
                        {
                            int rid = static_cast<int>(d.rId);
                            if (argIntRegs.count(rid) || argFloatRegs.count(rid))
                            {
                                isArgRelated = true;
                                break;
                            }
                        }
                    }
                    
                    if (isArgRelated)
                    {
                        prologueArgCopyPositions.insert(pos);
                    }
                }
            }
        }
        
        // 2. 识别所有函数调用前的参数准备序列
        for (int pos = 0; pos < static_cast<int>(id2iter.size()); ++pos)
        {
            auto* inst = *id2iter[pos].second;
            if (BE::Targeting::g_adapter->isCall(inst))
            {
                // 这是一个 call 指令，向前扫描找参数准备指令
                // 参数准备通常是连续的 move 到 a0-a7/fa0-fa7
                for (int backPos = pos - 1; backPos >= 0 && backPos >= pos - 20; --backPos)
                {
                    auto* prevInst = *id2iter[backPos].second;
                    std::vector<BE::Register> uses, defs;
                    BE::Targeting::g_adapter->enumUses(prevInst, uses);
                    BE::Targeting::g_adapter->enumDefs(prevInst, defs);
                    
                    // 检查是否向参数寄存器写入
                    bool isParamPrep = false;
                    for (auto& d : defs)
                    {
                        if (!d.isVreg && d.dt)
                        {
                            int rid = static_cast<int>(d.rId);
                            if (argIntRegs.count(rid) || argFloatRegs.count(rid))
                            {
                                isParamPrep = true;
                                break;
                            }
                        }
                    }
                    
                    if (isParamPrep)
                    {
                        prologueArgCopyPositions.insert(backPos);
                    }
                    else
                    {
                        // 遇到非参数准备指令，停止向前扫描
                        // 但如果是栈操作（sw 参数到栈），继续
                        bool isStackStore = false;
                        BE::Targeting::g_adapter->enumDefs(prevInst, defs);
                        if (defs.empty())  // store 指令通常没有 def
                        {
                            // 可能是 store，先假设继续
                            isStackStore = true;
                        }
                        if (!isStackStore) break;
                    }
                }
            }
        }

        // ============================================================================
        // 线性扫描主循环
        // ============================================================================
        // 作用：按区间起点排序；进入新区间前，先从活动集合 active 移除"已结束"的区间；
        // 然后尝试分配空闲物理寄存器；若无可用，执行溢出策略（如"溢出结束点更远"的区间）。
        auto allIntRegs   = buildAllocatableInt(regInfo);
        auto allFloatRegs = buildAllocatableFloat(regInfo);
        
        std::set<int> calleeIntSet(regInfo.calleeSavedIntRegs().begin(), regInfo.calleeSavedIntRegs().end());
        std::set<int> calleeFloatSet(regInfo.calleeSavedFloatRegs().begin(), regInfo.calleeSavedFloatRegs().end());

        std::vector<int> callerIntRegs, callerFloatRegs, calleeIntRegs, calleeFloatRegs;
        for (int r : allIntRegs)
        {
            if (calleeIntSet.count(r))
                calleeIntRegs.push_back(r);
            else
                callerIntRegs.push_back(r);
        }
        for (int r : allFloatRegs)
        {
            if (calleeFloatSet.count(r))
                calleeFloatRegs.push_back(r);
            else
                callerFloatRegs.push_back(r);
        }
        // TODO("RA: 实现 active 维护、空闲物理寄存器选择/冲突检测、溢出策略与记录（assignedPhys / spillFrameIndex）");
        std::map<BE::Register, BE::Register> assignedPhys;
        std::map<BE::Register, int>          spillFI;
        std::vector<Interval*>               activeInt, activeFloat;
        std::set<int>                        usedCalleeInt, usedCalleeFloat;
        auto                                 allocSpillSlot = [&](const BE::Register& r) {
            int width = 8;
            if (r.dt) width = std::max(4, r.dt->getDataWidth());
            int align = width >= 8 ? 8 : 4;
            return func.frameInfo.createSpillSlot(width, align);
        };

        auto intervalEnd = [](const Interval* itv) { return itv->segs.empty() ? 0 : itv->segs.back().end; };
        auto intervalStart = [](const Interval* itv) { return itv->segs.empty() ? 0 : itv->segs.front().start; };

        auto isCalleeReg = [&](int regId, bool isFloat) -> bool {
            return isFloat ? calleeFloatSet.count(regId) > 0 : calleeIntSet.count(regId) > 0;
        };

        auto assignedRegId = [&](Interval* itv) -> int {
            auto it = assignedPhys.find(itv->vreg);
            if (it == assignedPhys.end()) return -1;
            return static_cast<int>(it->second.rId);
        };

        auto releaseReg = [&](int regId, bool isFloat) {
            if (regId < 0) return;
            if (isCalleeReg(regId, isFloat))
            {
                (isFloat ? calleeFloatRegs : calleeIntRegs).push_back(regId);
            }
            else
            {
                (isFloat ? callerFloatRegs : callerIntRegs).push_back(regId);
            }
        };

        auto expireOld = [&](Interval* cur, std::vector<Interval*>& active, bool isFloat) {
            while (!active.empty() && intervalEnd(active.front()) <= intervalStart(cur))
            {
                Interval* iv = active.front();
                active.erase(active.begin());
                auto it = assignedPhys.find(iv->vreg);
                if (it != assignedPhys.end())
                {
                    releaseReg(static_cast<int>(it->second.rId), isFloat);
                }
            }
        };

        auto insertActive = [&](Interval* itv, std::vector<Interval*>& active) {
            int end = intervalEnd(itv);
            auto pos =
                std::lower_bound(active.begin(), active.end(), end, [&](Interval* a, int v) { return intervalEnd(a) < v; });
            active.insert(pos, itv);
        };

        auto allocReg = [&](Interval* cur) {
            bool isFloat       = (cur->vreg.dt == BE::F32 || cur->vreg.dt == BE::F64);
            auto& active       = isFloat ? activeFloat : activeInt;
            auto& callerPool   = isFloat ? callerFloatRegs : callerIntRegs;
            auto& calleePool   = isFloat ? calleeFloatRegs : calleeIntRegs;
            auto& usedCallee   = isFloat ? usedCalleeFloat : usedCalleeInt;

            expireOld(cur, active, isFloat);

            // 检查当前区间的起始位置是否在参数复制序列中
            int curStart = intervalStart(cur);
            bool isInArgCopySequence = prologueArgCopyPositions.count(curStart) > 0;

            auto popPool = [&](std::vector<int>& pool) -> int {
                if (pool.empty()) return -1;
                int v = pool.back();
                pool.pop_back();
                return v;
            };
            
            // 从池中弹出寄存器，但避免使用参数寄存器（如果在参数复制序列中）
            auto popPoolAvoidArgRegs = [&](std::vector<int>& pool) -> int {
                if (!isInArgCopySequence) return popPool(pool);
                
                // 在参数复制序列中，需要避免使用参数寄存器
                std::set<int>& argRegs = isFloat ? argFloatRegs : argIntRegs;
                
                for (int i = static_cast<int>(pool.size()) - 1; i >= 0; --i)
                {
                    if (argRegs.count(pool[i]) == 0)
                    {
                        // 找到一个非参数寄存器
                        int r = pool[i];
                        pool.erase(pool.begin() + i);
                        return r;
                    }
                }
                // 如果所有可用寄存器都是参数寄存器，只能溢出
                return -1;
            };

            auto assignReg = [&](int phys) {
                assignedPhys[cur->vreg] = BE::Register(phys, cur->vreg.dt, false);
                if (isCalleeReg(phys, isFloat)) usedCallee.insert(phys);
                insertActive(cur, active);
            };

            auto spillVictim = [&](Interval* victim) -> int {
                int phys = assignedRegId(victim);
                assignedPhys.erase(victim->vreg);
                spillFI[victim->vreg] = allocSpillSlot(victim->vreg);
                return phys;
            };

            auto findSpillCandidate = [&](bool needCallee) -> Interval* {
                for (auto it = active.rbegin(); it != active.rend(); ++it)
                {
                    int phys = assignedRegId(*it);
                    if (needCallee && !isCalleeReg(phys, isFloat)) continue;
                    return *it;
                }
                if (needCallee) return nullptr;
                return active.empty() ? nullptr : active.back();
            };

            if (cur->crossesCall)
            {
                int phys = popPoolAvoidArgRegs(calleePool);
                if (phys >= 0)
                {
                    assignReg(phys);
                    return;
                }

                Interval* victim = findSpillCandidate(true);
                if (victim && intervalEnd(victim) > intervalEnd(cur))
                {
                    auto pos = std::find(active.begin(), active.end(), victim);
                    if (pos != active.end()) active.erase(pos);
                    int stolen = spillVictim(victim);
                    if (stolen >= 0)
                        assignReg(stolen);
                    else
                        spillFI[cur->vreg] = allocSpillSlot(cur->vreg);
                }
                else
                {
                    spillFI[cur->vreg] = allocSpillSlot(cur->vreg);
                }
                return;
            }

            int phys = popPoolAvoidArgRegs(callerPool);
            if (phys >= 0)
            {
                assignReg(phys);
                return;
            }
            phys = popPoolAvoidArgRegs(calleePool);
            if (phys >= 0)
            {
                assignReg(phys);
                return;
            }

            Interval* victim = findSpillCandidate(false);
            if (victim && intervalEnd(victim) > intervalEnd(cur))
            {
                auto pos = std::find(active.begin(), active.end(), victim);
                if (pos != active.end()) active.erase(pos);
                int stolen = spillVictim(victim);
                if (stolen >= 0)
                    assignReg(stolen);
                else
                    spillFI[cur->vreg] = allocSpillSlot(cur->vreg);
            }
            else
            {
                spillFI[cur->vreg] = allocSpillSlot(cur->vreg);
            }
        };

        for (auto* itv : intervals) allocReg(itv);

        // 已经分配给活跃区间的物理寄存器不能再被当作 spill/reload 的临时寄存器使用，
        // 否则在重写阶段插入的 FILoad/FIStore 可能覆盖仍然存活的值，导致运算数变成同一个寄存器。
        std::set<int> occupiedInt, occupiedFloat;
        for (auto& [_, phys] : assignedPhys)
        {
            if (phys.dt == BE::F32 || phys.dt == BE::F64)
                occupiedFloat.insert(static_cast<int>(phys.rId));
            else
                occupiedInt.insert(static_cast<int>(phys.rId));
        }
        // 同样把已经标记需要保存的被调用者保存寄存器排除掉
        occupiedInt.insert(usedCalleeInt.begin(), usedCalleeInt.end());
        occupiedFloat.insert(usedCalleeFloat.begin(), usedCalleeFloat.end());

        auto prunePool = [](std::vector<int>& pool, const std::set<int>& occupied) {
            pool.erase(std::remove_if(pool.begin(),
                            pool.end(),
                            [&](int r) { return occupied.count(r) > 0; }),
                pool.end());
        };
        prunePool(callerIntRegs, occupiedInt);
        prunePool(calleeIntRegs, occupiedInt);
        prunePool(callerFloatRegs, occupiedFloat);
        prunePool(calleeFloatRegs, occupiedFloat);

        // Dedicated scratch regs (must be reserved in TargetRegInfo so they are never allocated to intervals).
        // RV64: t0/t1/t2 and ft0/ft1/ft2
        std::vector<int> scratchIntRegs   = {5, 6, 7};
        std::vector<int> scratchFloatRegs = {32, 33, 34};
        size_t           scratchIntIdx    = 0;
        size_t           scratchFloatIdx  = 0;

        // ============================================================================
        // 重写 MIR（插入 reload/spill，替换 use/def）
        // ============================================================================
        // 作用：将未分配物理寄存器的 use/def 改写为使用 scratch + FILoad/FIStore（由 Adapter 注入）。
        // 如何做：
        // - 对每条指令枚举 uses：若该 vreg 分配了物理寄存器，则直接替换；
        //   否则在指令前插入 reload 到一个 scratch，然后用 scratch 替换 use。
        // - 对每条指令枚举 defs：若分配了物理寄存器则直接替换；
        //   否则先将 def 写到一个 scratch，再在指令后插入 spill 到对应 FI。
        // TODO("RA: 调用 Adapter 的接口改写指令");
        auto pickScratch = [&](BE::DataType* dt) {
            bool isFloat = (dt == BE::F32 || dt == BE::F64);
            auto& caller = isFloat ? callerFloatRegs : callerIntRegs;
            auto& callee = isFloat ? calleeFloatRegs : calleeIntRegs;
            auto& used   = isFloat ? usedCalleeFloat : usedCalleeInt;

            auto pop = [&](std::vector<int>& pool) -> int {
                if (pool.empty()) return -1;
                int r = pool.back();
                pool.pop_back();
                return r;
            };

            int choice = pop(caller);
            if (choice >= 0) return BE::Register(choice, dt, false);

            choice = pop(callee);
            if (choice >= 0)
            {
                used.insert(choice);
                return BE::Register(choice, dt, false);
            }

            // 极端情况下（池都空），使用 dedicated scratch 寄存器轮转，保证同一条指令内多个 spill/reload
            // 至少不会退化到“全部用同一个寄存器”。
            if (isFloat)
            {
                int r = scratchFloatRegs[scratchFloatIdx++ % scratchFloatRegs.size()];
                used.insert(r);
                return BE::Register(r, dt, false);
            }
            else
            {
                int r = scratchIntRegs[scratchIntIdx++ % scratchIntRegs.size()];
                used.insert(r);
                return BE::Register(r, dt, false);
            }
        };

        for (auto& [bid, block] : func.blocks)
        {
            std::deque<BE::MInstruction*> rebuilt;
            for (auto* inst : block->insts)
            {
                std::vector<BE::Register> uses, defs;
                BE::Targeting::g_adapter->enumUses(inst, uses);
                BE::Targeting::g_adapter->enumDefs(inst, defs);

                std::vector<BE::MInstruction*> prefix, suffix;

                for (auto& u : uses)
                {
                    if (!u.isVreg) continue;
                    auto pa = assignedPhys.find(u);
                    if (pa != assignedPhys.end())
                    {
                        BE::Targeting::g_adapter->replaceUse(inst, u, pa->second);
                    }
                    else
                    {
                        auto fiIt = spillFI.find(u);
                        if (fiIt == spillFI.end())
                        {
                            // 该虚拟寄存器此前未分配物理寄存器，懒创建spill槽
                            fiIt = spillFI.emplace(u, allocSpillSlot(u)).first;
                        }
                        int      fi      = fiIt->second;
                        Register scratch = pickScratch(u.dt);
                        prefix.push_back(new BE::FILoadInst(scratch, fi));
                        BE::Targeting::g_adapter->replaceUse(inst, u, scratch);
                    }
                }

                for (auto& d : defs)
                {
                    if (!d.isVreg) continue;
                    auto pa = assignedPhys.find(d);
                    if (pa != assignedPhys.end())
                    {
                        BE::Targeting::g_adapter->replaceDef(inst, d, pa->second);
                    }
                    else
                    {
                        auto fiIt = spillFI.find(d);
                        if (fiIt == spillFI.end())
                        {
                            // 首次遇到未分配phys reg的def，直接分配spill槽
                            fiIt = spillFI.emplace(d, allocSpillSlot(d)).first;
                        }
                        int      fi      = fiIt->second;
                        Register scratch = pickScratch(d.dt);
                        BE::Targeting::g_adapter->replaceDef(inst, d, scratch);
                        suffix.push_back(new BE::FIStoreInst(scratch, fi));
                    }
                }
            
                rebuilt.insert(rebuilt.end(), prefix.begin(), prefix.end());
                rebuilt.push_back(inst);
                rebuilt.insert(rebuilt.end(), suffix.begin(), suffix.end());
            }
            block->insts.swap(rebuilt);
        }

        std::map<int, int> calleeSaveFI;
        for (int r : usedCalleeInt) calleeSaveFI[r] = func.frameInfo.createSpillSlot(8);
        for (int r : usedCalleeFloat) calleeSaveFI[r] = func.frameInfo.createSpillSlot(8);

        auto physRegForId = [](int regId) {
            BE::DataType* dt = regId < 32 ? BE::I64 : BE::F64;
            return BE::Register(regId, dt, false);
        };

        auto insertSaveInEntry = [&]() {
            if (calleeSaveFI.empty()) return;
            BE::Block* entry = nullptr;
            if (func.blocks.count(0))
                entry = func.blocks[0];
            else if (!func.blocks.empty())
                entry = func.blocks.begin()->second;
            if (!entry) return;

            size_t insertIdx = 0;
            int    spId      = regInfo.spRegId();
            bool   found     = false;
            size_t idx       = 0;
            for (auto* inst : entry->insts)
            {
                std::vector<BE::Register> uses, defs;
                BE::Targeting::g_adapter->enumUses(inst, uses);
                BE::Targeting::g_adapter->enumDefs(inst, defs);
                bool adjustSp = false;
                for (auto& d : defs)
                {
                    if (!d.isVreg && static_cast<int>(d.rId) == spId)
                    {
                        if (std::any_of(uses.begin(), uses.end(), [&](const BE::Register& r) {
                                return !r.isVreg && static_cast<int>(r.rId) == spId;
                            }))
                        {
                            adjustSp = true;
                            break;
                        }
                    }
                }
                if (adjustSp)
                {
                    insertIdx = std::min(idx + static_cast<size_t>(3), entry->insts.size());
                    found     = true;
                    break;
                }
                ++idx;
            }

            std::deque<BE::MInstruction*> rebuilt;
            idx = 0;
            for (auto* inst : entry->insts)
            {
                if (!found && idx == 0)
                {
                    for (auto& [regId, fi] : calleeSaveFI)
                        rebuilt.push_back(new BE::FIStoreInst(physRegForId(regId), fi));
                }
                if (found && idx == insertIdx)
                {
                    for (auto& [regId, fi] : calleeSaveFI)
                        rebuilt.push_back(new BE::FIStoreInst(physRegForId(regId), fi));
                }
                rebuilt.push_back(inst);
                ++idx;
            }
            if (found && insertIdx >= entry->insts.size())
            {
                for (auto& [regId, fi] : calleeSaveFI)
                    rebuilt.push_back(new BE::FIStoreInst(physRegForId(regId), fi));
            }
            entry->insts.swap(rebuilt);
        };

        auto insertRestoreBeforeReturn = [&]() {
            if (calleeSaveFI.empty()) return;
            for (auto& [bid, block] : func.blocks)
            {
                std::deque<BE::MInstruction*> rebuilt;
                for (auto* inst : block->insts)
                {
                    if (BE::Targeting::g_adapter->isReturn(inst))
                    {
                        for (auto& [regId, fi] : calleeSaveFI)
                            rebuilt.push_back(new BE::FILoadInst(physRegForId(regId), fi));
                    }
                    rebuilt.push_back(inst);
                }
                block->insts.swap(rebuilt);
            }
        };

        insertSaveInEntry();
        insertRestoreBeforeReturn();
    }
}  // namespace BE::RA
