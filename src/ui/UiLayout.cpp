#include "ui/UiLayout.h"
#include "ui/UiControls.h"
#include <algorithm>
namespace ui::visual {
R editCtrl(R box) { return { box.x + FieldMetrics::editInsetX, box.y + FieldMetrics::editInsetY,
    box.w - 2 * FieldMetrics::editInsetX, FieldMetrics::editHeight }; }
R comboCtrl(R box, int dropH) { return { box.x, box.y, box.w, dropH }; }
int usageVisibleRows(int height) {
    return std::max(1, (height - 36 - kUsageTop) / kUsageRowH);
}
ListScrollbar listScrollbar(int width, int top, int bottom, int visible, int rowCount, int scroll) {
    ListScrollbar bar;
    bar.maxScroll = std::max(0, rowCount - visible);
    if (!bar.maxScroll) return bar;
    // 放在表格右侧留白，不挤压现有列宽；轨道只覆盖数据区。
    bar.track = {width - 20, top, 6, std::max(0, bottom - top)};
    const int thumbHeight = std::min(bar.track.h, std::max(28, MulDiv(bar.track.h, visible, rowCount)));
    const int offset = MulDiv(bar.track.h - thumbHeight, std::clamp(scroll, 0, bar.maxScroll), bar.maxScroll);
    bar.thumb = {bar.track.x, bar.track.y + offset, bar.track.w, thumbHeight};
    return bar;
}
ListScrollbar usageScrollbar(int width, int height, int rowCount, int scroll) {
    return listScrollbar(width, kUsageTop, height - 36, usageVisibleRows(height), rowCount, scroll);
}
int credVisibleRows(int height) {
    return std::clamp((height - 36 - kCredListTop) / kCredRowH, 1, CRED_PAGE_SIZE);
}
ListScrollbar credScrollbar(int width, int height, int rowCount, int scroll) {
    return listScrollbar(width, kCredListTop, height - 36, credVisibleRows(height), rowCount, scroll);
}
int modelVisibleRows(int height) {
    return std::clamp((height - 36 - kModelListTop) / kModelRowH, 1, MOD_PAGE_SIZE);
}
ListScrollbar modelScrollbar(int width, int height, int rowCount, int scroll) {
    return listScrollbar(width, kModelListTop, height - 36, modelVisibleRows(height), rowCount, scroll);
}

UsageCols usageColumns(int width) {
    static const double frac[6] = { 0.14, 0.21, 0.21, 0.14, 0.17, 0.13 };
    UsageCols c{};
    double acc = 32;
    for (int i = 0; i < 6; ++i) {
        c.x[i] = (int)acc;
        c.w[i] = (int)(frac[i] * (width - 64));
        acc += c.w[i];
    }
    return c;
}
R accountCard(int width) { return { 32, 72, width - 64, 224 }; }
R endpointCard(int width) { return { 32, 312, width - 64, 156 }; }
R modelSettingsCard(int width) { return { 32, 484, width - 64, 112 }; }
R baseUrlBox(int width) { return { 104, 358, width - 204, FieldMetrics::height }; }
R apiKeyBox(int width) { return { 104, 408, width - 356, FieldMetrics::height }; }
R portBox(int) { return { 156, 132, 100, FieldMetrics::height }; }
R hourBox(int) { return { 408, 416, 56, FieldMetrics::height }; }
R minuteBox(int) { return { 496, 416, 56, FieldMetrics::height }; }
}
