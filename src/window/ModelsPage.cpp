#include "window/WindowController.h"
#include "app/Config.h"
#include "ui/Dpi.h"
#include "upstream/Upstream.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <windowsx.h>

namespace ui {
using namespace visual;

namespace {
struct ModelTableLayout {
    static constexpr int top = kModelListTop, rowHeight = kModelRowH, contentHeight = 52;
    int edge[7]{};
    explicit ModelTableLayout(int width) {
        const int left = 48, right = width - 48;
        const int toggleW = 72, actionW = 76;
        const int flexible = std::max(320, (right - left) - toggleW - actionW);
        edge[0] = left;
        edge[1] = edge[0] + flexible * 36 / 100; // 模型名称 & ID & Max
        edge[2] = edge[0] + flexible * 56 / 100; // 思考强度
        edge[3] = edge[0] + flexible * 78 / 100; // 当前倍率
        edge[4] = right - toggleW - actionW;     // 账号可用性
        edge[5] = right - actionW;               // 对外启用开关
        edge[6] = right;                         // 操作（测试）
    }
    R cell(int column, int y, int height) const {
        return { edge[column], y, edge[column + 1] - edge[column], height };
    }
};

std::string lowerAscii(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::wstring formatRate(double v) {
    if (v <= 0) return L"—";
    wchar_t buf[32]{};
    swprintf(buf, 32, L"%.2f", v);
    std::wstring s = buf;
    while (s.find(L'.') != std::wstring::npos && s.back() == L'0') s.pop_back();
    if (!s.empty() && s.back() == L'.') s.pop_back();
    return s + L"x";
}

std::wstring effortZh(const std::string& raw) {
    std::string lv = lowerAscii(raw);
    if (lv == "light" || lv == "low" || lv == "minimal") return L"低";
    if (lv == "medium" || lv == "mid") return L"中";
    if (lv == "high") return L"高";
    if (lv == "extra_high" || lv == "xhigh" || lv == "very_high") return L"极高";
    if (lv == "max") return L"Max";
    return toWide(raw);
}

std::wstring formatEffortList(const ModelCaps& c) {
    std::vector<std::string> opts;
    auto pushUnique = [&](const std::string& v) {
        std::string lv = lowerAscii(v);
        if (lv.empty()) return;
        for (auto& existing : opts)
            if (lowerAscii(existing) == lv) return;
        opts.push_back(v);
    };
    for (const auto& o : c.effortOptions) pushUnique(o);
    for (const auto& o : c.effortOptionsExt) pushUnique(o);
    if (opts.empty()) return L"不支持";
    std::wstring out;
    for (size_t i = 0; i < opts.size(); ++i) {
        if (i > 0) out += L" / ";
        out += effortZh(opts[i]);
    }
    return out;
}

std::string classifyProbeFailure(const UpResult& r) {
    std::string errLow = lowerAscii(r.error);
    if (r.httpStatus == 401 || r.code == 1001) return "鉴权失败(401)";
    if (errLow.find("vip") != std::string::npos ||
        errLow.find("member") != std::string::npos ||
        errLow.find("pro") != std::string::npos ||
        errLow.find("subscribe") != std::string::npos ||
        errLow.find("permission") != std::string::npos ||
        errLow.find("not allowed") != std::string::npos ||
        errLow.find("unauthorized") != std::string::npos ||
        r.error.find("会员") != std::string::npos ||
        r.error.find("无权") != std::string::npos ||
        r.error.find("权限") != std::string::npos) {
        return "仅会员/无权限";
    }
    if (errLow.find("credit") != std::string::npos ||
        errLow.find("quota") != std::string::npos ||
        errLow.find("insufficient") != std::string::npos ||
        r.error.find("积分") != std::string::npos ||
        r.error.find("余额") != std::string::npos) {
        return "积分不足";
    }
    if (r.httpStatus == 403) return "禁止访问(403)";
    if (r.httpStatus == 404) return "模型不存在(404)";
    if (r.httpStatus == 429) return "限流/并发满(429)";
    if (errLow.find("timeout") != std::string::npos || r.error.find("超时") != std::string::npos)
        return "请求超时";
    if (r.httpStatus > 0) return "HTTP " + std::to_string(r.httpStatus);
    if (r.code != 0) return "错误码 " + std::to_string(r.code);
    if (!r.error.empty()) {
        std::string s = r.error;
        for (char& ch : s) if (ch == '\r' || ch == '\n') ch = ' ';
        if (s.size() > 30) s = s.substr(0, 30);
        return s;
    }
    return "不可用";
}

std::string accountKeyForProbes(const std::shared_ptr<Account>& acc) {
    if (!acc) return "";
    return acc->auth.credentialId + "|" + acc->auth.userId + "|" + acc->auth.tenantId;
}

bool isModelEnabledInConfig(const std::string& configName) {
    const ModelConfig* mc = Config::instance().modelConfig(configName);
    if (mc && mc->present) return mc->enabled;
    return true;
}

std::wstring accountIdentityText(const std::shared_ptr<Account>& acc, int payId) {
    if (!acc) return L"未检测到可用账号";
    std::wstring nick = toWide(acc->nickname.empty() ? "当前账号" : acc->nickname);
    if (acc->auth.isSaas()) return L"当前账号：" + nick + L" · 企业账号";
    if (payId > 0) return L"当前账号：" + nick + L" · 付费会员";
    if (payId == 0) return L"当前账号：" + nick + L" · 免费账号";
    return L"当前账号：" + nick + L" · 身份待查询";
}
} // namespace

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

// ===== 模型管理页（运行总览下方） =====
void WindowController::createModelsPageControls() {
    makeControl(pageModels_, L"刷新目录", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_REFRESH);
    makeControl(pageModels_, L"实测可用性", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_PROBE_ALL);
    makeControl(pageModels_, L"上一页", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_PREV);
    makeControl(pageModels_, L"下一页", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_NEXT);
    for (int i = 0; i < 7; ++i)
        makeControl(pageModels_, L"", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_SLOT0 + i);
    for (int i = 0; i < MOD_PAGE_SIZE; ++i) {
        makeControl(pageModels_, L"", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_TOGGLE + i);
        makeControl(pageModels_, L"测试", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_PROBE + i);
    }
    refreshModelsPage();
}

void WindowController::layoutModelsPage() {
    if (!pageModels_) return;
    int w = logicalWidth(pageModels_), h = logicalHeight(pageModels_);
    place(pageModels_, GetDlgItem(pageModels_, IDC_MOD_REFRESH), { w - 276, 90, 100, 36 });
    place(pageModels_, GetDlgItem(pageModels_, IDC_MOD_PROBE_ALL), { w - 164, 90, 112, 36 });

    const int pageSize = modelVisibleRows(h);
    const int pages = std::max(1, (static_cast<int>(modelPageRows_.size()) + pageSize - 1) / pageSize);
    modelPage_ = std::clamp(modelPage_, 0, pages - 1);
    const ModelTableLayout table(w);
    for (int i = 0; i < MOD_PAGE_SIZE; ++i) {
        int rowIndex = modelPage_ * pageSize + i;
        bool exists = i < pageSize && rowIndex < static_cast<int>(modelPageRows_.size());
        const int y = ModelTableLayout::top + i * ModelTableLayout::rowHeight;
        HWND sw = GetDlgItem(pageModels_, IDC_MOD_TOGGLE + i);
        HWND btn = GetDlgItem(pageModels_, IDC_MOD_PROBE + i);
        place(pageModels_, sw, { table.edge[4] + 8, y + (ModelTableLayout::contentHeight - 28) / 2,
                                 table.edge[5] - table.edge[4] - 16, 28 });
        place(pageModels_, btn, { table.edge[5] + (table.edge[6] - table.edge[5] - 58) / 2,
                                  y + (ModelTableLayout::contentHeight - 30) / 2, 58, 30 });
        ShowWindow(sw, exists ? SW_SHOW : SW_HIDE);
        ShowWindow(btn, exists ? SW_SHOW : SW_HIDE);
    }
    UsagePagerLayout pager{
        pageModels_, modelPage_, pages, w, h, dpi::forWindow(pageModels_),
        modelPageRows_.empty(), modelPage_ + 1 < pages
    };
    modelPagerX_ = layoutPager(pager, IDC_MOD_PREV, IDC_MOD_NEXT, IDC_MOD_SLOT0, modelSlotPage_);
}

void WindowController::refreshModelsPage() {
    if (!pageModels_) return;
    auto accounts = AccountPool::instance().accounts();
    std::shared_ptr<Account> acc = accounts.empty() ? nullptr : accounts.front();
    std::string curKey = accountKeyForProbes(acc);
    {
        std::lock_guard<std::mutex> lk(modelProbeMtx_);
        if (curKey != modelProbeAccountKey_) {
            modelProbes_.clear();
            modelProbeAccountKey_ = curKey;
            modelPageMessage_.clear();
        }
    }
    modelPageRows_ = ModelCatalog::instance().cached();
    modelCatalogVerOnModels_ = ModelCatalog::instance().version();
    const int pageSize = modelVisibleRows(logicalHeight(pageModels_));
    const int pages = std::max(1, (static_cast<int>(modelPageRows_.size()) + pageSize - 1) / pageSize);
    modelPage_ = std::clamp(modelPage_, 0, pages - 1);

    bool probing = modelProbing_.load();
    enableControl(GetDlgItem(pageModels_, IDC_MOD_REFRESH), acc != nullptr && !probing);
    enableControl(GetDlgItem(pageModels_, IDC_MOD_PROBE_ALL), acc != nullptr && !modelPageRows_.empty());
    setControlText(GetDlgItem(pageModels_, IDC_MOD_PROBE_ALL), probing ? L"停止检测" : L"实测可用性");

    for (int i = 0; i < MOD_PAGE_SIZE; ++i) {
        int idx = modelPage_ * pageSize + i;
        bool exists = i < pageSize && idx < static_cast<int>(modelPageRows_.size());
        HWND sw = GetDlgItem(pageModels_, IDC_MOD_TOGGLE + i);
        HWND btn = GetDlgItem(pageModels_, IDC_MOD_PROBE + i);
        if (!exists) {
            ShowWindow(sw, SW_HIDE);
            ShowWindow(btn, SW_HIDE);
            continue;
        }
        const auto& m = modelPageRows_[idx];
        setChecked(IDC_MOD_TOGGLE + i, isModelEnabledInConfig(m.configName));
        int probeState = 0;
        {
            std::lock_guard<std::mutex> lk(modelProbeMtx_);
            auto it = modelProbes_.find(lowerAscii(m.configName));
            if (it != modelProbes_.end()) probeState = it->second.state;
        }
        enableControl(sw, true);
        enableControl(btn, acc != nullptr && !probing && probeState != 1);
        setControlText(btn, probeState == 1 ? L"测中…" : L"测试");
        InvalidateRect(sw, nullptr, FALSE);
        InvalidateRect(btn, nullptr, FALSE);
    }
    layoutModelsPage();
    InvalidateRect(pageModels_, nullptr, FALSE);
}

void WindowController::paintModelsPage(Canvas& dc, int w, int h) {
    paintPageHeader(dc, w, L"模型管理");
    // 顶部摘要卡片
    paintPanel(dc, 32, 72, w - 64, 72);
    auto accounts = AccountPool::instance().accounts();
    std::shared_ptr<Account> acc = accounts.empty() ? nullptr : accounts.front();
    int payId = AccountPool::instance().payIdentityForDisplay();
    std::wstring line1 = accountIdentityText(acc, payId);
    dc.text(line1, { 52, 84, std::max(200, w - 360), 24 }, FLabel, C_TEXT);

    int enabledCount = 0, okProbeCount = 0, failProbeCount = 0;
    std::string msgSnapshot;
    {
        std::lock_guard<std::mutex> lk(modelProbeMtx_);
        msgSnapshot = modelPageMessage_;
        for (const auto& m : modelPageRows_) {
            if (isModelEnabledInConfig(m.configName)) ++enabledCount;
            auto it = modelProbes_.find(lowerAscii(m.configName));
            if (it != modelProbes_.end()) {
                if (it->second.state == 2) ++okProbeCount;
                else if (it->second.state == -1) ++failProbeCount;
            }
        }
    }
    wchar_t stats[200]{};
    if (!msgSnapshot.empty()) {
        dc.text(toWide(msgSnapshot), { 52, 110, std::max(200, w - 360), 22 }, FSmall, C_MUTED);
    } else if (modelPageRows_.empty()) {
        dc.text(acc ? L"正在拉取模型目录，或点击右侧「刷新目录」。" : L"请先在「凭据管理」中启用一个可用账号。",
                { 52, 110, std::max(200, w - 360), 22 }, FSmall, C_MUTED);
    } else {
        swprintf(stats, 200, L"共 %d 个模型 · 已启用 %d · 实测可用 %d · 不可用 %d",
                 static_cast<int>(modelPageRows_.size()), enabledCount, okProbeCount, failProbeCount);
        dc.text(stats, { 52, 110, std::max(200, w - 360), 22 }, FSmall, C_MUTED);
    }

    // 列表卡片
    const int listY = 156;
    const int listH = std::max(280, h - listY - 100);
    paintPanel(dc, 32, listY, w - 64, listH);
    const ModelTableLayout table(w);
    const wchar_t* headings[] = { L"模型", L"思考强度", L"当前倍率", L"账号可用性", L"启用", L"操作" };
    for (int col = 0; col < 6; ++col) {
        TextAlign al = (col == 0 || col == 1 || col == 2) ? TextAlign::Left : TextAlign::Center;
        int pad = al == TextAlign::Left ? 10 : 0;
        R r = table.cell(col, listY + 12, 26);
        dc.text(headings[col], { r.x + pad, r.y, r.w - pad, r.h }, FLabel, C_MUTED, { al });
    }
    drawDivider(dc, 48, listY + 41, w - 48);

    if (modelPageRows_.empty()) {
        dc.text(acc ? L"暂无模型数据，请点击右上角「刷新目录」" : L"无可用账号，无法读取模型目录",
                { 48, ModelTableLayout::top + 30, w - 96, 40 }, FBody, C_MUTED, { TextAlign::Center });
        return;
    }

    const int pageSize = modelVisibleRows(h);
    for (int i = 0; i < pageSize; ++i) {
        int idx = modelPage_ * pageSize + i;
        if (idx >= static_cast<int>(modelPageRows_.size())) break;
        const auto& m = modelPageRows_[idx];
        const int y = ModelTableLayout::top + i * ModelTableLayout::rowHeight;
        if (i % 2) dc.fill({ 48, y, w - 96, ModelTableLayout::contentHeight }, C_ROW_STRIPE);
        if (i > 0) drawDivider(dc, 48, y - 1, w - 48);

        // 列 0：模型显示名 + configName + Max 1M 标注
        R c0 = table.cell(0, y, ModelTableLayout::contentHeight);
        std::wstring dName = toWide(m.displayName.empty() ? m.configName : m.displayName);
        std::wstring sub = toWide(m.configName);
        if (m.maxMode) sub += L" · Max 1M";
        dc.text(dName, { c0.x + 10, y + 6, c0.w - 16, 22 }, FLabel, C_TEXT);
        dc.text(sub, { c0.x + 10, y + 28, c0.w - 16, 18 }, FSmall, C_MUTED);

        // 列 1：可用思考强度
        R c1 = table.cell(1, y, ModelTableLayout::contentHeight);
        std::wstring effText = formatEffortList(m);
        bool hasEff = effText != L"不支持";
        dc.text(effText, { c1.x + 10, y, c1.w - 14, ModelTableLayout::contentHeight },
                FBody, hasEff ? C_TEXT : C_MUTED);

        // 列 2：当前实时倍率
        R c2 = table.cell(2, y, ModelTableLayout::contentHeight);
        RateView rv = modelRateView(m, payId);
        if (rv.effective <= 0) {
            dc.text(L"—", { c2.x + 10, y, c2.w - 14, ModelTableLayout::contentHeight }, FBody, C_MUTED);
        } else {
            bool discounted = rv.original > 0 && rv.effective < rv.original - 1e-6;
            std::wstring mainRate = formatRate(rv.effective);
            std::wstring rateSub;
            if (discounted) {
                rateSub = L"原 " + formatRate(rv.original);
                if (rv.activityTag) rateSub += L" · " + toWide(rv.activityTag);
                else if (rv.member) rateSub += L" · 会员价";
            } else if (rv.memberTeaser && m.rateMember > 0) {
                rateSub = L"会员 " + formatRate(m.rateMember);
            }
            if (!rateSub.empty()) {
                dc.text(mainRate, { c2.x + 10, y + 6, c2.w - 14, 22 }, FLabel,
                        discounted ? C_SUCCESS : C_TEXT);
                dc.text(rateSub, { c2.x + 10, y + 28, c2.w - 14, 18 }, FSmall, C_MUTED);
            } else {
                dc.text(mainRate, { c2.x + 10, y, c2.w - 14, ModelTableLayout::contentHeight }, FBody, C_TEXT);
            }
        }

        // 列 3：账号可用性（实测结果优先，其次目录标记）
        R c3 = table.cell(3, y, ModelTableLayout::contentHeight);
        ModelProbeState ps;
        {
            std::lock_guard<std::mutex> lk(modelProbeMtx_);
            auto it = modelProbes_.find(lowerAscii(m.configName));
            if (it != modelProbes_.end()) ps = it->second;
        }
        std::wstring availMain, availSub;
        COLORREF availColor = C_MUTED;
        if (ps.state == 1) {
            availMain = L"检测中…";
            availColor = C_ACCENT_INK;
        } else if (ps.state == 2) {
            availMain = L"可用";
            availColor = C_SUCCESS;
            if (!ps.detail.empty()) availSub = toWide(ps.detail);
        } else if (ps.state == -1) {
            availMain = L"不可用";
            availColor = C_CORAL;
            if (!ps.detail.empty()) availSub = toWide(ps.detail);
        } else if (m.memberOnly && payId <= 0) {
            availMain = L"仅会员";
            availColor = C_AMBER;
            availSub = L"免费账号受限";
        } else if (!m.catalogAvailable) {
            availMain = L"目录受限";
            availColor = C_CORAL;
            if (!m.unavailableReason.empty()) availSub = toWide(m.unavailableReason);
        } else {
            availMain = L"待实测";
            availColor = C_MUTED;
            availSub = L"目录可见";
        }
        if (!availSub.empty()) {
            dc.text(availMain, { c3.x + 4, y + 6, c3.w - 8, 22 }, FLabel, availColor, { TextAlign::Center });
            dc.text(availSub, { c3.x + 4, y + 28, c3.w - 8, 18 }, FSmall, C_MUTED, { TextAlign::Center });
        } else {
            dc.text(availMain, c3, FBody, availColor, { TextAlign::Center });
        }
    }

    const int pages = std::max(1, (static_cast<int>(modelPageRows_.size()) + pageSize - 1) / pageSize);
    wchar_t pageInfo[96]{};
    swprintf(pageInfo, 96, L"第 %d / %d 页 · 共 %d 个模型", modelPage_ + 1, pages, static_cast<int>(modelPageRows_.size()));
    dc.text(pageInfo, { modelPagerX_ - 240, pagerY(h), 224, 34 }, FBody, C_MUTED, { TextAlign::Right });
}

void WindowController::startModelProbe(const std::vector<std::string>& configNames) {
    if (configNames.empty() || modelProbing_.exchange(true)) return;
    auto accounts = AccountPool::instance().accounts();
    if (accounts.empty()) {
        modelProbing_.store(false);
        modelPageMessage_ = "无可用账号，无法实测模型可用性";
        refreshModelsPage();
        return;
    }
    auto acc = accounts.front();
    modelProbeCancel_.store(false);
    std::string key = accountKeyForProbes(acc);
    {
        std::lock_guard<std::mutex> lk(modelProbeMtx_);
        if (key != modelProbeAccountKey_) {
            modelProbes_.clear();
            modelProbeAccountKey_ = key;
        }
        for (const auto& name : configNames) {
            modelProbes_[lowerAscii(name)] = { 1, "" };
        }
    }
    modelPageMessage_ = "正在实测模型可用性（收到首字即断开，不记入使用记录）…";
    refreshModelsPage();

    if (modelProbeWorker_.joinable()) modelProbeWorker_.join();
    modelProbeWorker_ = std::jthread([this, acc, configNames](std::stop_token stop) {
        int okCount = 0, failCount = 0;
        AccountPool::instance().ensureFreshToken(*acc);
        std::vector<ModelCaps> catalog = ModelCatalog::instance().cached();
        for (const auto& name : configNames) {
            if (stop.stop_requested() || modelProbeCancel_.load()) break;
            std::string lowName = lowerAscii(name);
            ModelCaps caps;
            bool found = false;
            for (const auto& c : catalog) {
                if (lowerAscii(c.configName) == lowName) { caps = c; found = true; break; }
            }
            if (!found) {
                std::lock_guard<std::mutex> lk(modelProbeMtx_);
                modelProbes_[lowName] = { -1, "不在目录" };
                ++failCount;
                PostMessageW(hwnd_, WM_APP_MODEL_PROBE_DONE, 0, 0);
                continue;
            }
            UpRequest req;
            req.model = caps.configName;
            ChatMessage msg;
            msg.role = "user";
            msg.content = "1";
            req.messages.push_back(std::move(msg));
            req.stream = true;
            req.maxMode = false;
            if (!caps.effortOptions.empty()) req.reasoningEffort = caps.effortOptions.front();
            else if (!caps.effortOptionsExt.empty()) req.reasoningEffort = caps.effortOptionsExt.front();

            bool gotSignal = false;
            auto startTs = std::chrono::steady_clock::now();
            UpResult res = upstreamDispatch(req, *acc, caps, [&](const UpEvent& ev) {
                if (stop.stop_requested() || modelProbeCancel_.load()) return false;
                if (ev.type == UpEvent::Text || ev.type == UpEvent::Reason || ev.type == UpEvent::ToolCall) {
                    gotSignal = true;
                    return false; // 收到首个有效信号立即断开，避免浪费积分
                }
                if (ev.type == UpEvent::Finish) {
                    gotSignal = true;
                }
                return true;
            });
            long long elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - startTs).count();

            if (stop.stop_requested() || modelProbeCancel_.load()) {
                std::lock_guard<std::mutex> lk(modelProbeMtx_);
                auto it = modelProbes_.find(lowName);
                if (it != modelProbes_.end() && it->second.state == 1) modelProbes_.erase(it);
                break;
            }

            std::lock_guard<std::mutex> lk(modelProbeMtx_);
            if (gotSignal || res.ok) {
                std::string msDetail = elapsedMs > 0 ? (std::to_string(elapsedMs) + "ms") : "实测通过";
                modelProbes_[lowName] = { 2, msDetail };
                ++okCount;
            } else {
                modelProbes_[lowName] = { -1, classifyProbeFailure(res) };
                ++failCount;
            }
            PostMessageW(hwnd_, WM_APP_MODEL_PROBE_DONE, 0, 0);
        }
        {
            std::lock_guard<std::mutex> lk(modelProbeMtx_);
            modelPageMessage_ = "实测完成：可用 " + std::to_string(okCount) + " 个，不可用 " + std::to_string(failCount) + " 个";
        }
        modelProbing_.store(false);
        PostMessageW(hwnd_, WM_APP_MODEL_PROBE_DONE, 0, 0);
    });
}

bool WindowController::modelsCommand(int id, int code, HWND) {
    if (code != BN_CLICKED) return false;
    const int pageSize = modelVisibleRows(logicalHeight(pageModels_));
    if (id == IDC_MOD_REFRESH) {
        modelPageMessage_ = "正在请求刷新上游模型目录…";
        ModelCatalog::instance().requestRefresh();
        refreshModelsPage();
        return true;
    }
    if (id == IDC_MOD_PROBE_ALL) {
        if (modelProbing_.load()) {
            modelProbeCancel_.store(true);
            modelPageMessage_ = "正在停止检测…";
            refreshModelsPage();
            return true;
        }
        std::vector<std::string> names;
        names.reserve(modelPageRows_.size());
        for (const auto& m : modelPageRows_) names.push_back(m.configName);
        startModelProbe(names);
        return true;
    }
    if (id == IDC_MOD_PREV) {
        modelPage_ = std::max(0, modelPage_ - 1);
        refreshModelsPage();
        return true;
    }
    if (id == IDC_MOD_NEXT) {
        const int pages = std::max(1, (static_cast<int>(modelPageRows_.size()) + pageSize - 1) / pageSize);
        modelPage_ = std::min(pages - 1, modelPage_ + 1);
        refreshModelsPage();
        return true;
    }
    if (id >= IDC_MOD_SLOT0 && id < IDC_MOD_SLOT0 + 7) {
        int page = modelSlotPage_[id - IDC_MOD_SLOT0];
        if (page > 0) {
            modelPage_ = page - 1;
            refreshModelsPage();
        }
        return true;
    }
    if (id >= IDC_MOD_TOGGLE && id < IDC_MOD_TOGGLE + MOD_PAGE_SIZE) {
        int idx = modelPage_ * pageSize + (id - IDC_MOD_TOGGLE);
        if (idx >= 0 && idx < static_cast<int>(modelPageRows_.size())) {
            const auto& m = modelPageRows_[idx];
            auto& cfg = Config::instance();
            ModelConfig mc;
            const ModelConfig* existing = cfg.modelConfig(m.configName);
            if (existing) mc = *existing;
            else mc.name = m.configName;
            mc.name = m.configName;
            mc.present = true;
            mc.enabled = !isModelEnabledInConfig(m.configName);
            cfg.upsertModel(mc);
            std::string err;
            if (!cfg.save(err)) {
                MessageBoxW(hwnd_, toWide(err).c_str(), L"保存失败", MB_OK | MB_ICONWARNING);
            }
            settings::set(makeCoreSettings(cfg));
            modelPageMessage_ = (mc.enabled ? "已启用对外暴露：" : "已从 /v1/models 隐藏：") +
                                (m.displayName.empty() ? m.configName : m.displayName);
            refreshModelsPage();
        }
        return true;
    }
    if (id >= IDC_MOD_PROBE && id < IDC_MOD_PROBE + MOD_PAGE_SIZE) {
        int idx = modelPage_ * pageSize + (id - IDC_MOD_PROBE);
        if (idx >= 0 && idx < static_cast<int>(modelPageRows_.size())) {
            startModelProbe({ modelPageRows_[idx].configName });
        }
        return true;
    }
    return false;
}

} // namespace ui
