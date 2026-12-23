# Trae Relay 4011 修复说明（2026-12-22）

## 1. 现象

- 通过反代 `http://127.0.0.1:4546/v1/chat/completions` 发消息，返回 `429`：
  `{"error":{"message":"trae 4011: We're sorry, your requests have exceeded the rate limit. Please wait and try again later.","type":"rate_limit_error"}}`
- 同一个 Trae 账号在官方 Trae CN 3.4.42 客户端可以正常聊天。
- 反代日志里上游 HTTP 状态是 `200`，业务错误来自 SSE `event:error code=4011`，并且账号积分、模型表刷新都正常，说明令牌本身有效。

## 2. 排查过程与结论

### 2.1 令牌长度不是问题

- 官方客户端抓到的请求头里 `authorization: Cloud-IDE-JWT <token>` 的 token 为 **1004 个字符**（整个 Authorization 值 1018 字符）。
- 反代 `auth/*.dpapi` 解密出的 `accessToken` 也是 **1004 字符**；两者的 SHA-256 摘要一致，说明令牌本身没有问题。

### 2.2 旧/新设备 ID 不一致，但不是唯一原因

- 修复前反代保存的请求设备是旧值，而官方客户端运行期间的 `x-device-id` 已经变化（具体设备号不写入文档）。
- 根因：`Storage::readAhaDeviceId()` 之前只解 `aha\TinyStorage` 里的 tc 加密值，且 `RequestDevice::ensure()` 会优先使用已保存的旧 `requestDevice.deviceId`；官方客户端重启/清理后会从 TinyStorage 读取实时值，导致反代保存值滞后。
- 已修：`readAhaDeviceId` 先读 TinyStorage 实时值，失败才回退 override；`RequestDevice::ensure` 对 default 凭据每次同步实时 AHA ID。**但只改设备 ID 后反代仍然 4011，继续查请求格式。**

### 2.3 官方动态：请求体已做 masticate 加密

Trae CN 3.4.42 的 `harness.dll` 中有 `masticate` 请求加密逻辑，抓到的 `/api/agent/v3/*` 请求均带：

- `x-request-pin`：16 位十六进制（随机 8 字节）
- `x-requested-at`：秒级 Unix 时间戳字符串
- `x-requested-at-ms`：毫秒级时间戳
- `body`：不是明文 JSON，而是 `base64(nonce[12] || 密文 || tag[16])`

通过 Frida 对官方 `harness.dll` 做动态分析（函数入口 `RVA 0xE304810`，AES 初始化 `RVA 0x10a61dc0`）并与抓包逐字节比对确认：

| 项目 | 结论 |
| --- | --- |
| 算法 | AES-256-GCM |
| 基础 key（32 字节） | 官方客户端内置常量（实现见 `src/upstream/AgentV3.cpp` 的 `kAgentV3BaseKey`） |
| 每请求派生 key | `base_key[0:8] XOR pin_bytes` + `base_key[8:32]`（pin 按 `bytes.fromhex(x-request-pin)` 顺序异或） |
| nonce | 12 字节随机数，放在密文前 |
| AAD | `x-requested-at` 的 ASCII 字符串（例如 `"1797944171"`） |
| 输出 | `base64(nonce + ciphertext + tag)` |

验证证据：

- 从官方 `create_agent_task` 抓包用上述算法解密成功，得到完整 217999 字节明文的 agent 请求；
- 用自实现加密发出 `sync_history_state` 请求收到 `{"code":null,"message":"History state synced successfully"}`；
- 用自实现加密发出 `create_agent_task`，成功获得 `thought` 正常回复和 `token_usage`。

### 2.4 关键：官方对话已从 `llm_utils_chat` 切到 `create_agent_task`

只把旧 `/api/agent/v3/llm_utils_chat` 的请求体按上述方式加密后，反代仍返回 4011。抓包确认：

- 官方当前普通对话**不再调用** `llm_utils_chat`；该接口只剩标题生成（`usage="title_generation"`, `function="utils"`）等辅助用途。
- 官方实际链路为：
  1. `POST /api/agent/v3/create_agent_task`（server-run agent，SSE）
  2. `POST /api/agent/v3/workflow/start`（可选：记忆、摘要工作流）
  3. `POST /api/agent/v3/sync_history_state` / `query_history_state`（可选：历史同步）
- `create_agent_task` 的响应事件不是旧 `output/done`，而是 `agent_identity`、`task_created`、`model_config`、`agent_status`、`context_usage`、`history`、`metadata`、`timing_cost`、`thought`、`tool_call`、`token_usage`、`turn_completion` 等。
- 正文字段通常通过 `thought` 事件返回：
  - `reasoning_content`：思考增量
  - `thought`：正文增量（推理模型可能是先若干 reasoning 分片，最后一个 `thought` 是最终答复）
- 参考项目 `shuishuipingan/trae2api-hub`（2026-12-22 版本）也实现了同一个 `agent-v3` 协议，并给出了同样的 `DEFAULT_BASE_KEY_HEX`、AAD、随机 pin 方案；其 changelog 还记录了 `conversation_id` 卡死后会持续 4011 的问题。

## 3. 本次代码修改

### 3.1 设备指纹

