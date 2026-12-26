#include "ui/UiControls.h"
#include "ui/Dpi.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <uxtheme.h>

namespace ui::visual {
namespace {
// ===== 轻量级 60fps Apple 风格控件动画状态（仅在动画进行中开定时器，静默 0% CPU）=====
constexpr UINT_PTR kAnimTimerId = 0x5452;
struct AnimState {
    float hover = 0.f;      // 0..1 悬停过渡
    float hoverTarget = 0.f;
    float check = 0.f;      // 0..1 开关滑块位置
    float checkTarget = 0.f;
    bool initialized = false;
    ULONGLONG lastTick = 0;
};
std::unordered_map<HWND, AnimState> gAnims;
bool clientAreaAnimEnabled() {
    BOOL enabled = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
    return enabled != FALSE;
}
COLORREF lerpColor(COLORREF a, COLORREF b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    auto ch = [t](int x, int y) { return static_cast<BYTE>(std::lround(x + (y - x) * t)); };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
}
int credRowIndex(int id) {
    for (int base : { IDC_CRED_ENABLE, IDC_CRED_DELETE, IDC_CRED_MULTI, IDC_CRED_INJECT, IDC_CRED_AUTOCHECKIN }) {
        if (id >= base && id < base + CRED_PAGE_SIZE) return id - base;
    }
    for (int base : { IDC_MOD_TOGGLE, IDC_MOD_PROBE }) {
        if (id >= base && id < base + MOD_PAGE_SIZE) return id - base;
    }
    return -1;
}
void startAnimTimer(HWND hwnd) {
    SetTimer(hwnd, kAnimTimerId, 16, nullptr);
}
void stepAnim(HWND hwnd) {
    auto it = gAnims.find(hwnd);
    if (it == gAnims.end()) { KillTimer(hwnd, kAnimTimerId); return; }
    auto& st = it->second;
    ULONGLONG now = GetTickCount64();
    float dt = st.lastTick ? std::clamp(float(now - st.lastTick), 1.f, 64.f) : 16.f;
    st.lastTick = now;
    // 指数平滑逼近（约 150-180ms 收敛，接近 Apple 阻尼曲线质感）
    float kHover = 1.f - std::exp(-dt / 45.f);
    float kCheck = 1.f - std::exp(-dt / 52.f);
    st.hover += (st.hoverTarget - st.hover) * kHover;
    st.check += (st.checkTarget - st.check) * kCheck;
    bool done = true;
    if (std::fabs(st.hoverTarget - st.hover) < 0.01f) st.hover = st.hoverTarget;
    else done = false;
    if (std::fabs(st.checkTarget - st.check) < 0.008f) st.check = st.checkTarget;
    else done = false;
    InvalidateRect(hwnd, nullptr, FALSE);
    if (done) {
        st.lastTick = 0;
        KillTimer(hwnd, kAnimTimerId);
    }
}
std::wstring windowText(HWND hwnd);
void sizeCombo(HWND hwnd) {
    const int height = s(hwnd, FieldMetrics::height);
    SendMessageW(hwnd, CB_SETITEMHEIGHT, 0, s(hwnd, FieldMetrics::comboItemHeight));
    RECT client{};
    GetClientRect(hwnd, &client);
    int itemHeight = static_cast<int>(SendMessageW(hwnd, CB_GETITEMHEIGHT, static_cast<WPARAM>(-1), 0));
    SendMessageW(hwnd, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1),
        std::max(1, itemHeight + height - static_cast<int>(client.bottom)));
}
constexpr CtrlDef kCtrlDefs[] = {
    { IDC_NAV_CREDENTIALS, Ck::NavTab, FTab, PAGE_CREDENTIALS },
    { IDC_BTN_THEME, Ck::ThemeBtn, FSmall, PAGE_STATUS },
    { IDC_CRED_DEFAULT, Ck::Check, FBody, PAGE_CREDENTIALS },
    { IDC_CRED_WEB, Ck::Check, FBody, PAGE_CREDENTIALS },
    { IDC_CRED_LOAD, Ck::Btn, FBody, PAGE_CREDENTIALS },
    { IDC_CRED_IMPORT, Ck::PrimaryBtn, FBody, PAGE_CREDENTIALS },
    { IDC_CRED_LOGIN, Ck::Btn, FBody, PAGE_CREDENTIALS },
    { IDC_CRED_REFRESH, Ck::Btn, FBody, PAGE_CREDENTIALS },
    { IDC_CRED_CHECKIN_ALL, Ck::Btn, FBody, PAGE_CREDENTIALS },
    { IDC_CRED_PREV, Ck::PagerBtn, FBody, PAGE_CREDENTIALS },
    { IDC_CRED_NEXT, Ck::PagerBtn, FBody, PAGE_CREDENTIALS },
    { IDC_NAV_STATUS, Ck::NavTab, FTab, PAGE_STATUS },
    { IDC_NAV_MODELS, Ck::NavTab, FTab, PAGE_MODELS },
    { IDC_NAV_USAGE, Ck::NavTab, FTab, PAGE_USAGE },
    { IDC_NAV_SETTINGS, Ck::NavTab, FTab, PAGE_SETTINGS },
    { IDC_MOD_REFRESH, Ck::Btn, FBody, PAGE_MODELS },
    { IDC_MOD_PROBE_ALL, Ck::PrimaryBtn, FBody, PAGE_MODELS },
    { IDC_MOD_PREV, Ck::PagerBtn, FBody, PAGE_MODELS },
    { IDC_MOD_NEXT, Ck::PagerBtn, FBody, PAGE_MODELS },
    { IDC_ED_BASEURL, Ck::Edit, FValue, PAGE_STATUS, baseUrlBox },
    { IDC_ED_APIKEY, Ck::Edit, FValue, PAGE_STATUS, apiKeyBox },
    { IDC_BTN_COPYURL, Ck::Btn, FBody, PAGE_STATUS, nullptr, ButtonIcon::Copy },
    { IDC_BTN_COPY, Ck::Btn, FBody, PAGE_STATUS, nullptr, ButtonIcon::Copy },
    { IDC_BTN_RESETKEY, Ck::Btn, FBody, PAGE_STATUS, nullptr, ButtonIcon::Regenerate },
    { IDC_CHK_ANYKEY, Ck::Check, FBody, PAGE_STATUS },
    { IDC_ST_KEYHINT, Ck::Static, FSmall, PAGE_STATUS },
    { IDC_BTN_CREDITS, Ck::Btn, FBody, PAGE_STATUS },
    { IDC_BTN_CHECKIN, Ck::PrimaryBtn, FBody, PAGE_STATUS },
    { IDC_CHK_MAX, Ck::Check, FBody, PAGE_STATUS },
    { IDC_ED_PORT, Ck::Edit, FValue, PAGE_SETTINGS, portBox },
    { IDC_CHK_LAN, Ck::Check, FBody, PAGE_SETTINGS },
    { IDC_CHK_AUTOSTART, Ck::Check, FBody, PAGE_SETTINGS },
    { IDC_CHK_STARTMIN, Ck::Check, FBody, PAGE_SETTINGS },
    { IDC_CHK_MINCLOSE, Ck::Check, FBody, PAGE_SETTINGS },
    { IDC_CHK_CHECKIN, Ck::Check, FBody, PAGE_SETTINGS },
    { IDC_ED_HOUR, Ck::Edit, FValue, PAGE_SETTINGS, hourBox },
    { IDC_ED_MINUTE, Ck::Edit, FValue, PAGE_SETTINGS, minuteBox },
    { IDC_CHK_LOGGING, Ck::Check, FBody, PAGE_SETTINGS },
    { IDC_BTN_PAGE_PREV, Ck::PagerBtn, FBody, PAGE_USAGE },
    { IDC_BTN_PAGE_NEXT, Ck::PagerBtn, FBody, PAGE_USAGE },
    { IDC_PAGER_SLOT0, Ck::PagerSlot, FBody, PAGE_USAGE },
    { IDC_PAGER_SLOT0 + 1, Ck::PagerSlot, FBody, PAGE_USAGE },
    { IDC_PAGER_SLOT0 + 2, Ck::PagerSlot, FBody, PAGE_USAGE },
    { IDC_PAGER_SLOT0 + 3, Ck::PagerSlot, FBody, PAGE_USAGE },
    { IDC_PAGER_SLOT0 + 4, Ck::PagerSlot, FBody, PAGE_USAGE },
    { IDC_PAGER_SLOT0 + 5, Ck::PagerSlot, FBody, PAGE_USAGE },
    { IDC_PAGER_SLOT0 + 6, Ck::PagerSlot, FBody, PAGE_USAGE },
};
}

