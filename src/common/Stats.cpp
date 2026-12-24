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
    return result;
}
long long requestCountToday() {
    return AccountPool::instance().usageCountToday();
}
} // namespace stats
