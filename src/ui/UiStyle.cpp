#include "ui/UiStyle.h"

namespace ui::visual {
namespace {
constexpr ThemePalette kLightTheme = {
    RGB(255, 255, 255), // bg
    RGB(242, 242, 247), // bgSecondary
    RGB(255, 255, 255), // bgTertiary
    RGB(229, 229, 234), // bgElevated
    RGB(29, 29, 31),    // label
    RGB(110, 110, 115), // labelSecondary
    RGB(174, 174, 178), // labelTertiary
    RGB(209, 209, 214), // separator
    RGB(0, 122, 255),   // tint (#007AFF)
    RGB(0, 102, 204),   // tintHover (#0066CC)
    RGB(0, 85, 179),    // tintPress
    RGB(229, 241, 255), // tintSoft
    RGB(255, 255, 255), // onTint
    RGB(52, 199, 89),   // success (#34C759)
    RGB(255, 149, 0),   // warning (#FF9500)
    RGB(255, 59, 48),   // danger (#FF3B30)
    RGB(255, 236, 235), // dangerSoft
    RGB(255, 214, 211), // dangerPress
    RGB(229, 229, 234), // segmentTrack
    RGB(255, 255, 255), // segmentThumb
    RGB(209, 209, 214), // toggleOff
    RGB(255, 255, 255), // toggleThumb
    RGB(249, 249, 251), // rowStripe
    RGB(235, 235, 240), // buttonPress
    RGB(242, 242, 247), // disabledBg
    RGB(174, 174, 178), // disabledText
    RGB(153, 202, 255), // disabledAccent
    RGB(29, 29, 31),    // tokNum
    RGB(52, 199, 89),   // tokIn
    RGB(175, 82, 222),  // tokOut (#AF52DE)
    RGB(0, 122, 255),   // tokBox
    RGB(0, 102, 204),   // tokCache
};

constexpr ThemePalette kDarkTheme = {
    RGB(0, 0, 0),       // bg
    RGB(28, 28, 30),    // bgSecondary (#1C1C1E)
    RGB(44, 44, 46),    // bgTertiary (#2C2C2E)
    RGB(58, 58, 60),    // bgElevated (#3A3A3C)
    RGB(245, 245, 247), // label
    RGB(152, 152, 159), // labelSecondary
    RGB(99, 99, 102),   // labelTertiary
    RGB(56, 56, 58),    // separator (#38383A)
    RGB(10, 132, 255),  // tint (#0A84FF)
    RGB(64, 156, 255),  // tintHover
    RGB(0, 113, 227),   // tintPress
    RGB(20, 50, 82),    // tintSoft
    RGB(255, 255, 255), // onTint
    RGB(48, 209, 88),   // success (#30D158)
    RGB(255, 159, 10),  // warning (#FF9F0A)
    RGB(255, 69, 58),   // danger (#FF453A)
    RGB(61, 28, 27),    // dangerSoft
    RGB(92, 36, 35),    // dangerPress
    RGB(44, 44, 46),    // segmentTrack
    RGB(72, 72, 74),    // segmentThumb
    RGB(57, 57, 61),    // toggleOff
    RGB(255, 255, 255), // toggleThumb
    RGB(36, 36, 38),    // rowStripe
    RGB(58, 58, 60),    // buttonPress
    RGB(36, 36, 38),    // disabledBg
    RGB(99, 99, 102),   // disabledText
    RGB(42, 78, 122),   // disabledAccent
    RGB(245, 245, 247), // tokNum
    RGB(48, 209, 88),   // tokIn
    RGB(191, 90, 242),  // tokOut (#BF5AF2)
    RGB(10, 132, 255),  // tokBox
    RGB(100, 181, 255), // tokCache
};

bool gInitialized = false;
bool gDarkMode = false;
} // namespace

bool detectSystemDarkMode() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr,
                         reinterpret_cast<LPBYTE>(&value), &size);
        RegCloseKey(key);
    }
    return value == 0;
}

bool isDarkMode() {
    if (!gInitialized) {
        gDarkMode = detectSystemDarkMode();
        gInitialized = true;
    }
    return gDarkMode;
}

void setDarkMode(bool dark) {
    gDarkMode = dark;
    gInitialized = true;
}

void toggleDarkMode() {
    setDarkMode(!isDarkMode());
}

const ThemePalette& theme() {
    return isDarkMode() ? kDarkTheme : kLightTheme;
}

} // namespace ui::visual