const CtrlDef* ctrlDef(int id) {
    static const CtrlDef slot{IDC_CRED_SLOT0,Ck::PagerSlot,FBody,PAGE_CREDENTIALS};
    if(id>=IDC_CRED_SLOT0 && id<IDC_CRED_SLOT0+7)return &slot;
    static const CtrlDef modSlot{IDC_MOD_SLOT0,Ck::PagerSlot,FBody,PAGE_MODELS};
    if(id>=IDC_MOD_SLOT0 && id<IDC_MOD_SLOT0+7)return &modSlot;
    static const CtrlDef modToggle{IDC_MOD_TOGGLE,Ck::Check,FSmall,PAGE_MODELS};
    static const CtrlDef modProbe{IDC_MOD_PROBE,Ck::Btn,FSmall,PAGE_MODELS};
    if(id>=IDC_MOD_TOGGLE && id<IDC_MOD_TOGGLE+MOD_PAGE_SIZE)return &modToggle;
    if(id>=IDC_MOD_PROBE && id<IDC_MOD_PROBE+MOD_PAGE_SIZE)return &modProbe;
    static const CtrlDef name{IDC_CRED_NAME,Ck::Edit,FBody,PAGE_CREDENTIALS};
    static const CtrlDef enable{IDC_CRED_ENABLE,Ck::Btn,FBody,PAGE_CREDENTIALS};
    static const CtrlDef remove{IDC_CRED_DELETE,Ck::DestructiveBtn,FBody,PAGE_CREDENTIALS};
    static const CtrlDef autoCheckin{IDC_CRED_AUTOCHECKIN,Ck::Check,FSmall,PAGE_CREDENTIALS};
    static const CtrlDef multiOpen{IDC_CRED_MULTI,Ck::Btn,FBody,PAGE_CREDENTIALS};
    static const CtrlDef inject{IDC_CRED_INJECT,Ck::Btn,FBody,PAGE_CREDENTIALS};
    if(id>=IDC_CRED_AUTOCHECKIN && id<IDC_CRED_AUTOCHECKIN+CRED_PAGE_SIZE)return &autoCheckin;
    if(id>=IDC_CRED_NAME && id<IDC_CRED_NAME+CRED_PAGE_SIZE)return &name;
    if(id>=IDC_CRED_ENABLE && id<IDC_CRED_ENABLE+CRED_PAGE_SIZE)return &enable;
    if(id>=IDC_CRED_DELETE && id<IDC_CRED_DELETE+CRED_PAGE_SIZE)return &remove;
    if(id>=IDC_CRED_MULTI && id<IDC_CRED_MULTI+CRED_PAGE_SIZE)return &multiOpen;
    if(id>=IDC_CRED_INJECT && id<IDC_CRED_INJECT+CRED_PAGE_SIZE)return &inject;
    for (const auto& def : kCtrlDefs) if (def.id == id) return &def;
    return nullptr;
}

