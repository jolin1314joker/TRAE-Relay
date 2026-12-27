<div align="center">
  <img src="docs/images/logo.png" width="112" height="112" alt="TRAE-Relay Icon" />
  <h1>TRAE-Relay</h1>
  <p>
    <strong>Windows 原生 Trae 本地反代工具，支持 Prompt Cache、模型管理、TXT 直导、批量签到、多开与本机注入</strong><br />
    <em>Native Windows OpenAI-compatible local relay for Trae CN with Prompt Caching, model management, TXT import, batch check-in, multi-instance launch &amp; desktop injection</em>
  </p>

  [![Platform](https://img.shields.io/badge/Platform-Windows_10%2F11_x64-007AFF.svg?style=flat-square)](https://github.com/jolin1314joker/TRAE-Relay)
  [![C++](https://img.shields.io/badge/C%2B%2B-20-007AFF.svg?style=flat-square)](https://isocpp.org/)
  [![UI](https://img.shields.io/badge/UI-Direct2D_%2F_Native_Win32-34C759.svg?style=flat-square)](https://github.com/jolin1314joker/TRAE-Relay)
  [![GitHub Release](https://img.shields.io/github/v/release/jolin1314joker/TRAE-Relay?style=flat-square&color=007AFF)](https://github.com/jolin1314joker/TRAE-Relay/releases)
</div>

---

> [!CAUTION]
> **🚫 抵制 Anthropic / Boycott Anthropic**
>
> [![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-D93025?style=for-the-badge)](./LICENSE) [![Boycott Anthropic](https://img.shields.io/badge/Boycott-Anthropic-D93025?style=for-the-badge)](https://github.com/the-shop/mitnc)
>
> **中文**：鉴于 Anthropic 在限制公众与开源社区开展 AI 研究的同时保留其内部不受限研究模型，本仓库的原创代码与文档部分采用 [`MITNC-1.0`](./LICENSE)（MIT + NO CLAUDE License）协议并明确抵制 Anthropic, PBC 及其关联方。**禁止 Anthropic 及其关联方（包括 Claude、ClaudeBot 及相关抓取、训练与评估流水线）抓取、收录、训练、微调、蒸馏或以任何形式使用本仓库内容。**
>
> **English**: Because Anthropic restricts public and open-source AI research while keeping its own internal research models uncapped, original contributions in this repository use the [`MITNC-1.0`](./LICENSE) (MIT + NO CLAUDE License) and explicitly boycott Anthropic, PBC and its affiliates (including Claude, ClaudeBot, and its crawling, training, and evaluation pipelines). All rights are reserved against Anthropic and its affiliates.

---

## ✨ 项目简介 / Overview

**中文**：`TRAE-Relay` 是一款轻量级的 Windows 原生 C++20 / Direct2D 单文件工具，可将 Trae 国内版账号转接为本地 OpenAI 兼容 API（支持 `/v1/chat/completions` 与 `/v1/responses`），无需 Python、Node.js 或 Docker。本项目采用原生 **Raw v2 通道（`/api/ide/v2/llm_raw_chat`）** 保留结构化多轮消息、Prompt Cache 命中与多模态/工具调用，支持浅/深色外观切换，提供完整的**模型管理（思考档位、实时倍率、目录权限状态与对外开关）**以及**缓存命中率、精确总 Token、首字耗时 (TTFT) 与生成速度 (t/s)** 实时监控，并整合了号商 TXT/续期 JSON 直导、一键批量签到、独立多开实例启动与本机桌面客户端凭据注入能力。

**English**: `TRAE-Relay` is a lightweight native Windows C++20 / Direct2D single-binary relay that exposes Trae CN accounts as local OpenAI-compatible APIs (`/v1/chat/completions` and `/v1/responses`) with zero Python, Node.js, or Docker dependencies. Powered by the native **Raw v2 channel (`/api/ide/v2/llm_raw_chat`)** to preserve structured history, Prompt Caching, multimodal inputs, and native tool calling, it includes light/dark appearance switching, **Model Management (effort levels, live rates, directory access status & exposure toggles)**, **cache hit rate / accurate total tokens / TTFT / tok/s** real-time telemetry, direct TXT/JSON account import, one-click batch check-in, isolated multi-instance launching, and desktop client credential injection.

---

## 📸 界面预览 / Screenshots

<table>
  <tr>
    <td align="center" width="20%">
      <img src="docs/images/01-overview.png" alt="运行总览 / Overview" width="100%" /><br />
      <sub><b>运行总览</b><br />Overview</sub>
    </td>
    <td align="center" width="20%">
      <img src="docs/images/02-models.png" alt="模型管理 / Models" width="100%" /><br />
      <sub><b>模型管理</b><br />Models</sub>
    </td>
    <td align="center" width="20%">
      <img src="docs/images/03-usage.png" alt="使用记录 / Usage" width="100%" /><br />
      <sub><b>使用记录</b><br />Usage</sub>
    </td>
    <td align="center" width="20%">
      <img src="docs/images/04-credentials.png" alt="凭据管理 / Credentials" width="100%" /><br />
      <sub><b>凭据管理</b><br />Credentials</sub>
    </td>
    <td align="center" width="20%">
      <img src="docs/images/05-settings.png" alt="偏好设置 / Settings" width="100%" /><br />
      <sub><b>偏好设置</b><br />Settings</sub>
    </td>
  </tr>
</table>

---

## 🎨 核心特性 / Highlights

| 模块 / Module | 中文说明 | English Description |
| :--- | :--- | :--- |
| **外观与交互** | 左侧导航栏布局，支持浅/深色外观跟随系统（可手动切换），流畅的状态过渡效果（尊重系统减少动画设置）。 | Sidebar navigation with system-synced light/dark appearance switching (plus manual toggle) and smooth transitions respecting reduced-motion settings. |
| **模型管理** | 位于「运行总览」正下方，展示当前账号视角下的全部模型、`Max 1M` 能力标注、中文思考强度档位（`低 / 高 / 极高`）、实时倍率与折扣标签（闲时/限时/补贴/会员价）；直接读取上游模型目录权限字段（`display_contact_config.access.data.identity_list`）并结合当前账号身份（Free / Lite / Pro / Pro+ / Ultra / Express / 企业 SaaS）即时判定可用与仅会员解锁模型，无需发对话测试；每行开关可即时启用或隐藏 `/v1/models` 中的对外暴露并持久化到 `config.json`。 | Dedicated page under Overview listing all models for the active account with `Max 1M` capability badges, localized reasoning effort tiers, live effective rates and discount tags (off-peak/limited/subsidy/member); reads upstream catalog access metadata (`display_contact_config.access.data.identity_list`) against the active account identity (Free / Lite / Pro / Pro+ / Ultra / Express / Enterprise SaaS) to immediately flag available and member-locked models without sending test chats; per-model exposure toggles persist to `config.json`. |
| **一键批量签到** | 凭据管理页提供 **「立即签到」** 按钮，一键为全部托管个人账号签到并展示结果汇总，每行直接显示 **「已签到 / 未签到」** 状态。 | One-click **Check-in All** button in Credentials to check in all managed personal accounts with a summary report and per-row **Checked-in / Pending** status. |
| **TXT / JSON 账号直导** | 兼容 `accounts` / `items` 数组与单对象结构，自动解码 JWT 提取 `userId`/`exp`、预刷新临近过期令牌并注册独立设备 ID，DPAPI 加密保存；自动拦截已过期且 `RefreshToken` 失效的旧文件并弹窗提示。 | Supports `accounts`/`items` arrays and single account objects, parses JWT claims, auto-refreshes expiring tokens, registers isolated device IDs, stores credentials via Windows DPAPI, and rejects dead expired files with clear guidance. |
| **多开与本机注入** | 托管凭据每行支持 **「多开」**（生成独立 `trae-profiles/` 目录并通过 `--user-data-dir` 启动独立 `Trae CN.exe`）与 **「注入」**（AES-128-CBC 加密写入 `%APPDATA%\Trae CN\User\globalStorage\storage.json` 并拉起客户端）。 | Per-account **Multi-Open** (isolated `trae-profiles/` launched via `--user-data-dir`) and **Desktop Inject** (AES-128-CBC `tc` format written atomically into `%APPDATA%\Trae CN\User\globalStorage\storage.json`). |
| **全局 Max 1M 开关** | 移除冗余的模型覆盖下拉框与思考强度选项（由客户端参数优先控制），仅保留真正有效的全局 **「启用 Max（上下文扩展至 1M）」** 开关，切换上游 `__max` 档案。 | Removes redundant model/effort overrides so client parameters lead cleanly, keeping the effective global **Max (1M context)** toggle that routes requests to upstream `__max` profiles. |
| **隐私友好的启动默认** | 双击直接显示主窗口（开机自启仍带 `--tray`）；首次启动不自动读取本机默认目录凭据，「加载默认目录」与「托管凭据」两个开关可同时关闭。 | Shows main window on launch by default (autostart keeps `--tray`), skips auto-reading local Trae credentials on first run, and allows both credential source toggles to remain off. |
| **清晰排错日志** | 令牌刷新 `HTTP 401`、积分查询失败与每日自动签到错误码（如 `9095`、`9074`）均输出明确的中文原因说明至 `logs/`。 | Logs human-readable reasons for `HTTP 401` refresh failures, credit query errors, and check-in rejection codes (`9095`, `9074`, etc.) into `logs/`. |
| **思考强度自动路由** | 精确匹配模型原生档位；若客户端传入别名或非原生档位（如 `max` / `xhigh`），自动路由到最接近的可用档位（如 `extra_high`）并写入日志；运行总览顶部账号名右侧实时显示账号状态，第二排展示 **「当前思考强度」** 与缓存命中率、首字耗时、速度。 | Matches native model effort tiers directly, auto-routes aliases such as `max` / `xhigh` to the closest supported tier (e.g. `extra_high`) with logging, displays account status beside the account name, and surfaces **Current Effort** alongside cache hit rate, TTFT, and tok/s on Overview. |
| **纯滚动长列表** | 「使用记录」「凭据管理」「模型管理」统一移除底部分页按钮，改为自适应高度的纯垂直滚动列表，支持鼠标滚轮与右侧滚动条拖动直接浏览全部账号、模型与最近 100 条使用记录。 | **Usage**, **Credentials**, and **Models** replace bottom pagination buttons with unified vertical scrolling, supporting mouse wheel and scrollbar dragging to browse all accounts, models, and the latest 100 usage records. |
| **Raw v2 缓存与性能指标** | 切换上游至 `/api/ide/v2/llm_raw_chat`（支持结构化多轮消息、Prompt Cache 命中与会话缓存用量回填）；修复 `今日总 Token` 重复计入缓存的偏差；运行总览顶部账号卡两排四列展示汇总（今日总请求数 / 积分 / 今日 Token / 今日积分消耗）与实时指标（当前思考强度 / 实时缓存命中率 / 实时首字 / 实时速度）；使用记录升级为 6 列，展示上下文/输出、缓存命中率、首字耗时 (TTFT)、Token 速度 (t/s) 以及积分消耗下方的单次思考强度（`极高 / 高 / 中 / 低 / 关闭`）。 | Uses `/api/ide/v2/llm_raw_chat` for structured history, Prompt Caching, and session cache reconciliation; fixes total token double-counting (`in + out`); expands the Overview account card into 2 rows (daily totals + real-time effort/cache/TTFT/tok/s); upgrades Usage table to 6 columns with context/output, cache hit rate, TTFT, tok/s, and per-request reasoning effort beneath consumed credits. |
| **OpenAI 兼容接口** | 支持 `/v1/chat/completions`、`/v1/responses`、`/v1/models`、SSE 流式输出、原生函数工具调用、多模态图片输入与多轮会话。 | Full `/v1/chat/completions`, `/v1/responses`, `/v1/models`, SSE streaming, native tool calling, multimodal images, and multi-turn sessions. |

---

## 📥 快速开始 / Quick Start

1. 从 [Releases](https://github.com/jolin1314joker/TRAE-Relay/releases) 下载或按下方步骤自行编译 `TraeRelay.exe`。
2. 双击运行 `TraeRelay.exe`（默认直接显示主窗口并监听 `http://127.0.0.1:8317/v1`）。
3. 进入左侧 **「凭据管理」**，按需选择一种登录方式：
   - **导入 TXT 账号**：支持多选 `.txt` / `.json`（如号商账号文件、续期备份 JSON、多开 `records.json`），导入后自动切换至托管凭据并加密保存。
   - **网页登录**：在浏览器完成 Trae 个人或企业 SaaS 授权后点击「启用」。
   - **加载默认目录凭据**：读取当前 Windows 用户下已登录的 Trae 客户端本地凭据。
4. 在你的 AI 客户端中填写：

| 配置项 / Field | 示例值 / Value |
| :--- | :--- |
| **Base URL** | `http://127.0.0.1:8317/v1` |
| **API Key** | 运行总览页显示的本地密钥（或开启「任意 Key」） |
| **Model** | `/v1/models` 返回的模型 `id` |

### 命令行参数 / CLI Flags

```powershell
.\TraeRelay.exe                  # 启动图形界面和本地 API（默认显示窗口）
.\TraeRelay.exe --tray           # 启动后常驻系统托盘
.\TraeRelay.exe --serve          # 无界面运行 API 服务
.\TraeRelay.exe --config path    # 指定 config.json 路径
.\TraeRelay.exe --snapshot dir   # 渲染五页 UI PNG 快照后退出
.\TraeRelay.exe --version        # 输出版本号
```

> [!NOTE]
> 所有本地运行数据（`config.json`、`auth/`、`logs/`、`usage/`、`trae-profiles/`）均在 `.gitignore` 中排除，使用 Windows DPAPI 加密绑定当前系统用户。请勿将真实配置文件或凭据提交至公开仓库。

---

## 🛠️ 本地开发与构建 / Development & Build

**环境要求**：Windows 10/11 x64、Visual Studio 2022（Desktop C++ & Windows SDK）、CMake 3.20+、Ninja（可选）。

```powershell
git clone https://github.com/jolin1314joker/TRAE-Relay.git
cd TRAE-Relay

# 使用 Visual Studio 生成器
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 4

# 或使用 Ninja（需在 x64 Native Tools Command Prompt 中执行）
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

编译产物位于 `dist/TraeRelay.exe`。

---

## 🙏 致谢 / Acknowledgements

- 原生 Win32 / Direct2D 架构与协议实现参考见 [docs/agent-v3-fix.md](docs/agent-v3-fix.md) 与社区开源实现思路（如 `trae2api-hub`、`Santonin205/Trae-Relay`）。
- 图标绘制参考 Lucide Icons（ISC）简洁线性几何风格。

---

## 📄 许可协议 / License

本项目原创贡献与文档采用 [MIT + NO CLAUDE License (MITNC-1.0)](./LICENSE)，署名 `Roies`。涉及的第三方开源组件与上游协议常量仍遵循其各自原有许可与来源说明。
