#include "window/WindowController.h"
#include "ui/UiUsageTable.h"

namespace ui {
using namespace visual;

void WindowController::renderPageContent(HDC target, HWND hwnd, int page) {
    RECT client{};
    GetClientRect(hwnd, &client);
    Canvas dc(hwnd, target, client, C_CANVAS);
    int width = logicalWidth(hwnd);
    int height = logicalHeight(hwnd);
    if (page == PAGE_STATUS) paintStatusPage(dc, width, height);
    else if (page == PAGE_MODELS) paintModelsPage(dc, width, height);
    else if (page == PAGE_USAGE) {
        paintUsageTable(dc, width, height, { usageRows_, usageScroll_,
            usagePageIdx_, usageTotalPages_, pagerX_, usageEmpty_, usageDragging_ });
    }
    else if(page == PAGE_CREDENTIALS) paintCredentialsPage(dc,width,height);
    else paintSettingsPage(dc, width, height);
}

void WindowController::paintPage(HWND hwnd, int page) {
    PAINTSTRUCT ps{};
    HDC target = BeginPaint(hwnd, &ps);
    renderPageContent(target, hwnd, page);
    EndPaint(hwnd, &ps);
}

void WindowController::layoutAll(HWND hwnd) {
    int width = logicalWidth(hwnd);
    int height = logicalHeight(hwnd);
    // macOS Sidebar 纵向导航
    const int navX = 14, navW = SIDEBAR_W - 28, navH = 40, navGap = 4;
    int navY = 76;
    place(hwnd, navStatus_, { navX, navY, navW, navH }); navY += navH + navGap;
    place(hwnd, navModels_, { navX, navY, navW, navH }); navY += navH + navGap;
    place(hwnd, navUsage_, { navX, navY, navW, navH }); navY += navH + navGap;
    place(hwnd, navCredentials_, { navX, navY, navW, navH }); navY += navH + navGap;
    place(hwnd, navSettings_, { navX, navY, navW, navH });
    place(hwnd, btnTheme_, { navX, std::max(navY + 24, height - 54), navW, 38 });
    const int pageW = std::max(1, width - SIDEBAR_W);
    place(hwnd, pageCredentials_, { SIDEBAR_W, 0, pageW, height });
    place(hwnd, pageModels_, { SIDEBAR_W, 0, pageW, height });
    place(hwnd, pageStatus_, { SIDEBAR_W, 0, pageW, height });
    place(hwnd, pageSettings_, { SIDEBAR_W, 0, pageW, height });
    place(hwnd, pageUsage_, { SIDEBAR_W, 0, pageW, height });
    layoutStatusPage();
    layoutModelsPage();
    layoutSettingsPage();
    layoutUsagePage();
    layoutCredentialsPage();
}

void WindowController::createNavControls(HWND hwnd) {
    navStatus_ = makeControl(hwnd, L"运行总览", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY,
                              IDC_NAV_STATUS);
    navModels_ = makeControl(hwnd, L"模型管理", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY,
                              IDC_NAV_MODELS);
    navUsage_ = makeControl(hwnd, L"使用记录", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY,
                             IDC_NAV_USAGE);
    navCredentials_ = makeControl(hwnd, L"凭据管理", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY,
                                  IDC_NAV_CREDENTIALS);
    navSettings_ = makeControl(hwnd, L"偏好设置", WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY,
                                IDC_NAV_SETTINGS);
    btnTheme_ = makeControl(hwnd, isDarkMode() ? L"切换浅色外观" : L"切换深色外观",
                            WS_VISIBLE | BS_OWNERDRAW | BS_NOTIFY, IDC_BTN_THEME);
}

void WindowController::createPages(HWND hwnd) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    pageStatus_ = CreateWindowExW(WS_EX_CONTROLPARENT, L"TraeRelayPage", L"", WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                                   0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kPageControlBase + PAGE_STATUS), instance, this);
    pageModels_ = CreateWindowExW(WS_EX_CONTROLPARENT, L"TraeRelayPage", L"", WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                                   0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kPageControlBase + PAGE_MODELS), instance, this);
    pageSettings_ = CreateWindowExW(WS_EX_CONTROLPARENT, L"TraeRelayPage", L"", WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                                     0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kPageControlBase + PAGE_SETTINGS), instance, this);
    pageUsage_ = CreateWindowExW(WS_EX_CONTROLPARENT, L"TraeRelayPage", L"", WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                                  0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kPageControlBase + PAGE_USAGE), instance, this);
    pageCredentials_ = CreateWindowExW(WS_EX_CONTROLPARENT,L"TraeRelayPage",L"",WS_CHILD|WS_CLIPSIBLINGS|WS_CLIPCHILDREN,
        0,0,0,0,hwnd,reinterpret_cast<HMENU>(kPageControlBase+PAGE_CREDENTIALS),instance,this);
    createCredentialsControls();
    createStatusControls();
    createModelsPageControls();
    createSettingsControls();
    createUsageControls();
    applyControlFonts(hwnd);
}