FontId controlFontId(int id) { const auto* def = ctrlDef(id); return def ? def->font : FBody; }
void setControlText(HWND control, const wchar_t* text) {
    if (control && windowText(control) != text) SetWindowTextW(control, text);
}

void enableControl(HWND control, bool enabled) {
    if (control && (IsWindowEnabled(control) != FALSE) != enabled) EnableWindow(control, enabled);
}

void applyControlFonts(HWND hwnd) {
    EnumChildWindows(hwnd, [](HWND child, LPARAM) -> BOOL {
        const auto* def = ctrlDef(GetDlgCtrlID(child));
        if (def) {
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(ctrlFont(def->font)), TRUE);
            if (def->kind == Ck::Combo) sizeCombo(child);
        }
        return TRUE;
    }, 0);
}

void placeField(HWND page, int id) {
    const auto* def = ctrlDef(id);
    if (!def || !def->fieldBox) return;
    R box = def->fieldBox(logicalWidth(page));
    place(page, GetDlgItem(page, id), def->kind == Ck::Combo ? comboCtrl(box, FieldMetrics::comboDropHeight) : editCtrl(box));
}

void invalidateField(HWND page, HWND control) {
    const auto* def = ctrlDef(GetDlgCtrlID(control));
    if (!def || !def->fieldBox) return;
    R box = def->fieldBox(logicalWidth(page));
    RECT frame = physRect(page, box.x, box.y, box.w, box.h);
    InvalidateRect(page, &frame, FALSE);
    InvalidateRect(control, nullptr, FALSE);
}

