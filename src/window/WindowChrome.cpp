#include "window/WindowController.h"
#include "Version.h"

namespace ui {
using namespace visual;

void WindowController::renderChrome(Canvas& dc, HWND hwnd) {
    int width = logicalWidth(hwnd);
    int height = logicalHeight(hwnd);
    dc.fill({0, 0, std::min(width, SIDEBAR_W), height}, C_INK);
    dc.line({float(SIDEBAR_W) - 0.5f, 0.f}, {float(SIDEBAR_W) - 0.5f, float(height)}, C_BORDER, 1.f);
    // 侧边栏顶部应用品牌区
    dc.nativeIcon(appIcon(), {20, 22, 28, 28});
    dc.text(L"Trae Relay", {56, 20, SIDEBAR_W - 68, 20}, FBrand, C_TEXT);
    dc.text(L"v" TRAERELAY_VERSION_W, {56, 39, SIDEBAR_W - 68, 16}, FSmall, C_MUTED);
}

} // namespace ui
