#pragma once
#include "ui/UiStyle.h"
#include <algorithm>

namespace ui::visual {
// ===== 几何单一事实源 =====
// 字段控件在其自绘外框内的矩形：EDIT 内缩 (10,4) 高 22，COMBO 内缩 (1,1) 高为下拉整体高。
// paint* 画外框与 layout* 放控件读同一份外框几何，不再各自硬编码、靠魔法偏移对齐。
R editCtrl(R box);
R comboCtrl(R box, int dropH);

// 列表行几何（行区顶部/行高/可见行数）：绘制、滚动条、滚轮步进同源
constexpr int kUsageTop = 126;
constexpr int kUsageRowH = 48;
int usageVisibleRows(int height);
struct ListScrollbar {
    R track{}, thumb{};
    int maxScroll = 0;
};
using UsageScrollbar = ListScrollbar;
ListScrollbar listScrollbar(int width, int top, int bottom, int visible, int rowCount, int scroll);
ListScrollbar usageScrollbar(int width, int height, int rowCount, int scroll);
// 凭据管理列表几何（行区顶部/行高/可见行数同源，底部与使用记录和侧栏对齐）
constexpr int kCredListTop = 286;
constexpr int kCredRowH = 56;
int credVisibleRows(int height);
ListScrollbar credScrollbar(int width, int height, int rowCount, int scroll);
// 模型管理列表几何（行区顶部/行高/可见行数同源，底部与使用记录和侧栏对齐）
constexpr int kModelListTop = 200;
constexpr int kModelRowH = 54;
int modelVisibleRows(int height);
ListScrollbar modelScrollbar(int width, int height, int rowCount, int scroll);
struct UsageCols {
    int x[6];
    int w[6];
};
UsageCols usageColumns(int width);

// 运行总览三张卡（账号卡同时用于局部刷新）
R endpointCard(int width);
R accountCard(int width);
R modelSettingsCard(int width);
// 状态页两个输入框外框（paint 画框与 layout 放控件同源）
R baseUrlBox(int width);
R apiKeyBox(int width);

// 设置页输入框外框
R portBox(int = 0);
R hourBox(int = 0);
R minuteBox(int = 0);


} // namespace ui::visual