void measureControl(HWND parent, MEASUREITEMSTRUCT* measure) {
    if (measure->CtlType == ODT_COMBOBOX) measure->itemHeight = s(parent, FieldMetrics::comboItemHeight);
}

LRESULT colorControl(UINT, HDC dc, HWND, HBRUSH, HBRUSH surface) {
    SetBkColor(dc, C_SURFACE);
    SetTextColor(dc, C_TEXT);
    return reinterpret_cast<LRESULT>(surface);
}

namespace {
R boundsFor(HWND hwnd, RECT pixels) {
    UINT dpiValue = dpi::forWindow(hwnd);
    return {0, 0, MulDiv(pixels.right - pixels.left, 96, dpiValue),
                  MulDiv(pixels.bottom - pixels.top, 96, dpiValue)};
}
std::wstring windowText(HWND hwnd) {
    std::wstring text(GetWindowTextLengthW(hwnd) + 1, L'\0');
    GetWindowTextW(hwnd, text.data(), static_cast<int>(text.size()));
    text.resize(wcslen(text.c_str()));
    return text;
}
void comboLabel(HWND hwnd, Canvas& canvas, int index, R bounds, COLORREF color) {
    std::wstring text;
    LRESULT length = SendMessageW(hwnd, CB_GETLBTEXTLEN, index, 0);
    if (index >= 0 && length != CB_ERR) {
        text.resize(static_cast<size_t>(length) + 1);
        SendMessageW(hwnd, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text.data()));
        text.resize(static_cast<size_t>(length));
    }
    canvas.text(text, bounds, controlFontId(GetDlgCtrlID(hwnd)), color);
}
void paintCombo(HWND hwnd, HDC destination) {
    RECT pixels{};
    GetClientRect(hwnd, &pixels);
    Canvas canvas(hwnd, destination, pixels, C_SURFACE);
    R box = boundsFor(hwnd, pixels);
    bool focused = GetFocus() == hwnd;
    canvas.roundRect(box, float(ButtonMetrics::fieldCorner), C_SURFACE, focused ? C_ACCENT : C_BORDER, focused ? 2.f : 1.f);
    bool disabled = !IsWindowEnabled(hwnd);
    int selected = static_cast<int>(SendMessageW(hwnd, CB_GETCURSEL, 0, 0));
    comboLabel(hwnd, canvas, selected, {FieldMetrics::comboTextLeft, 0,
        box.w - FieldMetrics::comboTextLeft - FieldMetrics::comboTextRight, box.h},
        disabled ? C_DISABLED_TEXT : C_TEXT);
    float x = float(box.w - FieldMetrics::comboArrowRight), y = box.h / 2.f;
    float a = float(FieldMetrics::comboArrowHalfWidth);
    Point arrow[] = {{x - a, y - a / 2}, {x + a, y - a / 2}, {x, y + a / 2 + 1}};
    canvas.polyline(arrow, 3, disabled ? C_DISABLED_ARROW : C_MUTED, 1, true, true);
}
void paintStatic(HWND hwnd, HDC destination) {
    RECT pixels{};
    GetClientRect(hwnd, &pixels);
    const CtrlDef* def = ctrlDef(GetDlgCtrlID(hwnd));
    bool accent = def && def->kind == Ck::StaticAccent;
    Canvas canvas(hwnd, destination, pixels, accent ? C_CANVAS : C_SURFACE);
    bool right = (GetWindowLongPtrW(hwnd, GWL_STYLE) & SS_TYPEMASK) == SS_RIGHT;
    canvas.text(windowText(hwnd), boundsFor(hwnd, pixels), controlFontId(GetDlgCtrlID(hwnd)),
        accent ? C_ACCENT_INK : C_MUTED, {right ? TextAlign::Right : TextAlign::Left, TextVertical::Top, true});
}
void paintEdit(HWND hwnd, HDC destination) {
    RECT pixels{};
    GetClientRect(hwnd, &pixels);
    const int id=GetDlgCtrlID(hwnd);
    const bool accountName=id>=IDC_CRED_NAME && id<IDC_CRED_NAME+CRED_PAGE_SIZE;
    Canvas canvas(hwnd, destination, pixels, accountName && (id-IDC_CRED_NAME)%2 ? C_ROW_STRIPE : C_SURFACE);
    if(accountName && GetFocus()!=hwnd){
        canvas.text(windowText(hwnd),boundsFor(hwnd,pixels),FBody,IsWindowEnabled(hwnd)?C_TEXT:C_DISABLED_TEXT,{TextAlign::Center});
        return;
    }
    canvas.editText(hwnd);
}

