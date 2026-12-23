#pragma once
#include <windows.h>

namespace ui::visual {

// ===== Apple Human Interface Guidelines (HIG) 动态语义色系统 =====
// 1:1 映射 01-Apple-HIG.md 第三章浅色 / 深色双模式 Semantic Dynamic Colors。
struct ThemePalette {
    COLORREF bg;             // systemBackground
    COLORREF bgSecondary;    // secondarySystemBackground（分组画布 / 侧栏）
    COLORREF bgTertiary;     // tertiarySystemBackground（卡片 / 输入框 / 浮层）
    COLORREF bgElevated;     // 悬停 / 次级提亮层
    COLORREF label;          // 主文字
    COLORREF labelSecondary; // 次级说明文字
    COLORREF labelTertiary;  // 占位符 / 弱辅助
    COLORREF separator;      // 极细分隔线
    COLORREF tint;           // systemBlue 全局主强调色
    COLORREF tintHover;      // 主强调色悬停态
    COLORREF tintPress;      // 主强调色按下态
    COLORREF tintSoft;       // 浅色强调底（导航选中 / 选中态）
    COLORREF onTint;         // 主强调色上的文字
    COLORREF success;        // systemGreen
    COLORREF warning;        // systemOrange
    COLORREF danger;         // systemRed
    COLORREF dangerSoft;     // 破坏性按钮底色
    COLORREF dangerPress;    // 破坏性按钮按下态
    COLORREF segmentTrack;   // Apple Segmented Control 外槽
    COLORREF segmentThumb;   // Apple Segmented Control 选中滑块
    COLORREF toggleOff;      // Apple Toggle Switch 关闭态轨道
    COLORREF toggleThumb;    // Apple Toggle Switch 圆形滑块
    COLORREF rowStripe;      // 表格隔行底色
    COLORREF buttonPress;    // 次按钮按下态
    COLORREF disabledBg;     // 禁用底色
    COLORREF disabledText;   // 禁用文字
    COLORREF disabledAccent; // 禁用主按钮底色
    COLORREF tokNum;         // Token 数值
    COLORREF tokIn;          // Token 输入箭头
    COLORREF tokOut;         // Token 输出箭头
    COLORREF tokBox;         // Token 缓存图标
    COLORREF tokCache;       // Token 缓存数值
};

bool detectSystemDarkMode();
bool isDarkMode();
void setDarkMode(bool dark);
void toggleDarkMode();
const ThemePalette& theme();

// 动态颜色便捷宏（保持语义清晰，随浅/深色切换即时生效）
#define C_INK            (::ui::visual::theme().bgSecondary)
#define C_INK_PRESS      (::ui::visual::theme().bgElevated)
#define C_CANVAS         (::ui::visual::theme().bgSecondary)
#define C_SURFACE        (::ui::visual::theme().bgTertiary)
#define C_BORDER         (::ui::visual::theme().separator)
#define C_TEXT           (::ui::visual::theme().label)
#define C_MUTED          (::ui::visual::theme().labelSecondary)
#define C_TERTIARY       (::ui::visual::theme().labelTertiary)
#define C_BAR_TEXT       (::ui::visual::theme().label)
#define C_BAR_MUTED      (::ui::visual::theme().labelSecondary)
#define C_BUS_TRACK      (::ui::visual::theme().separator)
#define C_ACCENT         (::ui::visual::theme().tint)
#define C_ACCENT_SOFT    (::ui::visual::theme().tintSoft)
#define C_ACCENT_INK     (::ui::visual::theme().tint)
#define C_ACCENT_HOVER   (::ui::visual::theme().tintHover)
#define C_ACCENT_PRESS   (::ui::visual::theme().tintPress)
#define C_SUCCESS        (::ui::visual::theme().success)
#define C_CORAL          (::ui::visual::theme().danger)
#define C_DANGER_SOFT    (::ui::visual::theme().dangerSoft)
#define C_DANGER_PRESS   (::ui::visual::theme().dangerPress)
#define C_AMBER          (::ui::visual::theme().warning)
#define C_REQUEST        (::ui::visual::theme().tint)
#define C_QUEUED         (::ui::visual::theme().warning)
#define C_DISABLED_BG    (::ui::visual::theme().disabledBg)
#define C_DISABLED_TEXT  (::ui::visual::theme().disabledText)
#define C_DISABLED_ARROW (::ui::visual::theme().labelTertiary)
#define C_DISABLED_ACCENT (::ui::visual::theme().disabledAccent)
#define C_SELECTED_PRESS (::ui::visual::theme().bgElevated)
#define C_BUTTON_PRESS   (::ui::visual::theme().buttonPress)
#define C_CHECK_MARK     (::ui::visual::theme().onTint)
#define C_ROW_STRIPE     (::ui::visual::theme().rowStripe)
#define C_SEGMENT_TRACK  (::ui::visual::theme().segmentTrack)
#define C_SEGMENT_THUMB  (::ui::visual::theme().segmentThumb)
#define C_TOGGLE_OFF     (::ui::visual::theme().toggleOff)
#define C_TOGGLE_THUMB   (::ui::visual::theme().toggleThumb)
#define C_TOK_NUM        (::ui::visual::theme().tokNum)
#define C_TOK_IN         (::ui::visual::theme().tokIn)
#define C_TOK_OUT        (::ui::visual::theme().tokOut)
#define C_TOK_BOX        (::ui::visual::theme().tokBox)
#define C_TOK_CACHE      (::ui::visual::theme().tokCache)

struct R {
    int x;
    int y;
    int w;
    int h;
};

enum FontId { FBody, FSmall, FLabel, FTitle, FMetric, FBrand, FTab, FValue, FUsage, FMetricSemibold, FCount };
constexpr wchar_t kUiFontFace[] = L"Microsoft YaHei UI";
enum class FontUnit { Points, Pixels };
struct FontSpec {
    int size;
    int weight;
    const wchar_t* face;
    FontUnit unit = FontUnit::Points;
};
// Apple HIG 排版层级（中文自动回退 Microsoft YaHei UI，数字优先 Segoe UI）
constexpr FontSpec kFontSpecs[FCount] = {
    { 10, FW_NORMAL, kUiFontFace },                     // FBody
    { 9, FW_NORMAL, kUiFontFace },                      // FSmall
    { 10, FW_SEMIBOLD, kUiFontFace },                   // FLabel
    { 22, FW_SEMIBOLD, L"Segoe UI Variable Display" },  // FTitle
    { 20, FW_REGULAR, L"Segoe UI" },                    // FMetric
    { 13, FW_SEMIBOLD, L"Segoe UI Variable Display" },  // FBrand
    { 10, FW_MEDIUM, kUiFontFace },                     // FTab
    { 10, FW_NORMAL, L"Segoe UI" },                     // FValue
    { 13, FW_NORMAL, L"Segoe UI", FontUnit::Pixels },   // FUsage
    { 20, FW_SEMIBOLD, L"Segoe UI" },                   // FMetricSemibold
};

// 所有尺寸均为 96 DPI 逻辑像素，由 Canvas 或窗口布局在边界统一换算。
struct FieldMetrics {
    static constexpr int height = 36;
    static constexpr int editInsetX = 12, editInsetY = 7, editHeight = 22;
    static constexpr int comboItemHeight = 30;
    static constexpr int comboItemInsetLeft = 12, comboItemInsetRight = 10;
    static constexpr int comboArrowRight = 16;
    static constexpr int comboTextLeft = 12, comboTextRight = 30;
    static constexpr int comboArrowHalfWidth = 4;
    static constexpr int comboDropHeight = 240;
};
struct ButtonMetrics {
    static constexpr int corner = 10;
    static constexpr int cardCorner = 14;
    static constexpr int fieldCorner = 10;
    static constexpr int navCorner = 10;
    static constexpr int segmentCorner = 8;
    static constexpr int selectedPageCorner = 8;
    static constexpr int checkCorner = 10;
};
} // namespace ui::visual
