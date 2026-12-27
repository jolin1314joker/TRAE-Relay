#include "window/WindowController.h"
#include "app/Config.h"
#include "common/Stats.h"
#include "accounts/Saas.h"
#include "ui/Dpi.h"
#include <cctype>
#include <ctime>

namespace ui {
using namespace visual;

namespace {
std::wstring formatCreditsConsumed(double credits) {
    wchar_t text[64]{};
    swprintf(text, 64, L"%.2f", credits);
    return text;
}

std::wstring formatTokens(long long tokens) {
    if (tokens < 1000) {
        wchar_t text[64]{};
        swprintf(text, 64, L"%lld", tokens);
        return text;
    }
    double value = static_cast<double>(tokens) / 1000.0;
    const wchar_t* units[] = { L"K", L"M", L"B" };
    int unit = 0;
    while (unit < 2 && value >= 999.95) {
        value /= 1000.0;
        ++unit;
    }
    wchar_t text[64]{};
    swprintf(text, 64, unit == 0 ? L"%.1f%s" : L"%.2f%s", value, units[unit]);
    return text;
}

std::wstring formatDurationMs(int ms) {
    wchar_t text[64]{};
    if (ms <= 0) return L"--";
    if (ms < 1000) {
        swprintf(text, 64, L"%dms", ms);
        return text;
    }
    if (ms < 60000) {
        swprintf(text, 64, L"%.1fs", ms / 1000.0);
        return text;
    }
    int totalSec = (ms + 500) / 1000;
    swprintf(text, 64, L"%dm%02ds", totalSec / 60, totalSec % 60);
    return text;
}

std::wstring formatCurrentEffort(bool hasEffort, const std::string& raw, COLORREF& color) {
    if (!hasEffort) {
        color = C_MUTED;
        return L"--";
    }
    std::string lv = raw;
    for (char& ch : lv) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (lv.empty()) {
        color = C_MUTED;
        return L"默认";
    }
    if (lv == "extra_high" || lv == "xhigh" || lv == "very_high" || lv == "max") {
        color = C_ACCENT;
        return L"极高";
    }
    if (lv == "high") {
        color = C_TEXT;
        return L"高";
    }
    if (lv == "medium" || lv == "mid" || lv == "normal") {
        color = C_TEXT;
        return L"中";
    }
    if (lv == "light" || lv == "low" || lv == "minimal") {
        color = C_TEXT;
        return L"低";
    }
    color = C_TEXT;
    return toWide(raw);
}

int measureTextLogicalWidth(HWND hwnd, FontId fontId, const std::wstring& text) {
    HDC hdc = GetDC(hwnd);
    if (!hdc) return 80;
    HGDIOBJ old = SelectObject(hdc, ctrlFont(fontId));
    SIZE sz{};
    GetTextExtentPoint32W(hdc, text.c_str(), static_cast<int>(text.size()), &sz);
    SelectObject(hdc, old);
    ReleaseDC(hwnd, hdc);
    return MulDiv(sz.cx, 96, dpi::forWindow(hwnd));
}

void updateApiKeyControls(HWND page, bool allowAny) {
    for (int id : { IDC_ED_APIKEY, IDC_BTN_COPY, IDC_BTN_RESETKEY }) {
        HWND control = GetDlgItem(page, id);
        enableControl(control, !allowAny);
        InvalidateRect(control, nullptr, FALSE);
    }
    invalidateField(page, GetDlgItem(page, IDC_ED_APIKEY));
}
} // namespace

void WindowController::paintStatusPage(Canvas& dc, int width, int) {
    paintPageHeader(dc, width, L"运行总览");

    // —— 当前账号：状态 / 积分 / 今日 Token / 今日积分消耗 ——
    R acct = accountCard(width);
    paintPanel(dc, acct.x, acct.y, acct.w, acct.h);
    paintGroupLabel(dc, 52, 92, L"当前账号");
    auto& pool = AccountPool::instance();
    auto accounts = pool.accounts();
    if (accounts.empty()) {
        drawText(dc, L"未启用账号",
                 { 52, 124, width - 104, 30 }, FMetricSemibold, C_TEXT,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        drawText(dc, L"请在左侧「凭据管理」导入号商 TXT 账号、网页登录或加载本地凭据",
                 { 52, 168, width - 104, 26 }, FSmall, C_MUTED,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    } else {
        auto account = accounts.front();
        std::wstring nickname = toWide(credentials::displayName(*account));
        const bool enterprise = account->auth.isSaas();
        if (enterprise) nickname += L" · 企业 SaaS";
        if (nickname.empty()) nickname = L"未命名账号";
        const int nickMaxW = std::max(80, width - 440);
        drawText(dc, nickname, { 52, 118, nickMaxW, enterprise ? 26 : 32 }, FMetricSemibold, C_TEXT,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        // 状态移至当前账号名称右侧
        const bool queued = account->queued.load() > 0;
        const bool active = account->active.load() > 0;
        const wchar_t* stateText = queued ? L"排队中" : active ? L"请求中" : L"正常";
        COLORREF stateColor = queued ? C_QUEUED : active ? C_REQUEST : C_SUCCESS;
        const int nickW = std::min(nickMaxW, measureTextLogicalWidth(pageStatus_, FMetricSemibold, nickname));
        const int stateX = 52 + nickW + 16;
        const int stateMidY = enterprise ? 131 : 134;
        dc.ellipse({ stateX, stateMidY - 4, 8, 8 }, stateColor);
        drawText(dc, stateText, { stateX + 14, 118, 96, enterprise ? 26 : 32 }, FBody, stateColor,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        // 沿用四列间距，企业账号仅显示状态和今日 Token。
        const int columnWidth = (width - 104) / 4;
        const int valueWidth = columnWidth - 16;
        const int creditsX = 52 + columnWidth;
        const int tokensX = 52 + columnWidth * (enterprise ? 1 : 2);
        const int consumedX = 52 + columnWidth * 3;
        const auto today = stats::usageToday();
        paintGroupLabel(dc, 52, 162, L"今日总请求数");
        paintGroupLabel(dc, tokensX, 162, L"今日 Token");
        if (!enterprise) {
            paintGroupLabel(dc, creditsX, 162, L"积分");
            paintGroupLabel(dc, consumedX, 162, L"今日积分消耗");
        }
        wchar_t reqBuf[32]{};
        swprintf(reqBuf, 32, L"%lld", today.requests);
        drawText(dc, reqBuf, { 52, 180, valueWidth, 32 }, FMetricSemibold, C_TEXT,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        if (!enterprise) {
            double amount = account->credits.load();
            std::wstring credits = L"--";
            if (amount >= 0) {
                wchar_t buf[64]{};
                swprintf(buf, 64, L"%.2f", amount);
                credits = buf;
            }
            drawText(dc, credits, { creditsX, 180, valueWidth, 32 }, FMetricSemibold, C_TEXT,
                     DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            drawText(dc, formatCreditsConsumed(today.creditsConsumed),
                     { consumedX, 180, valueWidth, 32 }, FMetricSemibold, C_TEXT,
                     DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
        drawText(dc, formatTokens(today.tokens),
                 { tokensX, 180, valueWidth, 32 }, FMetricSemibold, C_TEXT,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);

        // 第二排（全部实时指标）：当前思考强度 / 实时缓存命中率 / 实时首字 / 实时速度
        drawDivider(dc, 52, 220, width - 52);
        const int r2LabelY = 232;
        const int r2ValueY = 250;
        const int x1 = 52 + columnWidth;
        const int x2 = 52 + columnWidth * 2;
        const int x3 = 52 + columnWidth * 3;
        paintGroupLabel(dc, 52, r2LabelY, L"当前思考强度");
        std::string curEffortRaw;
        const bool hasEffort = pool.latestEffort(curEffortRaw);
        COLORREF effortColor = C_MUTED;
        const std::wstring effortText = formatCurrentEffort(hasEffort, curEffortRaw, effortColor);
        drawText(dc, effortText, { 52, r2ValueY, valueWidth, 32 }, FMetricSemibold, effortColor,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        paintGroupLabel(dc, x1, r2LabelY, L"实时缓存命中率");
        wchar_t hitBuf[32]{};
        if (today.hasLatest && today.latestInTokens > 0) swprintf(hitBuf, 32, L"%.1f%%", today.latestCacheHitRate);
        else swprintf(hitBuf, 32, L"--");
        drawText(dc, hitBuf, { x1, r2ValueY, valueWidth, 32 }, FMetricSemibold,
                 (today.hasLatest && today.latestCacheTokens > 0) ? C_TOK_CACHE : C_MUTED,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        paintGroupLabel(dc, x2, r2LabelY, L"实时首字");
        drawText(dc, formatDurationMs(today.latestTtftMs),
                 { x2, r2ValueY, valueWidth, 32 }, FMetricSemibold,
                 today.latestTtftMs > 0 ? C_TEXT : C_MUTED,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        paintGroupLabel(dc, x3, r2LabelY, L"实时速度");
        wchar_t spdBuf[32]{};
        if (today.latestTokPerSec > 0) swprintf(spdBuf, 32, L"%.1f t/s", today.latestTokPerSec);
        else swprintf(spdBuf, 32, L"--");
        drawText(dc, spdBuf, { x3, r2ValueY, valueWidth, 32 }, FMetricSemibold,
                 today.latestTokPerSec > 0 ? C_ACCENT : C_MUTED,
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }

    // —— 本地端点与密钥 ——
    R card = endpointCard(width);
    paintPanel(dc, card.x, card.y, card.w, card.h);
    paintGroupLabel(dc, 52, card.y + 18, L"本地端点");
    drawText(dc, L"端点", { 52, card.y + 46, 44, 36 }, FBody, C_MUTED,
             DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    drawText(dc, L"密钥", { 52, card.y + 96, 44, 36 }, FBody, C_MUTED,
             DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    paintField(dc, pageStatus_, IDC_ED_BASEURL);
    paintField(dc, pageStatus_, IDC_ED_APIKEY);
    paintModelSettings(dc, width);
}

void WindowController::layoutStatusPage() {
    int width = logicalWidth(pageStatus_);
    R card = endpointCard(width);
    // 端点卡：字段外框来自几何源，控件按 EDIT 规则内缩、垂直居中
    placeField(pageStatus_, IDC_ED_BASEURL);
    place(pageStatus_, GetDlgItem(pageStatus_, IDC_BTN_COPYURL), { width - 90, card.y + 46, 36, 36 });
    placeField(pageStatus_, IDC_ED_APIKEY);
    place(pageStatus_, GetDlgItem(pageStatus_, IDC_BTN_COPY), { width - 242, card.y + 96, 36, 36 });
    place(pageStatus_, GetDlgItem(pageStatus_, IDC_BTN_RESETKEY), { width - 198, card.y + 96, 36, 36 });
    place(pageStatus_, GetDlgItem(pageStatus_, IDC_CHK_ANYKEY), { width - 154, card.y + 98, 102, 32 });
    place(pageStatus_, GetDlgItem(pageStatus_, IDC_ST_KEYHINT), { 148, card.y + 18, width - 200, 22 });
    // 账号卡：操作按钮在卡右上
    place(pageStatus_, GetDlgItem(pageStatus_, IDC_BTN_CREDITS), { width - 266, 92, 100, 34 });
    place(pageStatus_, GetDlgItem(pageStatus_, IDC_BTN_CHECKIN), { width - 156, 92, 104, 34 });
    layoutModelSettings();
}

std::wstring WindowController::baseUrlText() {
    auto& cfg = Config::instance();
    return L"http://" + toWide(cfg.serviceHost) + L":" + std::to_wstring(cfg.servicePort) + L"/v1";
}

void WindowController::createStatusControls() {
    auto& cfg = Config::instance();
    makeControl(pageStatus_, L"刷新用量", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_BTN_CREDITS);
    makeControl(pageStatus_, L"立即签到", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_BTN_CHECKIN);
    makeControl(pageStatus_, L"任意 Key", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_CHK_ANYKEY);
    setChecked(IDC_CHK_ANYKEY, cfg.allowAnyApiKey);
    makeControl(pageStatus_, L"", WS_VISIBLE | SS_LEFT, IDC_ST_KEYHINT);
    makeControl(pageStatus_, L"",
                WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL, IDC_ED_BASEURL);
    setControlText(GetDlgItem(pageStatus_, IDC_ED_BASEURL), baseUrlText().c_str());
    makeControl(pageStatus_, L"复制地址", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_BTN_COPYURL);
    makeControl(pageStatus_, L"",
                WS_VISIBLE | ES_AUTOHSCROLL, IDC_ED_APIKEY);
    setControlText(GetDlgItem(pageStatus_, IDC_ED_APIKEY), toWide(cfg.apiKey).c_str());
    makeControl(pageStatus_, L"复制密钥", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_BTN_COPY);
    makeControl(pageStatus_, L"重新生成", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_BTN_RESETKEY);
    updateApiKeyControls(pageStatus_, cfg.allowAnyApiKey);
    endpointTooltips_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT,
        CW_USEDEFAULT, CW_USEDEFAULT, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (endpointTooltips_) {
        SetWindowPos(endpointTooltips_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SendMessageW(endpointTooltips_, TTM_SETMAXTIPWIDTH, 0, s(hwnd_, 360));
        const auto addTip = [&](int id, const wchar_t* text) {
            TOOLINFOW tool{sizeof(tool)};
            tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            tool.hwnd = pageStatus_;
            tool.uId = reinterpret_cast<UINT_PTR>(GetDlgItem(pageStatus_, id));
            tool.lpszText = const_cast<wchar_t*>(text);
            SendMessageW(endpointTooltips_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        };
        addTip(IDC_BTN_COPYURL, L"复制地址");
        addTip(IDC_BTN_COPY, L"复制密钥");
        addTip(IDC_BTN_RESETKEY, L"重新生成密钥");
        addTip(IDC_ED_APIKEY, L"可自定义密钥，移开焦点后自动保存并生效");
        addTip(IDC_CHK_ANYKEY, L"开启后不校验请求密钥，可使用任意 Key 或不填写；关闭后校验已保存的密钥");
    }
    createModelControls();
}

void WindowController::showApiKeyHint(HWND hwnd, const std::wstring& text) {
    setControlText(GetDlgItem(pageStatus_, IDC_ST_KEYHINT), text.c_str());
    SetTimer(hwnd, kTimerApiKeyHint, 4000, nullptr);
}

bool WindowController::saveApiKeySettings(HWND hwnd, const std::string& key, bool allowAny) {
    if (applyingApiKey_) return false;
    applyingApiKey_ = true;
    struct SavingScope { bool& active; ~SavingScope() { active = false; } } saving{applyingApiKey_};
    auto& cfg = Config::instance();
    if (key == cfg.apiKey && allowAny == cfg.allowAnyApiKey) return true;
    const std::string previousKey = cfg.apiKey;
    const bool previousAny = cfg.allowAnyApiKey;
    cfg.apiKey = key;
    cfg.allowAnyApiKey = allowAny;
    std::string error;
    const bool saved = cfg.save(error);
    if (saved) settings::set(makeCoreSettings(cfg));
    else {
        cfg.apiKey = previousKey;
        cfg.allowAnyApiKey = previousAny;
    }
    setControlText(GetDlgItem(pageStatus_, IDC_ED_APIKEY), toWide(cfg.apiKey).c_str());
    setChecked(IDC_CHK_ANYKEY, cfg.allowAnyApiKey);
    InvalidateRect(GetDlgItem(pageStatus_, IDC_CHK_ANYKEY), nullptr, FALSE);
    updateApiKeyControls(pageStatus_, cfg.allowAnyApiKey);
    if (saved) {
        KillTimer(hwnd, kTimerApiKeyHint);
        setControlText(GetDlgItem(pageStatus_, IDC_ST_KEYHINT), L"");
    } else showApiKeyHint(hwnd, L"保存失败：" + toWide(error));
    return saved;
}

bool WindowController::applyApiKeyEdit(HWND hwnd) {
    if (!pageStatus_ || applyingApiKey_) return false;
    HWND edit = GetDlgItem(pageStatus_, IDC_ED_APIKEY);
    std::wstring value(GetWindowTextLengthW(edit) + 1, L'\0');
    GetWindowTextW(edit, value.data(), static_cast<int>(value.size()));
    value.resize(wcslen(value.c_str()));
    const auto first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) {
        setControlText(edit, toWide(Config::instance().apiKey).c_str());
        showApiKeyHint(hwnd, L"密钥不能为空；不校验密钥请勾选“任意 Key”");
        return false;
    }
    value = value.substr(first, value.find_last_not_of(L" \t\r\n") - first + 1);
    const bool saved = saveApiKeySettings(hwnd, toUtf8(value), Config::instance().allowAnyApiKey);
    if (saved) setControlText(edit, value.c_str());
    return saved;
}

void WindowController::refreshStatusPage(HWND) {
    if (!pageStatus_) return;
    HWND urlEdit = GetDlgItem(pageStatus_, IDC_ED_BASEURL);
    if (urlEdit) setControlText(urlEdit, baseUrlText().c_str());
    auto accounts = AccountPool::instance().accounts();
    bool hasAccount = !accounts.empty();
    enableControl(GetDlgItem(pageStatus_, IDC_BTN_CREDITS), hasAccount);
    enableControl(GetDlgItem(pageStatus_, IDC_BTN_CHECKIN),
                 hasAccount && !checkinRunning_.load() && !credentials::busy());
    const wchar_t* checkinText = L"立即签到";
    const auto today = checkinLocalDay();
    if (hasAccount && accounts.front()->auth.isSaas()) {
        checkinText = L"企业用量";
    } else if (hasAccount) {
        int result=credentials::savedCheckinResult(accounts.front()->auth.credentialId,today);
        if(checkinAccount_.lock()==accounts.front() && checkinDay_==today) result=checkinResult_;
        if (checkinRunning_.load()) checkinText = L"签到中...";
        else if (result == 1) checkinText = L"今日已签到";
        else if (result == 0) checkinText = L"签到完成";
        else if (result == -2) checkinText = L"设备今日已签到";
        else if (result == -3) checkinText = L"到账待确认";
        else if (result < 0) checkinText = L"签到失败，重试";
    }
    setControlText(GetDlgItem(pageStatus_, IDC_BTN_CHECKIN), checkinText);
    // 比较账号卡真正显示的值；余额小数位、请求状态及跨日请求数均纳入。
    CardState current;
    const auto todayMetrics = stats::usageToday();
    current.tokens = todayMetrics.tokens;
    current.requests = todayMetrics.requests;
    current.latestInTokens = todayMetrics.latestInTokens;
    current.latestCacheTokens = todayMetrics.latestCacheTokens;
    current.latestTtftMs = todayMetrics.latestTtftMs;
    current.latestSpeedX10 = static_cast<int>(todayMetrics.latestTokPerSec * 10.0 + 0.5);
    current.hasLatestEffort = AccountPool::instance().latestEffort(current.latestEffort);
    if (hasAccount) {
        auto account = accounts.front();
        current.nickname = toWide(credentials::displayName(*account));
        current.state = account->queued.load() > 0 ? 4 : account->active.load() > 0 ? 2 : 3;
        double amount = account->credits.load();
        wchar_t amountText[64]{};
        if (amount >= 0) swprintf(amountText, 64, L"%.2f", amount);
        current.credits = amount >= 0 ? amountText : L"--";
        current.creditsConsumed = formatCreditsConsumed(todayMetrics.creditsConsumed);
        if (account->auth.isSaas()) {
            current.nickname += L" · 企业 SaaS";
            auto u = saas::usage(*account);
            current.credits = toWide(saas::summary(u));
            current.creditsConsumed = toWide(u.dump());
        }
    }
    bool changed = previousCardWindow_ != pageStatus_ || current != previousCard_;
    previousCard_ = std::move(current);
    previousCardWindow_ = pageStatus_;
    if (changed && activePage_ == PAGE_STATUS && !IsIconic(hwnd_)) {
        int width = logicalWidth(pageStatus_);
        // 账号卡局部失效，不整页重绘
        R acct = accountCard(width);
        RECT card = physRect(pageStatus_, acct.x - 40, acct.y - 8, acct.w + 80, acct.h + 16);
        InvalidateRect(pageStatus_, &card, FALSE);
    }
}

} // namespace ui
