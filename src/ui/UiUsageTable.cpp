#include "ui/UiUsageTable.h"
#include "ui/UiDrawing.h"
#include "ui/UiLayout.h"
#include <cctype>
#include <cmath>
#include <ctime>

namespace ui::visual {
// 千分位（token 数展示对齐 sub2 风格）
static std::wstring usageComma(long long v) {
    wchar_t raw[32]{};
    swprintf(raw, 32, L"%lld", v);
    std::wstring in = raw, out;
    int n = (int)in.size();
    for (int i = 0; i < n; ++i) {
        out.push_back(in[i]);
        int left = n - 1 - i;
        if (left > 0 && left % 3 == 0 && in[i] != '-') out.push_back(',');
    }
    return out;
}

// sub2api formatCacheTokens：≥1M→"X.XM"，≥1K→"X.XK"，其余千分位
static std::wstring usageCacheTokens(long long v) {
    wchar_t buf[32]{};
    if (v >= 1000000) {
        swprintf(buf, 32, L"%.1fM", v / 1000000.0);
        return buf;
    }
    if (v >= 1000) {
        swprintf(buf, 32, L"%.1fK", v / 1000.0);
        return buf;
    }
    return usageComma(v);
}

// 上下文 / 输出紧凑格式：≥1M→"X.XM"，≥10K→"X.XK"，其余千分位
static std::wstring usageCompactTok(long long v) {
    wchar_t buf[32]{};
    if (v >= 1000000) {
        swprintf(buf, 32, L"%.2fM", v / 1000000.0);
        return buf;
    }
    if (v >= 10000) {
        swprintf(buf, 32, L"%.1fK", v / 1000.0);
        return buf;
    }
    return usageComma(v);
}

static std::wstring usageDuration(int ms) {
    wchar_t buf[32]{};
    if (ms <= 0) return L"--";
    if (ms < 1000) {
        swprintf(buf, 32, L"%dms", ms);
        return buf;
    }
    if (ms < 60000) {
        swprintf(buf, 32, L"%.1fs", ms / 1000.0);
        return buf;
    }
    int totalSec = (ms + 500) / 1000;
    swprintf(buf, 32, L"%dm%02ds", totalSec / 60, totalSec % 60);
    return buf;
}

static std::wstring usageSpeed(long long out, int ms, int ttftMs) {
    if (out <= 0 || ms <= 0) return L"--";
    int genMs = (ttftMs > 0 && ms > ttftMs) ? (ms - ttftMs) : ms;
    if (genMs <= 0) return L"--";
    double tps = out * 1000.0 / genMs;
    wchar_t buf[32]{};
    swprintf(buf, 32, L"%.1f t/s", tps);
    return buf;
}

static std::wstring usageEffortLabel(const std::string& raw) {
    if (raw.empty()) return L"";
    std::string lv = raw;
    for (char& ch : lv) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (lv == "extra_high" || lv == "xhigh" || lv == "very_high" || lv == "max") return L"极高";
    if (lv == "high") return L"高";
    if (lv == "medium" || lv == "mid" || lv == "normal") return L"中";
    if (lv == "light" || lv == "low" || lv == "minimal") return L"低";
    if (lv == "off" || lv == "none") return L"关闭";
    return toWide(raw);
}

// TOKEN icons share Canvas geometry and rounded stroke rendering.
static void drawTokArrow(Canvas& canvas, int x, int y, int box, bool down, COLORREF color) {
    float k = box / 24.f;
    auto p = [&](float u, float v) { return Point{x + u * k, y + v * k}; };
    Point head[]{p(down ? 19.f : 5.f, down ? 14.f : 10.f), p(12, down ? 21.f : 3.f),
        p(down ? 5.f : 19.f, down ? 14.f : 10.f)};
    canvas.polyline(head, 3, color, 2 * k);
    canvas.line(p(12, 3), p(12, 21), color, 2 * k);
}
static void drawTokBox(Canvas& canvas, int x, int y, int box, COLORREF color) {
    float k = box / 24.f;
    auto point = [&](float u, float v) { return D2D1::Point2F(x + u * k, y + v * k); };
    ComPtr<ID2D1Factory> factory;
    canvas.target()->GetFactory(&factory);
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return;
    const float q = 2.f * .552284749f;
    auto begin = [&](float u, float v) { sink->BeginFigure(point(u, v), D2D1_FIGURE_BEGIN_HOLLOW); };
    auto line = [&](float u, float v) { sink->AddLine(point(u, v)); };
    auto curve = [&](float a, float b, float c, float d, float e, float f) {
        sink->AddBezier(D2D1::BezierSegment(point(a, b), point(c, d), point(e, f)));
    };
    auto end = [&] { sink->EndFigure(D2D1_FIGURE_END_OPEN); };
    begin(5, 8); line(19, 8); end();
    begin(5, 8); curve(5-q, 8, 3, 6+q, 3, 6); curve(3, 6-q, 5-q, 4, 5, 4);
    line(19, 4); curve(19+q, 4, 21, 6-q, 21, 6); curve(21, 6+q, 19+q, 8, 19, 8); end();
    begin(5, 8); line(5, 18); curve(5, 18+q, 7-q, 20, 7, 20); line(17, 20);
    curve(17+q, 20, 19, 18+q, 19, 18); line(19, 8); end();
    begin(10, 12); line(14, 12); end();
    if (FAILED(sink->Close())) return;
    ComPtr<ID2D1StrokeStyle> stroke;
    auto props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    factory->CreateStrokeStyle(props, nullptr, 0, &stroke);
    canvas.target()->DrawGeometry(path.Get(), canvas.brush(color), 2.5f * k, stroke.Get());
}
static void paintUsageRows(Canvas& dc, int width, int height, const UsageTableView& view) {
    if (view.empty) return;
    UsageCols cols = usageColumns(width);
    const int lineH = 18, gapV = 2;
    const int twoLineTopOffset = (kUsageRowH - (lineH * 2 + gapV)) / 2;
    const int iconD = 14, boxD = 12, gap1 = 4, gap2 = 8;
    auto drawTokText = [&](const std::wstring& t, int x, int y, FontId font, COLORREF color) {
        dc.text(t, {x, y, int(std::ceil(dc.textWidth(t, font))) + 2, lineH}, font, color);
    };
    auto drawCellLine = [&](const std::wstring& t, int ci, int cy, FontId font, COLORREF color) {
        dc.text(t, {cols.x[ci] + 4, cy, std::max(0, cols.w[ci] - 8), lineH}, font, color, {TextAlign::Center});
    };
    auto measure = [&](const std::wstring& t, FontId font) {
        return int(std::ceil(dc.textWidth(t, font)));
    };
    int visible = usageVisibleRows(height);
    for (int i = 0; i < visible; ++i) {
        int idx = view.scroll + i;
        if (idx >= (int)view.rows.size()) break;
        const UsageRecord& r = view.rows[idx];
        int y = kUsageTop + i * kUsageRowH;
        int line1 = y + twoLineTopOffset;
        int line2 = line1 + lineH + gapV;

        // Col 0: 时间（YYYY/MM/DD + HH:MM:SS）
        wchar_t dateBuf[24]{}, timeBuf[24]{};
        struct tm local {};
        time_t tsVal = r.ts;
        localtime_s(&local, &tsVal);
        wcsftime(dateBuf, 24, L"%Y/%m/%d", &local);
        wcsftime(timeBuf, 24, L"%H:%M:%S", &local);
        drawCellLine(dateBuf, 0, line1, FSmall, C_MUTED);
        drawCellLine(timeBuf, 0, line2, FUsage, C_TEXT);

        // Col 1: 模型 + 端点
        drawCellLine(toWide(r.model), 1, line1, FUsage, C_TEXT);
        drawCellLine(toWide(r.endpoint), 1, line2, FSmall, C_MUTED);

        // Col 2: 上下文 / 输出 + 未缓存输入
        std::wstring ctxStr = usageCompactTok(r.in);
        std::wstring outStr = usageCompactTok(r.out);
        int wCtx = measure(ctxStr, FUsage);
        int wOut = measure(outStr, FUsage);
        int row1W = iconD + gap1 + wCtx + gap2 + iconD + gap1 + wOut;
        int x0 = cols.x[2] + (cols.w[2] - row1W) / 2;
        drawTokArrow(dc, x0, line1 + (lineH - iconD) / 2, iconD, true, C_TOK_IN);
        drawTokText(ctxStr, x0 + iconD + gap1, line1, FUsage, C_TOK_NUM);
        int upX = x0 + iconD + gap1 + wCtx + gap2;
        drawTokArrow(dc, upX, line1 + (lineH - iconD) / 2, iconD, false, C_TOK_OUT);
        drawTokText(outStr, upX + iconD + gap1, line1, FUsage, C_TOK_NUM);
        long long uncached = std::max<long long>(0, r.in - r.cache);
        drawCellLine(L"未缓存 " + usageCompactTok(uncached), 2, line2, FSmall, C_MUTED);

        // Col 3: 缓存命中率 + 缓存 Token 数
        double hitRate = (r.in > 0) ? std::min(100.0, r.cache * 100.0 / r.in) : 0.0;
        wchar_t hitBuf[32]{};
        if (r.in > 0) swprintf(hitBuf, 32, L"%.1f%%", hitRate);
        else swprintf(hitBuf, 32, L"--");
        COLORREF cacheColor = r.cache > 0 ? C_TOK_CACHE : C_MUTED;
        drawCellLine(hitBuf, 3, line1, FUsage, cacheColor);
        std::wstring cacheStr = usageCacheTokens(r.cache);
        int wCache = measure(cacheStr, FSmall);
        int row2W = boxD + gap1 + wCache;
        int cx0 = cols.x[3] + (cols.w[3] - row2W) / 2;
        drawTokBox(dc, cx0, line2 + (lineH - boxD) / 2, boxD, r.cache > 0 ? C_TOK_BOX : C_MUTED);
        drawTokText(cacheStr, cx0 + boxD + gap1, line2, FSmall, cacheColor);

        // Col 4: 首字耗时 + Token 速度 · 总耗时
        drawCellLine(L"首字 " + usageDuration(r.ttftMs), 4, line1, FUsage, r.ttftMs > 0 ? C_TEXT : C_MUTED);
        std::wstring spdLine = usageSpeed(r.out, r.ms, r.ttftMs) + L" · " + usageDuration(r.ms);
        drawCellLine(spdLine, 4, line2, FSmall, C_MUTED);

        // Col 5: 积分消耗 + 思考强度
        wchar_t credits[48]{};
        if (r.creditsKnown) swprintf(credits, 48, L"%.2f", r.creditsDelta);
        else swprintf(credits, 48, r.enterprise ? L"—" : L"--");
        std::wstring effortLabel = usageEffortLabel(r.reasoningEffort);
        std::wstring subLine;
        if (r.merged && !effortLabel.empty()) subLine = effortLabel + L" · 合计";
        else if (r.merged) subLine = L"(并发合计)";
        else if (!effortLabel.empty()) subLine = L"思考 " + effortLabel;
        if (!subLine.empty()) {
            drawCellLine(credits, 5, line1, FUsage, r.creditsKnown ? C_ACCENT : C_MUTED);
            drawCellLine(subLine, 5, line2, FSmall, C_MUTED);
        } else {
            dc.text(credits, {cols.x[5] + 4, y, std::max(0, cols.w[5] - 8), kUsageRowH},
                    FUsage, r.creditsKnown ? C_ACCENT : C_MUTED, {TextAlign::Center});
        }
    }
}

void paintUsageTable(Canvas& dc, int width, int height, const UsageTableView& view) {
    paintPageHeader(dc, width, L"使用记录");
    paintPanel(dc, 32, 72, width - 64, height - 104);
    if (view.empty) {
        drawText(dc, L"暂无使用记录", { 32, 72, width - 64, height - 104 }, FBody,
                 C_MUTED, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        return;
    }
    UsageCols cols = usageColumns(width);
    const wchar_t* titles[6] = { L"时间", L"模型", L"上下文 / 输出", L"缓存命中", L"首字 / 速度", L"消耗" };
    for (int i = 0; i < 6; ++i) {
        R r{ cols.x[i], 88, cols.w[i], 28 };
        drawText(dc, titles[i], r, FLabel, C_MUTED,
                 DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    }
    drawDivider(dc, 48, 120, width - 48);
    int visible = usageVisibleRows(height);
    for (int i = 0; i < visible; ++i) {
        int idx = view.scroll + i;
        if (idx >= (int)view.rows.size()) break;
        int y = kUsageTop + i * kUsageRowH;
        if (idx % 2 == 1) {
            dc.fill({33, y - 2, width - 66, kUsageRowH}, C_ROW_STRIPE);
        }
        if (i > 0) drawDivider(dc, 48, y - 2, width - 48);
    }
    paintUsageRows(dc, width, height, view);
    const auto bar = usageScrollbar(width, height, static_cast<int>(view.rows.size()), view.scroll);
    if (bar.maxScroll > 0 && bar.track.h > 0) {
        dc.roundRect(bar.track, 4, C_BORDER);
        dc.roundRect(bar.thumb, 4, view.dragging ? C_ACCENT : C_BAR_MUTED);
    }
}


} // namespace ui::visual
