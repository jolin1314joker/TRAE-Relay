#include "window/WindowController.h"
#include "app/Config.h"
#include <algorithm>
#include <windowsx.h>

namespace ui {
using namespace visual;

const char* WindowController::effortValue(Effort e) {
    return e == EffortLow ? "low" : e == EffortHigh ? "high" : "extra_high";
}

WindowController::Effort WindowController::effortFromId(int id) {
    return id == IDC_BTN_EFF0 ? EffortLow : id == IDC_BTN_EFF2 ? EffortXHigh : EffortHigh;
}

void WindowController::paintModelSettings(Canvas& dc, int width) {
    R card = modelSettingsCard(width);
    paintPanel(dc, card.x, card.y, card.w, card.h);
    paintGroupLabel(dc, 52, card.y + 16, L"Max 上下文模式");
    drawText(dc, L"开启后，支持 __max 档案的模型将自动启用 1M 长上下文；模型选择与思考强度由客户端控制。",
             { 52, card.y + 76, width - 104, 22 }, FSmall, C_MUTED, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
}

void WindowController::layoutModelSettings() {
    int width = logicalWidth(pageStatus_);
    R card = modelSettingsCard(width);
    place(pageStatus_, GetDlgItem(pageStatus_, IDC_CHK_MAX), { 52, card.y + 40, std::max(300, width - 104), 32 });
}

void WindowController::createModelControls() {
    makeControl(pageStatus_, L"启用 Max（上下文扩展至 1M）",
                WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_CHK_MAX);
    setChecked(IDC_CHK_MAX, Config::instance().defaultIsMaxMode != 0);
}

std::wstring WindowController::modelRateLabel(const RateView&) { return {}; }
std::string WindowController::selectedModelName() { return {}; }

bool WindowController::refreshModelSettings(HWND) {
    bool enabled = Config::instance().defaultIsMaxMode != 0;
    if (isChecked(IDC_CHK_MAX) != enabled) {
        setChecked(IDC_CHK_MAX, enabled);
        HWND chk = GetDlgItem(pageStatus_, IDC_CHK_MAX);
        if (chk) InvalidateRect(chk, nullptr, FALSE);
    }
    return false;
}

void WindowController::applyModelSettings(HWND) {
    auto& cfg = Config::instance();
    bool maxEnabled = isChecked(IDC_CHK_MAX);
    int flag = maxEnabled ? 1 : 0;
    cfg.defaultIsMaxMode = flag;
    // 同步已有单模型覆盖项，避免旧 config.json 中的残留值覆盖全局开关。
    for (auto& m : cfg.models) m.isMaxMode = flag;
    std::string error;
    if (!cfg.save(error)) {
        MessageBoxW(hwnd_, toWide(error).c_str(), L"保存失败", MB_OK | MB_ICONWARNING);
    }
    settings::set(makeCoreSettings(cfg));
}

bool WindowController::supportsEffort(const ModelCaps&, const std::string&) { return true; }
std::string WindowController::nativeEffortFor(Effort effort, const ModelCaps&) { return effortValue(effort); }

void WindowController::loadModelSelection(HWND) {
    setChecked(IDC_CHK_MAX, Config::instance().defaultIsMaxMode != 0);
    HWND chk = GetDlgItem(pageStatus_, IDC_CHK_MAX);
    if (chk) InvalidateRect(chk, nullptr, FALSE);
}

} // namespace ui
