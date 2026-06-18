#ifndef __MIDDLEEND_PASS_ANALYSIS_LOOP_ANALYSIS_H__
#define __MIDDLEEND_PASS_ANALYSIS_LOOP_ANALYSIS_H__

#include <middleend/pass/analysis/analysis_manager.h>
#include <middleend/pass/analysis/cfg.h>
#include <middleend/pass/analysis/dominfo.h>
#include <set>
#include <unordered_set>
#include <vector>

namespace ME::Analysis
{
    struct Loop
    {
        size_t              header{static_cast<size_t>(-1)};
        size_t              preheader{static_cast<size_t>(-1)};
        std::set<size_t>    blocks;
        std::set<size_t>    latches;
    };

    class LoopInfo
    {
      public:
        static inline const size_t TID = getTID<LoopInfo>();

        std::vector<Loop> loops;

      public:
        void build(CFG& cfg, DomInfo& domInfo);
    };

    template <>
    LoopInfo* Manager::get<LoopInfo>(Function& func);
}  // namespace ME::Analysis

#endif  // __MIDDLEEND_PASS_ANALYSIS_LOOP_ANALYSIS_H__