LRESULT CALLBACK inputSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    auto kind = static_cast<Ck>(data);
    const int controlId = GetDlgCtrlID(hwnd);
    if (kind == Ck::Edit && controlId >= IDC_CRED_NAME && controlId < IDC_CRED_NAME + CRED_PAGE_SIZE) {
        if (msg == WM_GETDLGCODE && lp) {
            const auto* key = reinterpret_cast<const MSG*>(lp);
            if ((key->message == WM_KEYDOWN || key->message == WM_CHAR) && key->wParam == VK_RETURN)
                return DefSubclassProc(hwnd, msg, wp, lp) | DLGC_WANTMESSAGE;
        }
        if (msg == WM_KEYDOWN && wp == VK_RETURN) {
            SetFocus(GetParent(hwnd)); // EN_KILLFOCUS saves the edited account name.
            return 0;
        }
        if (msg == WM_CHAR && wp == VK_RETURN) return 0;
    }
    if (msg == WM_NCDESTROY) {
        releaseSurface(hwnd);
        RemoveWindowSubclass(hwnd, inputSubclass, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT || msg == WM_PRINT) {
        PAINTSTRUCT ps{};
        bool painting = msg == WM_PAINT;
        if (painting && kind == Ck::Edit) HideCaret(hwnd);
        HDC dc = painting ? BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(wp);
        if (kind == Ck::Combo) paintCombo(hwnd, dc);
        else if (kind == Ck::Edit) paintEdit(hwnd, dc);
        else paintStatic(hwnd, dc);
        if (painting) EndPaint(hwnd, &ps);
        if (painting && kind == Ck::Edit) ShowCaret(hwnd);
        return 0;
    }
    LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
    if (kind == Ck::Edit) {
        switch (msg) {
        case WM_CHAR: case WM_KEYDOWN: case WM_KEYUP: case WM_SETTEXT:
        case WM_SETFOCUS: case WM_KILLFOCUS: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
        case WM_MOUSEMOVE: case EM_SETSEL: case EM_REPLACESEL: case EM_SCROLLCARET:
        case WM_CUT: case WM_PASTE: case WM_CLEAR: case WM_UNDO: case EM_UNDO:
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        }
    }
    return result;
}
LRESULT CALLBACK buttonSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_MOUSEMOVE) {
        if (!GetPropW(hwnd, L"TraeHover")) {
            SetPropW(hwnd, L"TraeHover", reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            auto& st = gAnims[hwnd];
            st.hoverTarget = 1.f;
            if (clientAreaAnimEnabled()) { st.lastTick = GetTickCount64(); startAnimTimer(hwnd); }
            else st.hover = 1.f;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else if (msg == WM_MOUSELEAVE) {
        if (GetPropW(hwnd, L"TraeHover")) {
            RemovePropW(hwnd, L"TraeHover");
            auto& st = gAnims[hwnd];
            st.hoverTarget = 0.f;
            if (clientAreaAnimEnabled()) { st.lastTick = GetTickCount64(); startAnimTimer(hwnd); }
            else st.hover = 0.f;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else if (msg == WM_TIMER && wp == kAnimTimerId) {
        stepAnim(hwnd);
        return 0;
    } else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (msg == WM_NCDESTROY) {
        KillTimer(hwnd, kAnimTimerId);
        gAnims.erase(hwnd);
        RemovePropW(hwnd, L"TraeHover");
        releaseSurface(hwnd);
        RemoveWindowSubclass(hwnd, buttonSubclass, id);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}
}

HWND makeControl(HWND parent, const wchar_t* text, DWORD style, int id) {
    const CtrlDef* def = ctrlDef(id);
    if (!def) return nullptr;
    bool label = def->kind == Ck::Static || def->kind == Ck::StaticAccent;
    const wchar_t* name = def->kind == Ck::Edit ? L"EDIT" : def->kind == Ck::Combo ? L"COMBOBOX" : label ? L"STATIC" : L"BUTTON";
    if (!label) style |= WS_TABSTOP;
    HWND control = CreateWindowExW(0, name, text, WS_CHILD | WS_CLIPSIBLINGS | style, 0, 0, 0, 0,
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ctrlFont(def->font)), TRUE);
    SetWindowTheme(control, def->kind == Ck::Edit || def->kind == Ck::Combo ? L"" : L"Explorer", L"");
    if (def->kind == Ck::Combo) {
        SetWindowLongPtrW(control, GWL_STYLE, GetWindowLongPtrW(control, GWL_STYLE) & ~WS_BORDER);
        COMBOBOXINFO info{sizeof(info)};
        if (GetComboBoxInfo(control, &info)) SetWindowTheme(info.hwndList, L"Explorer", nullptr);
        sizeCombo(control);
    }
    if (def->kind == Ck::Combo || def->kind == Ck::Edit || label)
        SetWindowSubclass(control, inputSubclass, 1, static_cast<DWORD_PTR>(def->kind));
    else SetWindowSubclass(control, buttonSubclass, 1, 0);
    return control;
}

void paintField(Canvas& canvas, HWND page, int id) {
    const CtrlDef* def = ctrlDef(id);
    if (!def || !def->fieldBox || def->kind == Ck::Combo) return;
    R box = def->fieldBox(logicalWidth(page));
    bool focused = GetFocus() == GetDlgItem(page, id);
    canvas.roundRect(box, float(ButtonMetrics::fieldCorner), C_SURFACE, focused ? C_ACCENT : C_BORDER, focused ? 2.f : 1.f);
}

void drawOwnerCombo(const DRAWITEMSTRUCT* item) {
    if (!item || item->itemID == static_cast<UINT>(-1)) return;
    bool selected = (item->itemState & ODS_SELECTED) != 0;
    Canvas canvas(item->hwndItem, item->hDC, item->rcItem, selected ? C_ACCENT_SOFT : C_SURFACE);
    R box = boundsFor(item->hwndItem, item->rcItem);
    comboLabel(item->hwndItem, canvas, static_cast<int>(item->itemID),
        {FieldMetrics::comboItemInsetLeft, 0, box.w - FieldMetrics::comboItemInsetLeft - FieldMetrics::comboItemInsetRight, box.h},
        selected ? C_ACCENT_INK : C_TEXT);
}

void drawOwnerButton(const DRAWITEMSTRUCT* item, ButtonState state) {
    if (!item || item->CtlType != ODT_BUTTON) return;
    const CtrlDef* def = ctrlDef(static_cast<int>(item->CtlID));
    if (!def) return;
    Ck kind = def->kind;
    bool onSidebar = (kind == Ck::NavTab || kind == Ck::ThemeBtn);
    bool isPager = (kind == Ck::PagerSlot || kind == Ck::PagerBtn);
    bool isEffort = (kind == Ck::EffortBtn);
    int rowIdx = credRowIndex(static_cast<int>(item->CtlID));
    // 修复深色模式下凭据表奇数行按钮四角露出 C_SURFACE 矩形底块
    COLORREF base = onSidebar ? C_INK
        : isPager ? C_CANVAS
        : isEffort ? C_SEGMENT_TRACK
        : (rowIdx >= 0 && (rowIdx % 2) == 1) ? C_ROW_STRIPE
        : C_SURFACE;
    Canvas canvas(item->hwndItem, item->hDC, item->rcItem, base);
    R box = boundsFor(item->hwndItem, item->rcItem);
    bool pressed = (item->itemState & ODS_SELECTED) != 0;
    bool disabled = (item->itemState & ODS_DISABLED) != 0;
    bool focused = (item->itemState & ODS_FOCUS) != 0;
    auto& anim = gAnims[item->hwndItem];
    if (!anim.initialized) {
        anim.check = anim.checkTarget = state.checked ? 1.f : 0.f;
        anim.hover = anim.hoverTarget = (GetPropW(item->hwndItem, L"TraeHover") != nullptr && !disabled) ? 1.f : 0.f;
        anim.initialized = true;
    }
    float checkTarget = state.checked ? 1.f : 0.f;
    if (std::fabs(anim.checkTarget - checkTarget) > 0.001f) {
        anim.checkTarget = checkTarget;
        if (clientAreaAnimEnabled()) { anim.lastTick = GetTickCount64(); startAnimTimer(item->hwndItem); }
        else anim.check = checkTarget;
    }
    float hoverT = disabled ? 0.f : anim.hover;
    std::wstring label = windowText(item->hwndItem);

    // 侧边栏导航胶囊（macOS Sidebar 风格，平滑 Hover 过渡）
    if (kind == Ck::NavTab) {
        if (state.selected) {
            canvas.roundRect(box, float(ButtonMetrics::navCorner), C_ACCENT_SOFT, CLR_INVALID);
        } else if (pressed) {
            canvas.roundRect(box, float(ButtonMetrics::navCorner), C_INK_PRESS, CLR_INVALID);
        } else if (hoverT > 0.01f) {
            canvas.roundRect(box, float(ButtonMetrics::navCorner), lerpColor(C_INK, C_INK_PRESS, hoverT), CLR_INVALID);
        }
        canvas.text(label, {14, 0, box.w - 24, box.h}, state.selected ? FLabel : def->font,
            state.selected ? C_ACCENT_INK : C_BAR_TEXT, {TextAlign::Left});
        if (focused) canvas.focus(box, C_ACCENT);
        return;
    }
    // 侧边栏底部浅色 / 深色外观切换按钮
    if (kind == Ck::ThemeBtn) {
        COLORREF bg = pressed ? C_INK_PRESS : lerpColor(C_SURFACE, C_INK_PRESS, hoverT);
        canvas.roundRect(box, float(ButtonMetrics::navCorner), bg, C_BORDER, 1.f);
        canvas.text(label, box, def->font, C_TEXT, {TextAlign::Center});
        if (focused) canvas.focus(box, C_ACCENT);
        return;
    }
    // Apple Toggle Switch 胶囊开关（36x20 轨道 + 16px 滑块平滑弹性动画）
    if (kind == Ck::Check) {
        const int cy = box.h / 2;
        const int trackW = 36, trackH = 20;
        const bool isCompactCheck = (def->id >= IDC_CRED_AUTOCHECKIN && def->id < IDC_CRED_AUTOCHECKIN + CRED_PAGE_SIZE) ||
                                    (def->id >= IDC_MOD_TOGGLE && def->id < IDC_MOD_TOGGLE + MOD_PAGE_SIZE);
        R track{isCompactCheck ? (box.w - trackW) / 2 : 0, cy - trackH / 2, trackW, trackH};
        COLORREF activeTrack = pressed ? C_ACCENT_PRESS : C_SUCCESS;
        COLORREF offTrack = pressed ? C_BORDER : C_TOGGLE_OFF;
        COLORREF trackColor = disabled ? C_DISABLED_BG : lerpColor(offTrack, activeTrack, anim.check);
        canvas.roundRect(track, trackH / 2.f, trackColor, disabled ? C_BORDER : CLR_INVALID, 1.f);
        const int thumbD = 16;
        const float minX = float(track.x + 2);
        const float maxX = float(track.x + trackW - thumbD - 2);
        const int thumbX = static_cast<int>(std::lround(minX + (maxX - minX) * anim.check));
        canvas.ellipse({thumbX, cy - thumbD / 2, thumbD, thumbD}, C_TOGGLE_THUMB);
        if (!isCompactCheck || !label.empty()) {
            canvas.text(label, {trackW + 10, 0, box.w - trackW - 10, box.h}, def->font,
                disabled ? C_DISABLED_TEXT : C_TEXT, {TextAlign::Left});
        }
        if (focused) canvas.focus(box, C_ACCENT);
        return;
    }
    // Apple Segmented Control 分段项
    if (kind == Ck::EffortBtn) {
        if (state.selected) {
            R pill{box.x + 2, box.y + 2, box.w - 4, box.h - 4};
            canvas.roundRect(pill, float(ButtonMetrics::segmentCorner),
                pressed ? C_BUTTON_PRESS : C_SEGMENT_THUMB, C_BORDER, 0.5f);
            canvas.text(label, box, FLabel, disabled ? C_DISABLED_TEXT : C_TEXT, {TextAlign::Center});
        } else {
            if (hoverT > 0.01f || pressed) {
                R pill{box.x + 2, box.y + 2, box.w - 4, box.h - 4};
                canvas.roundRect(pill, float(ButtonMetrics::segmentCorner),
                    pressed ? C_BORDER : lerpColor(C_SEGMENT_TRACK, C_INK_PRESS, hoverT), CLR_INVALID);
            }
            canvas.text(label, box, def->font, disabled ? C_DISABLED_TEXT : lerpColor(C_MUTED, C_TEXT, hoverT), {TextAlign::Center});
        }
        if (focused) canvas.focus(box, C_ACCENT);
        return;
    }

    bool current = kind == Ck::PagerSlot && state.selected;
    bool primary = kind == Ck::PrimaryBtn;
    bool destructive = kind == Ck::DestructiveBtn;
    COLORREF background = C_SURFACE, border = C_BORDER, text = C_TEXT;
    float radius = float(ButtonMetrics::corner);
    if (current) {
        background = pressed ? C_ACCENT_PRESS : lerpColor(C_ACCENT, C_ACCENT_HOVER, hoverT);
        border = CLR_INVALID;
        text = C_CHECK_MARK;
        radius = float(ButtonMetrics::selectedPageCorner);
    } else if (primary) {
        background = disabled ? C_DISABLED_ACCENT : pressed ? C_ACCENT_PRESS : lerpColor(C_ACCENT, C_ACCENT_HOVER, hoverT);
        border = CLR_INVALID;
        text = C_CHECK_MARK;
        radius = box.h / 2.f;
    } else if (destructive) {
        background = disabled ? C_DISABLED_BG : pressed ? C_DANGER_PRESS : lerpColor(C_DANGER_SOFT, C_DANGER_PRESS, hoverT);
        border = CLR_INVALID;
        text = disabled ? C_DISABLED_TEXT : C_CORAL;
    } else if (disabled) {
        background = C_DISABLED_BG;
        border = C_BORDER;
        text = C_DISABLED_TEXT;
    } else if (pressed) {
        background = C_BUTTON_PRESS;
    } else {
        background = lerpColor(C_SURFACE, C_INK_PRESS, hoverT);
    }
    canvas.roundRect(box, radius, background, border, 1.f);
    if (kind == Ck::PagerBtn) {
        const float cx = box.x + box.w * 0.5f, cy = box.y + box.h * 0.5f;
        const float direction = (def->id == IDC_BTN_PAGE_PREV || def->id == IDC_CRED_PREV || def->id == IDC_MOD_PREV) ? -1.f : 1.f;
        const Point arrow[] = {
            {cx - direction * 3, cy - 5.5f},
            {cx + direction * 3, cy},
            {cx - direction * 3, cy + 5.5f}
        };
        canvas.polyline(arrow, 3, disabled ? C_DISABLED_ARROW : C_MUTED, 1.6f);
    } else if (def->icon != ButtonIcon::None) {
        canvas.icon(def->icon, box, text);
    } else {
        canvas.text(label, box, def->font, text, {TextAlign::Center});
    }
    if (focused) canvas.focus(box, C_ACCENT);
}

} // namespace ui::visual
