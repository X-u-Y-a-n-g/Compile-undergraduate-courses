#include <middleend/pass/analysis/loop_analysis.h>
#include <middleend/pass/analysis/analysis_manager.h>
#include <deque>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace ME::Analysis
{
    namespace
    {
        // 辅助函数：检查节点dom是否支配节点node
        bool dominates(size_t dom, size_t node, const std::vector<int>& immDom)
        {
            if (dom == node) return true;
            if (node >= immDom.size()) return false;

            std::unordered_set<size_t> visited;
            size_t                     cur = node;
            while (cur < immDom.size())
            {
                size_t idom = immDom[cur];
                if (idom == cur) break;
                if (visited.count(cur)) break;
                visited.insert(cur);
                cur = idom;
                if (cur == dom) return true;
            }
            return false;
        }
    }  // namespace

    // 构建循环信息
    void LoopInfo::build(CFG& cfg, DomInfo& domInfo)
    {
        loops.clear();

        const auto& immDom = domInfo.getImmDom();
        if (immDom.empty()) return;

        std::unordered_map<size_t, size_t> headerIndex;

        for (auto& [blockId, block] : cfg.id2block)
        {
            (void)block;
            for (size_t succ : cfg.G_id[blockId])
            {
                if (!dominates(succ, blockId, immDom)) continue;

                Loop loop;
                loop.header = succ;
                loop.blocks.insert(succ);
                loop.blocks.insert(blockId);
                loop.latches.insert(blockId);

                std::deque<size_t> worklist;
                worklist.push_back(blockId);

                while (!worklist.empty())
                {
                    size_t cur = worklist.front();
                    worklist.pop_front();

                    for (size_t pred : cfg.invG_id[cur])
                    {
                        if (loop.blocks.count(pred)) continue;
                        if (!dominates(succ, pred, immDom)) continue;

                        loop.blocks.insert(pred);
                        worklist.push_back(pred);
                    }
                }

                // 寻找循环的preheader（循环头唯一的不在循环内的前驱）
                size_t preheader = std::numeric_limits<size_t>::max();
                for (size_t pred : cfg.invG_id[succ])
                {
                    if (loop.blocks.count(pred)) continue;
                    if (preheader == std::numeric_limits<size_t>::max())
                        preheader = pred;
                    else
                    {
                        preheader = std::numeric_limits<size_t>::max();
                        break;
                    }
                }
                loop.preheader = preheader;

                // 处理嵌套循环：如果同一个循环头已有记录，则合并循环信息
                if (headerIndex.count(succ))
                {
                    auto& existing = loops[headerIndex[succ]];
                    existing.blocks.insert(loop.blocks.begin(), loop.blocks.end());
                    existing.latches.insert(loop.latches.begin(), loop.latches.end());
                    // 更新preheader：如果已有的无效则用新的，如果都有效但不相同则设为无效
                    if (existing.preheader == std::numeric_limits<size_t>::max())
                        existing.preheader = loop.preheader;
                    else if (existing.preheader != loop.preheader)
                        existing.preheader = std::numeric_limits<size_t>::max();
                }
                else
                {
                    headerIndex[succ] = loops.size();
                    loops.push_back(std::move(loop));
                }
            }
        }
    }

    template <>
    LoopInfo* Manager::get<LoopInfo>(Function& func)
    {
        if (auto* cached = getCached<LoopInfo>(func)) return cached;

        auto* cfg  = get<CFG>(func);
        auto* dom  = get<DomInfo>(func);
        auto* info = new LoopInfo();
        info->build(*cfg, *dom);
        cache<LoopInfo>(func, info);
        return info;
    }
}  // namespace ME::Analysis
