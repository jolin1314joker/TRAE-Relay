// Request counts share the usage record data source.
#include "common/Stats.h"
#include "accounts/AccountPool.h"
#include <algorithm>

namespace stats {
TodayUsage usageToday() {
    const TodayStats s = AccountPool::instance().usageStatsToday();
    TodayUsage result;
    result.requests = s.requests;
    result.tokens = s.tokens;
    result.inputTokens = s.inputTokens;
    result.outputTokens = s.outputTokens;
    result.cacheTokens = s.cacheTokens;
    result.creditsConsumed = s.creditsConsumed;
    if (s.inputTokens > 0)
        result.cacheHitRate = std::min(100.0, s.cacheTokens * 100.0 / s.inputTokens);
    if (s.ttftCount > 0)
        result.avgTtftMs = static_cast<int>(s.ttftSumMs / s.ttftCount);
    if (s.genOutTokens > 0 && s.genTimeMs > 0)
        result.avgTokPerSec = s.genOutTokens * 1000.0 / s.genTimeMs;
    if (s.hasLatest) {
        result.hasLatest = true;
        result.latestInTokens = s.latestIn;
        result.latestCacheTokens = s.latestCache;
        if (s.latestIn > 0)
            result.latestCacheHitRate = std::min(100.0, s.latestCache * 100.0 / s.latestIn);
        result.latestTtftMs = s.latestTtftMs;
        if (s.latestOut > 0 && s.latestMs > 0) {
            int genMs = (s.latestTtftMs > 0 && s.latestMs > s.latestTtftMs) ? (s.latestMs - s.latestTtftMs) : s.latestMs;
            if (genMs > 0) result.latestTokPerSec = s.latestOut * 1000.0 / genMs;
        }
    }
    return result;
}
long long requestCountToday() {
    return AccountPool::instance().usageCountToday();
}
} // namespace stats
