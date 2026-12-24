// Count persisted usage records for the current local day.
#pragma once
namespace stats {
struct TodayUsage {
    long long requests = 0;
    long long tokens = 0;
    long long inputTokens = 0;
    long long outputTokens = 0;
    long long cacheTokens = 0;
    double creditsConsumed = 0;
    double cacheHitRate = 0;   // 0..100
    int avgTtftMs = 0;         // 0 = 暂无数据
    double avgTokPerSec = 0;   // 0 = 暂无数据
    bool hasLatest = false;
    long long latestInTokens = 0;
    long long latestCacheTokens = 0;
    double latestCacheHitRate = 0;
    int latestTtftMs = 0;
    double latestTokPerSec = 0;
};
TodayUsage usageToday();
long long requestCountToday();
} // namespace stats
