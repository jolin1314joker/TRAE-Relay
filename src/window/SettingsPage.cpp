#include "window/WindowController.h"
#include "app/AutoStart.h"
#include "app/Config.h"
#include "app/Service.h"
#include "common/Crypto.h"
#include "common/Log.h"
#include <algorithm>
#include <windowsx.h>

namespace ui {
using namespace visual;

void WindowController::paintSettingsPage(Canvas& dc, int width, int) {
    paintPageHeader(dc, width, L"偏好设置");
    paintPanel(dc, 32, 72, width - 64, 396);
    // —— 服务 ——
    paintGroupLabel(dc, 52, 96, L"服务");
    drawText(dc, L"监听端口", { 52, 132, 100, 36 }, FBody, C_TEXT,
             DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    paintField(dc, pageSettings_, IDC_ED_PORT);
    drawDivider(dc, 52, 184, width - 52);
    // —— 启动与托盘 ——
    paintGroupLabel(dc, 52, 200, L"启动与托盘");
    drawDivider(dc, 52, 366, width - 52);
    // —— 日志 ——
    paintGroupLabel(dc, 52, 382, L"日志");
}

void WindowController::layoutSettingsPage() {
    int width = logicalWidth(pageSettings_);
    placeField(pageSettings_, IDC_ED_PORT);
    place(pageSettings_, GetDlgItem(pageSettings_, IDC_CHK_LAN), { 326, 134, std::max(200, width - 380), 32 });
    place(pageSettings_, GetDlgItem(pageSettings_, IDC_CHK_AUTOSTART), { 52, 234, 240, 32 });
    place(pageSettings_, GetDlgItem(pageSettings_, IDC_CHK_STARTMIN), { 52, 276, 260, 32 });
    place(pageSettings_, GetDlgItem(pageSettings_, IDC_CHK_MINCLOSE), { 52, 318, 280, 32 });
    place(pageSettings_, GetDlgItem(pageSettings_, IDC_CHK_LOGGING), { 52, 416, 220, 32 });
}

void WindowController::createSettingsControls() {
    auto& cfg = Config::instance();
    makeControl(pageSettings_, L"", WS_VISIBLE | ES_NUMBER, IDC_ED_PORT);
    makeControl(pageSettings_, L"允许局域网访问",
                WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_CHK_LAN);
    makeControl(pageSettings_, L"开机自启动", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY,
                IDC_CHK_AUTOSTART);
    makeControl(pageSettings_, L"启动时最小化到托盘", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY,
                IDC_CHK_STARTMIN);
    makeControl(pageSettings_, L"关闭窗口时最小化到托盘", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY,
                IDC_CHK_MINCLOSE);
    makeControl(pageSettings_, L"开启日志", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY,
                IDC_CHK_LOGGING);
    wchar_t value[64]{};
    swprintf(value, 64, L"%d", cfg.servicePort);
    setControlText(GetDlgItem(pageSettings_, IDC_ED_PORT), value);
    setChecked(IDC_CHK_LAN, cfg.allowLan);
    setChecked(IDC_CHK_AUTOSTART, autostart::isEnabled());
    setChecked(IDC_CHK_STARTMIN, cfg.startMinimizedToTray);
    setChecked(IDC_CHK_MINCLOSE, cfg.minimizeToTrayOnClose);
    setChecked(IDC_CHK_LOGGING, cfg.loggingEnabled);
}

void WindowController::applySettingsInstant(HWND hwnd) {
    if (!pageSettings_ || applyingSettings_) return;
    applyingSettings_ = true;
    struct SavingScope { bool& active; ~SavingScope() { active = false; } } saving{applyingSettings_};
    auto& cfg = Config::instance();
    wchar_t value[64]{};
    GetWindowTextW(GetDlgItem(pageSettings_, IDC_ED_PORT), value, 64);
    int port = _wtoi(value);
    if (port <= 0 || port > 65535) {
        MessageBoxW(hwnd, L"端口必须在 1 到 65535 之间。", L"设置无效", MB_ICONERROR);
        swprintf(value, 64, L"%d", cfg.servicePort);
        setControlText(GetDlgItem(pageSettings_, IDC_ED_PORT), value);
        return;
    }
    bool listenerChanged = port != cfg.servicePort || isChecked(IDC_CHK_LAN) != cfg.allowLan;
    cfg.servicePort = port;
    cfg.allowLan = isChecked(IDC_CHK_LAN);
    if (cfg.allowLan && cfg.apiKey.empty()) cfg.apiKey = crypto::genApiKey();
    cfg.startMinimizedToTray = isChecked(IDC_CHK_STARTMIN);
    cfg.minimizeToTrayOnClose = isChecked(IDC_CHK_MINCLOSE);
    cfg.checkinEnabled = false;
    const bool previousLoggingEnabled = cfg.loggingEnabled;
    cfg.loggingEnabled = isChecked(IDC_CHK_LOGGING);
    bool wantAutostart = isChecked(IDC_CHK_AUTOSTART);
    std::string error;
    if (wantAutostart != autostart::isEnabled()) {
        if (!autostart::setEnabled(wantAutostart, error))
            MessageBoxA(hwnd, error.c_str(), "开机自启设置失败", MB_ICONERROR);
    }
    cfg.autoStart = autostart::isEnabled();
    if (!cfg.save(error)) {
        cfg.loggingEnabled = previousLoggingEnabled;
        setChecked(IDC_CHK_LOGGING, previousLoggingEnabled);
        InvalidateRect(GetDlgItem(pageSettings_, IDC_CHK_LOGGING), nullptr, FALSE);
        MessageBoxA(hwnd, error.c_str(), "保存失败", MB_ICONERROR);
        return;
    }
    logSetEnabled(cfg.loggingEnabled);
    // 配置已变：重推 core 设置快照（端口变化随后重启服务，其余字段热生效）
    settings::set(makeCoreSettings(cfg));
    if (listenerChanged && service::running()) {
        service::stop();
        if (!service::start(error)) MessageBoxA(hwnd, error.c_str(), "重启服务失败", MB_ICONERROR);
    }
    setControlText(GetDlgItem(pageStatus_, IDC_ED_APIKEY), toWide(cfg.apiKey).c_str());
    refreshStatusPage(hwnd);
    // 端口/endpoint 变化后顶带与状态页同步
    InvalidateRect(hwnd, nullptr, FALSE);
    InvalidateRect(pageStatus_, nullptr, FALSE);
}

} // namespace ui
