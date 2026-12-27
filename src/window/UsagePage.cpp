#include "window/WindowController.h"
#include "ui/Dpi.h"
#include <algorithm>

namespace ui {
using namespace visual;

void WindowController::loadUsagePage(bool forcePaint) {
    if (!pageUsage_) return;
    int height = logicalHeight(pageUsage_);
    bool hasMore = false;
    auto rows = AccountPool::instance().usagePage(0, AccountPool::kUsageHistoryLimit, hasMore);
    bool empty = rows.empty();
    // 定时刷新只比较实际显示的数据，未变化时不触碰窗口或无效区。
    bool rowsChanged = empty != usageEmpty_ || rows.size() != usageRows_.size() ||
        !std::equal(rows.begin(), rows.end(), usageRows_.begin(),
            [](const UsageRecord& a, const UsageRecord& b) {
                return a.ts == b.ts && a.model == b.model && a.endpoint == b.endpoint &&
                    a.in == b.in && a.out == b.out && a.cache == b.cache &&
                    a.creditsKnown == b.creditsKnown && a.creditsDelta == b.creditsDelta &&
                    a.merged == b.merged && a.ms == b.ms && a.ttftMs == b.ttftMs &&
                    a.reasoningEffort == b.reasoningEffort;
            });
    if (!forcePaint && !rowsChanged) return;
    usageRows_ = std::move(rows);
    usageEmpty_ = empty;
    const int maxScroll = std::max(0, static_cast<int>(usageRows_.size()) - usageVisibleRows(height));
    usageScroll_ = std::clamp(usageScroll_, 0, maxScroll);
    if (usageDragging_ && maxScroll == 0) SendMessageW(pageUsage_, WM_CANCELMODE, 0, 0);
    InvalidateRect(pageUsage_, nullptr, FALSE);
}

void WindowController::layoutUsagePage() {
    loadUsagePage();
}

void WindowController::scrollUsageTo(int position) {
    const int maxScroll = std::max(0, static_cast<int>(usageRows_.size()) - usageVisibleRows(logicalHeight(pageUsage_)));
    const int next = std::clamp(position, 0, maxScroll);
    if (next == usageScroll_) return;
    usageScroll_ = next;
    InvalidateRect(pageUsage_, nullptr, FALSE);
}

void WindowController::createUsageControls() {
}

} // namespace ui