- `src/accounts/Storage.cpp`：`Storage::readAhaDeviceId()` 优先从 `aha\TinyStorage` 解密实时 `device_id_str`，解析失败才读 `aha-device-id.override.json`。
- `src/accounts/RequestDevice.cpp`：`requestDevice::ensure()` 对本地默认目录凭据每次同步实时 AHA ID；只有读不到实时值时保留旧的账号注册设备资料。

### 3.2 AES-256-GCM

- `include/common/Crypto.h` / `src/common/Crypto.cpp`：新增 `crypto::aes256GcmEncrypt(key, nonce, aad, aadLen, in, len, out)`，基于 Windows CNG BCrypt（`BCRYPT_CHAIN_MODE_GCM`），输出 `ciphertext || tag`。

### 3.3 新 agent-v3 通道

- 新文件 `src/upstream/AgentV3.cpp`（已加入 `CMakeLists.txt`）：
  - `sealAgentV3Body()`：生成随机 pin/nonce/毫秒时间戳，派生 key 并 AES-256-GCM 加密请求体，输出 base64 body。
  - `flattenMessages()`：把 OpenAI/DSH 风格 messages 折叠为 agent-v3 的输入文本：`system/developer` 单独收集为 `custom_agent_prompt`，`user/assistant/tool` 以可读块拼入 prompt（assistant 工具调用、tool 结果也会带入上下文）。
  - `buildAgentV3Body()`：构造官方 `create_agent_task` 请求体（`agent_type=solo_agent`, `agent_version=v3`, `function=solo_agent`, `config_name`, `model_name`, `render_context.variables`, `extra.auth_token` 等），并把 `UpRequest.tools` 转换成 `mcp_tool_list`（`server_name=client`, `full_label=client_<name>`）和 `mcp_tool_name`。
  - `upstreamAgentV3()`：
    - 每次请求使用新 `conversation_id` / `session_id`（规避上游按 conversation_id 粘住的 4011）。
    - 请求头补齐 `x-request-pin`、`x-requested-at`、`x-requested-at-ms` 及官方 `x-app-version` 等。
    - SSE 处理：`thought` 的 `reasoning_content` → `UpEvent::Reason`，`thought` → `UpEvent::Text`；`output/message` 的 `content/response` → 文本；`tool_call` 按 `toolcall_id` 聚合，`turn_completion` 时统一下发 `UpEvent::ToolCall`（支持 `run_mcp` 包装还原）；`token_usage` 提取 usage 并回填。
    - 4011 且尚未输出正文时自动换一个新的 `conversation_id` 重试一次。
- `src/upstream/Upstream.cpp`：`upstreamDispatch` 个人账号改走 `upstreamAgentV3`，企业 SaaS 保留 `upstreamSolo`；401/1001 刷新令牌重试逻辑保留。
- `src/upstream/UpstreamSolo.cpp`：保留旧通道及同样已验证的 `masticate` 加密实现，供企业 SaaS 兼容路径使用。

## 4. 实机验证

验证环境：Windows，Trae CN 3.4.42（官方安装目录 `D:\Trae CN`），反代监听 `127.0.0.1:4546`，个人测试账号。

| 测试 | 结果 |
| --- | --- |
| 非流式 `minimax-m4`：用户 “只回复两个字：好的” | HTTP 200；content=`好的`；usage prompt=5116 / completion=3 |
| 流式 `minimax-m4` | HTTP 200，`text/event-stream`，逐字输出并正常 `[DONE]` |
| 多轮 `minimax-m4`：记住数字 742 后追问 | HTTP 200；content=`742`，说明历史折叠生效 |
| Max 模式 `deepseek-v4.1-flash-1214` | HTTP 200；content=`正常`，走 `deepseek-v4.1-flash-1214__max` |
| `glm-5.4` | HTTP 200；content=`正常` |
| 原生工具调用 `get_weather` | finish_reason=`tool_calls`；返回 `get_weather({"city":"上海"})` |
| tool 结果回灌（assistant tool_calls + tool 消息） | HTTP 200；模型回答 `上海今天晴，25°C。` |

同时日志显示每次请求均成功记录积分消耗和使用记录（例如 `使用记录: minimax-m4 输入 5119 输出 66 缓存 0 ...`）。

## 5. 已知边界

- 当前 `AgentV3.cpp` 的 `render_context.variables` 使用精简字段集合（实测足够让上游推理）。
- 工具调用参数聚合目前将 `tool_call` 事件中的 `arguments` 原文追加；实测单次工具调用与 tool 结果回灌正常，多段累计快照式参数仍可能需要进一步按 key 合并（可参考 `trae2api-hub` 的 `_merge_tool_args`）。
- 个人账号的 agent-v3 通道暂未实现图片/附件上传（`get_resource_upload_url` 三步上传），图片输入会转为占位文本；文本与工具调用可用。
- 企业 SaaS 账号仍走旧的 `upstreamSolo` 路径，本次未在 SaaS 账号上做实测。
- 基础 key、版本头、官方协议字段来自 2026-12-22 的 Trae CN 3.4.42 客户端；上游升级后若协议变更需重新抓包/调整。
- **本地运行数据不要随源码分发**：`config.json`（含本地 API Key）、`auth/`（DPAPI 凭据）、`logs/`、`usage/`、`build/`、`dist/` 以及抓包文件（可能含 token/本机设备信息）。
