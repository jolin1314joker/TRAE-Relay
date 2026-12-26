#include "window/WindowController.h"
#include "app/Config.h"
#include "app/Service.h"
#include "common/Crypto.h"
#include "ui/Dpi.h"
#include <algorithm>
#include <chrono>
#include <ctime>
#include <windowsx.h>

namespace ui {
using namespace visual;

namespace {
void releaseCredentialNameFocus(HWND page, HWND target) {
    HWND focused = GetFocus();
    if (!focused || !page || GetParent(focused) != page) return;
    const int id = GetDlgCtrlID(focused);
    if (id >= IDC_CRED_NAME && id < IDC_CRED_NAME + CRED_PAGE_SIZE)
        SetFocus(target); // 触发已有 EN_KILLFOCUS 保存名称并移除编辑光标。
}
}

LRESULT WindowController::handlePageMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    int page = GetDlgCtrlID(hwnd) - kPageControlBase;
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paintPage(hwnd, page);
        return 0;
    case WM_PRINTCLIENT:
        renderPageContent(reinterpret_cast<HDC>(wp), hwnd, page);
        return 0;
    case WM_MOUSEWHEEL: {
        short delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (!delta) break;
        if (page == PAGE_USAGE && !usageRows_.empty()) {
            scrollUsageTo(usageScroll_ + (delta > 0 ? -2 : 2));
            return 0;
        }
        if (page == PAGE_CREDENTIALS && !credentialRows_.empty()) {
            const int pageSize = credVisibleRows(logicalHeight(hwnd));
            const int pages = std::max(1, ((int)credentialRows_.size() + pageSize - 1) / pageSize);
            const int next = std::clamp(credentialPage_ + (delta > 0 ? -1 : 1), 0, pages - 1);
            if (next != credentialPage_) {
                releaseCredentialNameFocus(hwnd, hwnd);
                credentialPage_ = next;
                refreshCredentialsPage();
            }
            return 0;
        }
        if (page == PAGE_MODELS && !modelPageRows_.empty()) {
            const int pageSize = modelVisibleRows(logicalHeight(hwnd));
            const int pages = std::max(1, ((int)modelPageRows_.size() + pageSize - 1) / pageSize);
            const int next = std::clamp(modelPage_ + (delta > 0 ? -1 : 1), 0, pages - 1);
            if (next != modelPage_) {
                modelPage_ = next;
                refreshModelsPage();
            }
            return 0;
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        if (page == PAGE_CREDENTIALS) {
            releaseCredentialNameFocus(hwnd, hwnd);
            return 0;
        }
        if (page != PAGE_USAGE) break;
        const auto bar = usageScrollbar(logicalWidth(hwnd), logicalHeight(hwnd),
            static_cast<int>(usageRows_.size()), usageScroll_);
        const UINT dpiValue = dpi::forWindow(hwnd);
        const int x = MulDiv(GET_X_LPARAM(lp), 96, dpiValue);
        const int y = MulDiv(GET_Y_LPARAM(lp), 96, dpiValue);
        // 视觉宽度 8 DIP，命中区向两侧各扩 6 DIP，方便拖动。
        if (bar.maxScroll <= 0 || x < bar.track.x - 6 || x >= bar.track.x + bar.track.w + 6 ||
            y < bar.track.y || y >= bar.track.y + bar.track.h) break;
        if (y >= bar.thumb.y && y < bar.thumb.y + bar.thumb.h) {
            usageDragOffset_ = y - bar.thumb.y;
            usageDragging_ = true;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else {
            const int step = usageVisibleRows(logicalHeight(hwnd));
            scrollUsageTo(usageScroll_ + (y < bar.thumb.y ? -step : step));
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (page == PAGE_USAGE && usageDragging_) {
            const auto bar = usageScrollbar(logicalWidth(hwnd), logicalHeight(hwnd),
                static_cast<int>(usageRows_.size()), usageScroll_);
            const int travel = bar.track.h - bar.thumb.h;
            const int y = MulDiv(GET_Y_LPARAM(lp), 96, dpi::forWindow(hwnd));
            if (travel > 0)
                scrollUsageTo(MulDiv(std::clamp(y - usageDragOffset_ - bar.track.y, 0, travel), bar.maxScroll, travel));
            return 0;
        }
        break;
    case WM_SHOWWINDOW:
        if (wp) break;
        [[fallthrough]];
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        if (page == PAGE_USAGE && usageDragging_) {
            usageDragging_ = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_COMMAND:
    case WM_NOTIFY:
    case WM_DRAWITEM:
        return SendMessageW(hwnd_, msg, wp, lp);
    case WM_MEASUREITEM: {
        // 控件创建期间同步发出，此时主窗句柄可能尚未赋值，直接在页面处理
        auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        measureControl(hwnd, measure);
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        return colorControl(msg, reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp),
                            brCanvas_, brSurface_);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT WindowController::handleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto& cfg = Config::instance();
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_NCLBUTTONDOWN:
        releaseCredentialNameFocus(pageCredentials_, hwnd);
        break;
    case WM_MOUSEWHEEL: {
        short delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (!delta) break;
        if (activePage_ == PAGE_CREDENTIALS && !credentialRows_.empty()) {
            const int pageSize = credVisibleRows(logicalHeight(pageCredentials_));
            const int pages = std::max(1, ((int)credentialRows_.size() + pageSize - 1) / pageSize);
            const int next = std::clamp(credentialPage_ + (delta > 0 ? -1 : 1), 0, pages - 1);
            if (next != credentialPage_) {
                releaseCredentialNameFocus(pageCredentials_, pageCredentials_);
                credentialPage_ = next;
                refreshCredentialsPage();
            }
            return 0;
        }
        if (activePage_ == PAGE_USAGE && !usageRows_.empty()) {
            scrollUsageTo(usageScroll_ + (delta > 0 ? -2 : 2));
            return 0;
        }
        if (activePage_ == PAGE_MODELS && !modelPageRows_.empty()) {
            const int pageSize = modelVisibleRows(logicalHeight(pageModels_));
            const int pages = std::max(1, ((int)modelPageRows_.size() + pageSize - 1) / pageSize);
            const int next = std::clamp(modelPage_ + (delta > 0 ? -1 : 1), 0, pages - 1);
            if (next != modelPage_) {
                modelPage_ = next;
                refreshModelsPage();
            }
            return 0;
        }
        break;
    }
    case WM_CREATE: {
        hwnd_ = hwnd;
        // 快照模式：窗口只作渲染宿主，初始化由 runSnapshot 显式执行，
        // 服务/定时器/网络线程一概不起。
        if (snapshotMode_) return 0;
        configureTitleBar(hwnd);
        SetTimer(hwnd, kTimerSecond, 1000, nullptr);
        // 程序开启即自动启动本地服务，不再提供手动启停入口
        {
            std::string svcError;
            if (!service::start(svcError))
                MessageBoxA(hwnd, svcError.c_str(), "服务启动失败", MB_ICONERROR);
            if (!startMinimized_) {
                createUi(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        // 模型目录后台刷新（SWR，不阻塞窗口创建）
        if (!AccountPool::instance().accounts().empty()) {
            startupWorker_ = std::jthread([](std::stop_token stop) {
                auto& pool = AccountPool::instance();
                auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
                while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
                    auto account = pool.acquire(250);
                    if (!account) continue;
                    if (!stop.stop_requested()) pool.refreshCredits();
                    pool.release(account, true, 0);
                    break;
                }
            });
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize.x = s(hwnd, 960);
        info->ptMinTrackSize.y = s(hwnd, 700);
        return 0;
    }
    case WM_SETTINGCHANGE:
        if (!themeManual_ && lp && wcscmp(reinterpret_cast<LPCWSTR>(lp), L"ImmersiveColorSet") == 0) {
            setDarkMode(detectSystemDarkMode());
            applyTheme(hwnd);
        }
        break;
    case WM_DPICHANGED: {
        RECT* suggested = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (uiCreated_) {
            rebuildFonts(hwnd);
            layoutAll(hwnd);
        }
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        return 0;
    }
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            releaseDrawingCache();
            return 0;
        }
        if (pageStatus_) layoutAll(hwnd);
        return 0;
    case WM_SHOWWINDOW:
        if (!wp) destroyUi();
        else {
            createUi(hwnd);
            statusTick_ = 0; // 恢复后下一次定时器立即补齐当前页数据。
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            rc.right = std::min<LONG>(rc.right, s(hwnd, SIDEBAR_W));
            Canvas canvas(hwnd, dc, rc, C_INK);
            renderChrome(canvas, hwnd);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: {
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        bounds.right = std::min<LONG>(bounds.right, s(hwnd, SIDEBAR_W));
        Canvas canvas(hwnd, reinterpret_cast<HDC>(wp), bounds, C_INK);
        renderChrome(canvas, hwnd);
        return 0;
    }
    case WM_DRAWITEM: {
        auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (draw->CtlType == ODT_COMBOBOX) drawOwnerCombo(draw);
        else {
            int id = static_cast<int>(draw->CtlID);
            const CtrlDef* def = ctrlDef(id);
            ButtonState state;
            if (def) {
                if (def->kind == Ck::NavTab) state.selected = def->page == activePage_;
                else if (def->kind == Ck::EffortBtn) state.selected = effortFromId(id) == effort_;
                else if (def->kind == Ck::Check) state.checked = isChecked(id);
                else if (def->kind == Ck::PagerSlot) {
                    if (def->page == PAGE_CREDENTIALS) {
                        int page = credentialSlotPage_[id - IDC_CRED_SLOT0];
                        state.selected = page > 0 && page - 1 == credentialPage_;
                    } else if (def->page == PAGE_MODELS) {
                        int page = modelSlotPage_[id - IDC_MOD_SLOT0];
                        state.selected = page > 0 && page - 1 == modelPage_;
                    } else {
                        int page = pagerSlotPage_[id - IDC_PAGER_SLOT0];
                        state.selected = page > 0 && page - 1 == usagePageIdx_;
                    }
                }
            }
            drawOwnerButton(draw, state);
        }
        return TRUE;
    }
    case WM_MEASUREITEM: {
        auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        measureControl(hwnd, measure);
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        const CtrlDef* def = ctrlDef(id);
        if (credentialCommand(id,code,reinterpret_cast<HWND>(lp))) return 0;
        if (modelsCommand(id,code,reinterpret_cast<HWND>(lp))) return 0;
        if (id == IDC_BTN_THEME && code == BN_CLICKED) {
            themeManual_ = true;
            toggleDarkMode();
            applyTheme(hwnd);
            return 0;
        }
        if (def && def->kind == Ck::NavTab && code == BN_CLICKED) setPage(def->page);
        else if (id == IDC_BTN_PAGE_PREV && code == BN_CLICKED) {
            if (usagePageIdx_ > 0) { usagePageIdx_--; usageScroll_ = 0; loadUsagePage(); }
        } else if (id == IDC_BTN_PAGE_NEXT && code == BN_CLICKED) {
            if (usageHasMore_) { usagePageIdx_++; usageScroll_ = 0; loadUsagePage(); }
        } else if (def && def->kind == Ck::PagerSlot && code == BN_CLICKED) {
            const int pageNumber = pagerSlotPage_[id - IDC_PAGER_SLOT0];
            if (pageNumber > 0 && pageNumber - 1 != usagePageIdx_) {
                usagePageIdx_ = pageNumber - 1;
                usageScroll_ = 0;
                loadUsagePage();
            }
        }
        else if ((id == IDC_BTN_COPYURL || id == IDC_BTN_COPY) && code == BN_CLICKED) {
            if (id == IDC_BTN_COPY && !applyApiKeyEdit(hwnd)) return 0;
            std::wstring payload = id == IDC_BTN_COPYURL ? baseUrlText() : toWide(cfg.apiKey);
            if (OpenClipboard(hwnd)) {
                EmptyClipboard();
                HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (payload.size() + 1) * sizeof(wchar_t));
                if (memory) {
                    memcpy(GlobalLock(memory), payload.c_str(), (payload.size() + 1) * sizeof(wchar_t));
                    GlobalUnlock(memory);
                    SetClipboardData(CF_UNICODETEXT, memory);
                }
                CloseClipboard();
            }
        } else if (id == IDC_BTN_RESETKEY && code == BN_CLICKED) {
            if (saveApiKeySettings(hwnd, crypto::genApiKey(), cfg.allowAnyApiKey))
                showApiKeyHint(hwnd, L"新密钥已生成");
        } else if (id == IDC_CHK_ANYKEY && code == BN_CLICKED) {
            if (applyApiKeyEdit(hwnd)) saveApiKeySettings(hwnd, cfg.apiKey, !cfg.allowAnyApiKey);
        } else if (id == IDC_ED_APIKEY && code == EN_KILLFOCUS) {
            applyApiKeyEdit(hwnd);
            invalidateField(pageStatus_, reinterpret_cast<HWND>(lp));
        } else if (id == IDC_BTN_CREDITS && code == BN_CLICKED) {
            if (creditsRunning_.exchange(true)) return 0;
            setControlText(GetDlgItem(pageStatus_, IDC_BTN_CREDITS), L"刷新中...");
            InvalidateRect(GetDlgItem(pageStatus_, IDC_BTN_CREDITS), nullptr, FALSE);
            creditsWorker_ = std::jthread([hwnd] {
                AccountPool::instance().refreshCredits();
                PostMessageW(hwnd, WM_APP_CREDITS_DONE, 0, 0);
            });
        } else if (id == IDC_BTN_CHECKIN && code == BN_CLICKED) {
            auto accounts = AccountPool::instance().accounts();
            if (!accounts.empty() && accounts.front()->auth.isSaas()) {
                ShellExecuteW(hwnd, L"open", L"https://console.enterprise.trae.cn/personal/usage", nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            startCheckin(hwnd);
        } else if (id == IDC_CB_MODEL && code == CBN_SELCHANGE) {
            loadModelSelection(hwnd);
        } else if (def && def->kind == Ck::EffortBtn && code == BN_CLICKED) {
            if (!IsWindowEnabled(reinterpret_cast<HWND>(lp))) return 0;
            effort_ = effortFromId(id);
            for (int button : { IDC_BTN_EFF0, IDC_BTN_EFF1, IDC_BTN_EFF2 })
                InvalidateRect(GetDlgItem(pageStatus_, button), nullptr, FALSE);
            applyModelSettings(hwnd);
        } else if (def && def->kind == Ck::Check && code == BN_CLICKED) {
            toggleChecked(id);
            InvalidateRect(GetDlgItem(pageHwnd(def->page), id), nullptr, FALSE);
            if (id == IDC_CHK_MAX) applyModelSettings(hwnd);
            else applySettingsInstant(hwnd);
        } else if (def && def->kind == Ck::Edit && def->page == PAGE_SETTINGS &&
                   code == EN_KILLFOCUS) {
            applySettingsInstant(hwnd);
        } else if (def && (def->kind == Ck::Edit || def->kind == Ck::Combo) &&
                   (code == EN_SETFOCUS || code == EN_KILLFOCUS ||
                    code == CBN_SETFOCUS || code == CBN_KILLFOCUS)) {
            HWND page = pageHwnd(def->page);
            invalidateField(page, reinterpret_cast<HWND>(lp));
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == kTimerApiKeyHint) {
            KillTimer(hwnd, kTimerApiKeyHint);
            setControlText(GetDlgItem(pageStatus_, IDC_ST_KEYHINT), L"");
            return 0;
        }
        if (wp == kTimerSavedHint) {
            clearSavedHint(hwnd);
            return 0;
        }
        if (wp == kTimerCreditsHint) {
            restoreCreditsButton(hwnd);
            return 0;
        }
        if (wp == kTimerSecond) {
            tickSecond(hwnd);
            return 0;
        }
        return 0;
    case WM_APP_CHECKIN_DONE: {
        checkinRunning_ = false;
        if (lp == 1) {
            if (uiCreated_) { refreshCredentialsPage(); refreshStatusPage(hwnd); }
            return 0;
        }
        int result = static_cast<int>(static_cast<INT_PTR>(wp));
        checkinResult_ = result;
        if (uiCreated_) refreshStatusPage(hwnd);
        return 0;
    }
    case WM_APP_CREDITS_DONE:
        creditsRunning_ = false;
        if (uiCreated_) {
            setControlText(GetDlgItem(pageStatus_, IDC_BTN_CREDITS), L"用量已刷新");
            InvalidateRect(GetDlgItem(pageStatus_, IDC_BTN_CREDITS), nullptr, FALSE);
            SetTimer(hwnd, kTimerCreditsHint, 1500, nullptr); // 1.5s 后恢复按钮文字
            refreshStatusPage(hwnd);
        }
        return 0;
    case WM_APP_CRED_IMPORT_DONE:
        if (uiCreated_) {
            refreshCredentialsPage();
            refreshStatusPage(hwnd);
            if (credentialImportError_ && !credentialMessage_.empty()) {
                MessageBoxW(hwnd, toWide(credentialMessage_).c_str(), L"导入 TXT 账号", MB_OK | MB_ICONWARNING);
            }
            credentialImportError_ = false;
        }
        return 0;
    case WM_APP_MODEL_PROBE_DONE:
        if (uiCreated_) {
            refreshModelsPage();
        }
        return 0;
    case WM_APP_TRAY: {
        WORD event = LOWORD(lp);
        if (event == WM_CONTEXTMENU) showTrayMenu(hwnd);
        else if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
            showMainWindow(hwnd);   // 托盘单击固定唤出主窗口
        }
        return 0;
    }
    case WM_CLOSE:
        applyApiKeyEdit(hwnd);
        if (cfg.minimizeToTrayOnClose) {
            ShowWindow(hwnd, SW_HIDE);
            if (!trayAdded_) trayAdd(hwnd);
            if (!trayTipShown_) {
                trayTipShown_ = true;
                nid_.uFlags = NIF_INFO;
                wcscpy_s(nid_.szInfo, L"Trae Relay 仍在托盘运行，右键图标可退出。");
                wcscpy_s(nid_.szInfoTitle, L"Trae Relay");
                nid_.dwInfoFlags = NIIF_INFO;
                Shell_NotifyIconW(NIM_MODIFY, &nid_);
                nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            }
        } else {
            trayRemove();
            service::stop();
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerSecond);
        trayRemove();
        AccountPool::instance().usageFlushPending();
        service::stop();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace ui
