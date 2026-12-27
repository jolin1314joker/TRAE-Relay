#include "window/WindowController.h"
#include "app/Config.h"
#include "ui/Dpi.h"
#include "upstream/Upstream.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <windowsx.h>

namespace ui {
using namespace visual;

namespace {
struct ModelTableLayout {
    static constexpr int top = kModelListTop, rowHeight = kModelRowH, contentHeight = 52;
    int edge[6]{};
    explicit ModelTableLayout(int width) {
        const int left = 48, right = width - 48;
        const int toggleW = 72;
        const int flexible = std::max(320, (right - left) - toggleW);
        edge[0] = left;
        edge[1] = edge[0] + flexible * 38 / 100; // 模型名称 & ID & Max
        edge[2] = edge[0] + flexible * 58 / 100; // 思考强度
        edge[3] = edge[0] + flexible * 80 / 100; // 当前倍率
        edge[4] = right - toggleW;               // 账号可用性
        edge[5] = right;                         // 对外启用开关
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

enum class ModelAccess { Available, Locked, Pending };

struct ModelAccessView {
    ModelAccess state = ModelAccess::Available;
    std::wstring main;
    std::wstring sub;
    COLORREF color = C_SUCCESS;
};

ModelAccessView evaluateModelAccess(const ModelCaps& m, int payId, bool isSaas) {
    if (!m.catalogAvailable) {
        return {
            ModelAccess::Locked,
            L"不可用",
            toWide(m.unavailableReason.empty() ? "目录受限" : m.unavailableReason),
            C_CORAL
        };
    }
    if (isSaas) {
        return { ModelAccess::Available, L"可用", L"企业账号", C_SUCCESS };
    }
    if (!m.allowedIdentities.empty()) {
        auto hasId = [&](int target) {
            return std::find(m.allowedIdentities.begin(), m.allowedIdentities.end(), target) !=
                   m.allowedIdentities.end();
        };
        if (payId >= 0) {
            if (hasId(payId)) {
                return {
                    ModelAccess::Available,
                    L"可用",
                    payId == 0 ? L"免费可用" : L"会员可用",
                    C_SUCCESS
                };
            }
            return { ModelAccess::Locked, L"不可用", L"仅限会员解锁", C_CORAL };
        }
        if (hasId(0)) {
            return { ModelAccess::Available, L"可用", L"免费可用", C_SUCCESS };
        }
        return { ModelAccess::Pending, L"待确认", L"身份查询中", C_MUTED };
    }
    if (m.memberOnly && payId == 0) {
        return { ModelAccess::Locked, L"不可用", L"仅限会员解锁", C_CORAL };
    }
    return { ModelAccess::Available, L"可用", L"目录可见", C_SUCCESS };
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
    makeControl(pageModels_, L"上一页", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_PREV);
    makeControl(pageModels_, L"下一页", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_NEXT);
    for (int i = 0; i < 7; ++i)
        makeControl(pageModels_, L"", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_SLOT0 + i);
    for (int i = 0; i < MOD_PAGE_SIZE; ++i)
        makeControl(pageModels_, L"", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_MOD_TOGGLE + i);
    refreshModelsPage();
}

void WindowController::layoutModelsPage() {
    if (!pageModels_) return;
    int w = logicalWidth(pageModels_), h = logicalHeight(pageModels_);
    place(pageModels_, GetDlgItem(pageModels_, IDC_MOD_REFRESH), { w - 148, 90, 100, 36 });

    const int pageSize = modelVisibleRows(h);
    const int pages = std::max(1, (static_cast<int>(modelPageRows_.size()) + pageSize - 1) / pageSize);
    modelPage_ = std::clamp(modelPage_, 0, pages - 1);
    const ModelTableLayout table(w);
    for (int i = 0; i < MOD_PAGE_SIZE; ++i) {
        int rowIndex = modelPage_ * pageSize + i;
        bool exists = i < pageSize && rowIndex < static_cast<int>(modelPageRows_.size());
        const int y = ModelTableLayout::top + i * ModelTableLayout::rowHeight;
        HWND sw = GetDlgItem(pageModels_, IDC_MOD_TOGGLE + i);
        place(pageModels_, sw, { table.edge[4] + 8, y + (ModelTableLayout::contentHeight - 28) / 2,
                                 table.edge[5] - table.edge[4] - 16, 28 });
        ShowWindow(sw, exists ? SW_SHOW : SW_HIDE);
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
    int newCatalogVer = ModelCatalog::instance().version();
    if (!acc || (modelCatalogVerOnModels_ != -1 && newCatalogVer != modelCatalogVerOnModels_)) {
        modelPageMessage_.clear();
    }
    modelPageRows_ = ModelCatalog::instance().cached();
    modelCatalogVerOnModels_ = newCatalogVer;
    modelPayIdentityOnModels_ = AccountPool::instance().payIdentityForDisplay();

    const int pageSize = modelVisibleRows(logicalHeight(pageModels_));
    const int pages = std::max(1, (static_cast<int>(modelPageRows_.size()) + pageSize - 1) / pageSize);
    modelPage_ = std::clamp(modelPage_, 0, pages - 1);

    enableControl(GetDlgItem(pageModels_, IDC_MOD_REFRESH), acc != nullptr);

    for (int i = 0; i < MOD_PAGE_SIZE; ++i) {
        int idx = modelPage_ * pageSize + i;
        bool exists = i < pageSize && idx < static_cast<int>(modelPageRows_.size());
        HWND sw = GetDlgItem(pageModels_, IDC_MOD_TOGGLE + i);
        if (!exists) {
            ShowWindow(sw, SW_HIDE);
            continue;
        }
        const auto& m = modelPageRows_[idx];
        setChecked(IDC_MOD_TOGGLE + i, isModelEnabledInConfig(m.configName));
        enableControl(sw, true);
        InvalidateRect(sw, nullptr, FALSE);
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
    bool isSaas = acc && acc->auth.isSaas();
    std::wstring line1 = accountIdentityText(acc, payId);
    dc.text(line1, { 52, 84, std::max(200, w - 230), 24 }, FLabel, C_TEXT);

    int enabledCount = 0, availCount = 0, lockedCount = 0;
    for (const auto& m : modelPageRows_) {
        if (isModelEnabledInConfig(m.configName)) ++enabledCount;
        auto av = evaluateModelAccess(m, payId, isSaas);
        if (av.state == ModelAccess::Available) ++availCount;
        else if (av.state == ModelAccess::Locked) ++lockedCount;
    }

    if (!modelPageMessage_.empty()) {
        dc.text(toWide(modelPageMessage_), { 52, 110, std::max(200, w - 230), 22 }, FSmall, C_MUTED);
    } else if (modelPageRows_.empty()) {
        dc.text(acc ? L"正在拉取模型目录，或点击右侧「刷新目录」。" : L"请先在「凭据管理」中启用一个可用账号。",
                { 52, 110, std::max(200, w - 230), 22 }, FSmall, C_MUTED);
    } else {
        wchar_t stats[200]{};
        swprintf(stats, 200, L"共 %d 个模型 · 当前账号可用 %d · 不可用 %d · 已启用 %d",
                 static_cast<int>(modelPageRows_.size()), availCount, lockedCount, enabledCount);
        dc.text(stats, { 52, 110, std::max(200, w - 230), 22 }, FSmall, C_MUTED);
    }

    // 列表卡片
    const int listY = 156;
    const int listH = std::max(280, h - listY - 100);
    paintPanel(dc, 32, listY, w - 64, listH);
    const ModelTableLayout table(w);
    const wchar_t* headings[] = { L"模型", L"思考强度", L"当前倍率", L"账号可用性", L"启用" };
    for (int col = 0; col < 5; ++col) {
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

        // 列 3：官方目录账号可用性（直接解析 display_contact_config.access）
        R c3 = table.cell(3, y, ModelTableLayout::contentHeight);
        ModelAccessView av = evaluateModelAccess(m, payId, isSaas);
        if (!av.sub.empty()) {
            dc.text(av.main, { c3.x + 4, y + 6, c3.w - 8, 22 }, FLabel, av.color, { TextAlign::Center });
            dc.text(av.sub, { c3.x + 4, y + 28, c3.w - 8, 18 }, FSmall, C_MUTED, { TextAlign::Center });
        } else {
            dc.text(av.main, c3, FBody, av.color, { TextAlign::Center });
        }
    }

    const int pages = std::max(1, (static_cast<int>(modelPageRows_.size()) + pageSize - 1) / pageSize);
    wchar_t pageInfo[96]{};
    swprintf(pageInfo, 96, L"第 %d / %d 页 · 共 %d 个模型", modelPage_ + 1, pages, static_cast<int>(modelPageRows_.size()));
    dc.text(pageInfo, { modelPagerX_ - 240, pagerY(h), 224, 34 }, FBody, C_MUTED, { TextAlign::Right });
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
    return false;
}

} // namespace ui