void WindowController::createUi(HWND hwnd) {
    if (uiCreated_ || snapshotMode_) return;
    rebuildFonts(hwnd);
    createNavControls(hwnd);
    createPages(hwnd);
    layoutAll(hwnd);
    setPage(activePage_);
    refreshStatusPage(hwnd);
    uiCreated_ = true;
}

void WindowController::destroyUi() {
    if (!uiCreated_) return;
    KillTimer(hwnd_, kTimerSavedHint);
    KillTimer(hwnd_, kTimerCreditsHint);
    KillTimer(hwnd_, kTimerApiKeyHint);
    if (endpointTooltips_) {
        DestroyWindow(endpointTooltips_);
        endpointTooltips_ = nullptr;
    }
    if(pageCredentials_)DestroyWindow(pageCredentials_);
    if(navCredentials_)DestroyWindow(navCredentials_);
    if(pageModels_)DestroyWindow(pageModels_);
    if(navModels_)DestroyWindow(navModels_);
    if(btnTheme_)DestroyWindow(btnTheme_);
    pageCredentials_=navCredentials_=pageModels_=navModels_=btnTheme_=nullptr;
    if (pageStatus_) DestroyWindow(pageStatus_);
    if (pageSettings_) DestroyWindow(pageSettings_);
    if (pageUsage_) DestroyWindow(pageUsage_);
    if (navStatus_) DestroyWindow(navStatus_);
    if (navUsage_) DestroyWindow(navUsage_);
    if (navSettings_) DestroyWindow(navSettings_);
    pageStatus_ = pageSettings_ = pageUsage_ = nullptr;
    navStatus_ = navUsage_ = navSettings_ = nullptr;
    usageRows_.clear();
    modelCatalogNames_.clear();
    modelCatalogCaps_.clear();
    previousCard_ = {};
    previousCardWindow_ = nullptr;
    catalogVersion_ = -1;
    releaseDrawingCache();
    deleteFonts();
    // 隐藏到托盘后主动让系统回收当前未驻留页面，降低任务管理器中的工作集。
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    uiCreated_ = false;
}

void WindowController::setPage(int page) {
    if (activePage_ == page && (GetWindowLongPtrW(pageHwnd(page), GWL_STYLE) & WS_VISIBLE))
        return;
    activePage_ = page;
    ShowWindow(pageCredentials_,page == PAGE_CREDENTIALS?SW_SHOW:SW_HIDE);
    InvalidateRect(navCredentials_,nullptr,FALSE);
    if(page == PAGE_CREDENTIALS) refreshCredentialsPage();
    ShowWindow(pageStatus_, page == PAGE_STATUS ? SW_SHOW : SW_HIDE);
    ShowWindow(pageModels_, page == PAGE_MODELS ? SW_SHOW : SW_HIDE);
    ShowWindow(pageSettings_, page == PAGE_SETTINGS ? SW_SHOW : SW_HIDE);
    ShowWindow(pageUsage_, page == PAGE_USAGE ? SW_SHOW : SW_HIDE);
    InvalidateRect(navStatus_, nullptr, FALSE);
    InvalidateRect(navModels_, nullptr, FALSE);
    InvalidateRect(navUsage_, nullptr, FALSE);
    InvalidateRect(navSettings_, nullptr, FALSE);
    InvalidateRect(hwnd_, nullptr, FALSE);
    if (page == PAGE_STATUS) {
        refreshStatusPage(hwnd_);
        refreshModelSettings(hwnd_);
        loadModelSelection(hwnd_);
    }
    if (page == PAGE_MODELS) refreshModelsPage();
    if (page == PAGE_USAGE) loadUsagePage(); // 进页即拉当前分页
}

} // namespace ui

