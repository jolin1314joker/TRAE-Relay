// AgentV3.cpp - Trae CN 3.4.42 agent-v3 通道（/api/agent/v3/create_agent_task）
//
// 背景：2026-12-22 起 Trae CN 客户端已把普通对话从旧的 llm_utils_chat
// 切到 create_agent_task（server-run agent）。旧接口的明文/加密请求只会得到
// HTTP 200 + SSE error 4011（ABNORMAL_ACCOUNT_LIMIT）；按官方新协议发送
// masticate 加密的 create_agent_task，才能拿到 thought/token_usage/
// turn_completion。本文件实现新通道，并把事件归一化到现有 UpSink。
#include "upstream/Upstream.h"
#include "accounts/AccountPool.h"
#include "common/Crypto.h"
#include "common/Log.h"
#include "common/Settings.h"
#include "common/SseParser.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace {

const char* kAgentV3Host = "https://api5-normal.mchost.guru";
const char* kAgentV3Path = "/api/agent/v3/create_agent_task";

// 与 UpstreamSolo.cpp 中保留的 masticate 常量相同（Trae 客户端内置 key）。
// 每个请求派生：key[0..7] ^= x-request-pin；AES-256-GCM AAD = x-requested-at。
const uint8_t kAgentV3BaseKey[32] = {
    0x61, 0x95, 0xf2, 0x4c, 0xa4, 0xd4, 0x30, 0xf8,
    0xa4, 0x83, 0x3d, 0xe7, 0xdb, 0x8d, 0xac, 0x37,
    0xd1, 0x48, 0xa0, 0x84, 0xe7, 0x46, 0x4a, 0x35,
    0x1f, 0xfa, 0x68, 0x58, 0x5c, 0x16, 0xb9, 0x55
};

struct SealedBody {
    std::string body;
    std::string pin;
    std::string requestedAt;
    std::string requestedAtMs;
};

bool sealAgentV3Body(const std::string& plaintext, SealedBody& out, std::string& error) {
    auto pinBytes = crypto::randomBytes(8);
    auto nonce = crypto::randomBytes(12);
    const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (nowMs <= 0 || pinBytes.size() != 8 || nonce.size() != 12) {
        error = "随机数或系统时间不可用";
        return false;
    }
    out.requestedAt = std::to_string(nowMs / 1000);
    out.requestedAtMs = std::to_string(nowMs);
    static const char* hexDigits = "0123456789abcdef";
    char pinHex[17]{};
    for (size_t i = 0; i < 8; ++i) {
        pinHex[i * 2] = hexDigits[pinBytes[i] >> 4];
        pinHex[i * 2 + 1] = hexDigits[pinBytes[i] & 0x0f];
    }
    out.pin.assign(pinHex, 16);
    uint8_t key[32];
    std::memcpy(key, kAgentV3BaseKey, sizeof(key));
    for (size_t i = 0; i < 8; ++i) key[i] ^= pinBytes[i];
    std::vector<uint8_t> cipher;
    if (!crypto::aes256GcmEncrypt(key, nonce.data(),
                                  reinterpret_cast<const uint8_t*>(out.requestedAt.data()),
                                  out.requestedAt.size(),
                                  reinterpret_cast<const uint8_t*>(plaintext.data()),
                                  plaintext.size(), cipher)) {
        error = "AES-256-GCM 加密失败";
        return false;
    }
    std::vector<uint8_t> envelope;
    envelope.reserve(nonce.size() + cipher.size());
    envelope.insert(envelope.end(), nonce.begin(), nonce.end());
    envelope.insert(envelope.end(), cipher.begin(), cipher.end());
    out.body = crypto::base64Encode(envelope);
    return true;
}

std::string randomHex(size_t bytes) {
    auto raw = crypto::randomBytes(bytes);
    static const char* hexDigits = "0123456789abcdef";
    std::string s;
    s.reserve(raw.size() * 2);
    for (uint8_t b : raw) {
        s += hexDigits[b >> 4];
        s += hexDigits[b & 0x0f];
    }
    return s;
}

std::string messageText(const ChatMessage& m) {
    std::string text;
    if (!m.parts.empty()) {
        for (const auto& part : m.parts) {
            if (part.type == MessagePart::Text) {
                if (!text.empty()) text += "\n";
                text += part.text;
            } else {
                if (!text.empty()) text += "\n";
                text += "[Image omitted in text fallback]";
            }
        }
    } else {
        text = m.content;
    }
    return text;
}

// 把 OpenAI/DSH 风格的消息历史折叠为 agent-v3 的 user_input / render input。
// 与参考项目 trae2api-hub 的 flatten_messages 行为一致：system 单独给
// custom_agent_prompt，其余角色按可读块放入 prompt。
struct FlattenedPrompt {
    std::string prompt;
    std::string systemPrompt;
    bool hasNonSystem = false;
};

FlattenedPrompt flattenMessages(const std::vector<ChatMessage>& messages, std::string& error) {
    FlattenedPrompt out;
    std::vector<std::string> systemParts;
    std::vector<std::string> blocks;
    std::map<std::string, std::string> toolNames;
    for (const auto& m : messages) {
        for (const auto& tc : m.toolCalls) {
            if (!tc.id.empty() && !tc.name.empty()) toolNames[tc.id] = tc.name;
        }
    }
    for (const auto& m : messages) {
        std::string role = m.role;
        for (auto& c : role) c = (char)tolower((unsigned char)c);
        std::string text = messageText(m);
        if (role == "system" || role == "developer") {
            if (!text.empty()) systemParts.push_back(std::move(text));
            continue;
        }
        out.hasNonSystem = true;
        if (role == "user") {
            blocks.push_back("User: " + text);
        } else if (role == "assistant") {
            std::string block = text.empty() ? "Assistant:" : "Assistant: " + text;
            for (const auto& tc : m.toolCalls) {
                if (tc.name.empty()) continue;
                block += "\n[Assistant called tool " + tc.name + " (call_id=" + tc.id +
                         ") with arguments: " + (tc.arguments.empty() ? "{}" : tc.arguments) + "]";
            }
            blocks.push_back(std::move(block));
        } else if (role == "tool" || role == "function") {
            std::string name = m.toolName;
            if (name.empty()) {
                auto it = toolNames.find(m.toolCallId);
                if (it != toolNames.end()) name = it->second;
            }
            std::string label = "Tool result (call_id=" + m.toolCallId;
            if (!name.empty()) label += ", name=" + name;
            blocks.push_back(label + "):\n" + text);
        } else {
            blocks.push_back((role.empty() ? std::string("user") : role) + ": " + text);
        }
    }
    if (!out.hasNonSystem || blocks.empty()) {
        error = "messages must contain a non-system message";
        return out;
    }
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (i) out.prompt += "\n\n";
        out.prompt += blocks[i];
    }
    for (size_t i = 0; i < systemParts.size(); ++i) {
        if (i) out.systemPrompt += "\n\n";
        out.systemPrompt += systemParts[i];
    }
    return out;
}

// 把客户端函数工具声明转换为 agent-v3 的 MCP 工具块（server_name=client）。
// 若转换失败或无工具，返回空 mcp_tool_list / mcp_tool_name。
void buildMcpTools(const std::vector<ToolDef>& tools, Json& mcpToolList, Json& mcpToolName) {
    mcpToolList = Json::array();
    mcpToolName = Json::object();
    if (tools.empty()) return;
    Json specs = Json::array();
    Json names = Json::array();
    std::vector<std::string> seen;
    for (const auto& td : tools) {
        if (td.name.empty()) continue;
        bool dup = false;
        for (const auto& n : seen) if (n == td.name) { dup = true; break; }
        if (dup) continue;
        seen.push_back(td.name);
        Json spec = Json::object();
        spec.set("name", Json(td.name));
        spec.set("full_label", Json("client_" + td.name));
        spec.set("description", Json(td.description));
        std::string schema = td.parameters;
        if (schema.empty()) schema = "{\"type\":\"object\",\"properties\":{}}";
        Json parsed;
        if (!Json::parse(schema, parsed) || !parsed.isObject())
            schema = "{\"type\":\"object\",\"properties\":{}}";
        spec.set("input_schema", Json(schema));
        specs.push_back(std::move(spec));
        names.push_back(Json(td.name));
    }
    if (specs.size() == 0) return;
    Json server = Json::object();
    server.set("server_name", Json("client"));
    server.set("defer_loading_server_name", Json("client"));
    server.set("tools", std::move(specs));
    mcpToolList.push_back(std::move(server));
    mcpToolName.set("client", std::move(names));
}

// 生成官方 create_agent_task 请求体（精简但字段类型完整，已实测可用）。
std::string buildAgentV3Body(const UpRequest& req, const Account& acc, const ModelCaps& caps,
                             const std::string& conversationId, const std::string& sessionId,
                             const std::string& upstreamModel, const std::string& configName,
                             std::string& error) {
    auto cfg = settings::get();
    FlattenedPrompt flat = flattenMessages(req.messages, error);
    if (!error.empty()) return {};

    Json queryItems = Json::array();
    Json textData = Json::object();
    textData.set("content", Json(flat.prompt));
    Json textItem = Json::object();
    textItem.set("type", Json("text"));
    textItem.set("data", std::move(textData));
    queryItems.push_back(std::move(textItem));
    std::string query = queryItems.dump();

    Json userMsg = Json::object();
    userMsg.set("type", Json("text"));
    userMsg.set("text_content", Json(flat.prompt));
    Json userMessages = Json::array();
    userMessages.push_back(std::move(userMsg));
    Json userInput = Json::object();
    userInput.set("id", Json(sessionId));
    userInput.set("messages", std::move(userMessages));
    userInput.set("query", Json(query));

    Json vars = Json::object();
    vars.set("input", Json(flat.prompt));
    vars.set("raw_input", Json(flat.prompt));
    if (!flat.systemPrompt.empty()) vars.set("custom_agent_prompt", Json(flat.systemPrompt));
    vars.set("powered_by", Json(upstreamModel));
    vars.set("unique_user_id", Json(acc.deviceId.empty() ? acc.auth.userId : acc.deviceId));
    vars.set("agent_type", Json("solo_agent"));
    vars.set("is_solo_mode", Json(true));
    vars.set("finish_tool_name", Json("finish"));
    vars.set("response_can_be_text", Json(true));
    vars.set("native_function_call_placeholder", Json(true));
    vars.set("is_auto_mode", Json(false));
    vars.set("language_settings", Json("zh-cn"));
    vars.set("locale", Json("zh-cn"));
    vars.set("os_version", Json("Windows 11 Pro"));
    vars.set("system_type", Json("Windows"));
    vars.set("user_timezone", Json("Asia/Shanghai"));

    Json references = Json::object();
    Json renderContext = Json::object();
    renderContext.set("variables", Json(vars.dump()));
    renderContext.set("references", std::move(references));
    renderContext.set("reference", Json::object());

    Json mcpToolList, mcpToolName;
    buildMcpTools(req.tools, mcpToolList, mcpToolName);

    Json rawRules = Json::array();
    if (!flat.systemPrompt.empty()) {
        Json rule = Json::object();
        rule.set("file_path", Json("SYSTEM_INSTRUCTIONS.md"));
        rule.set("content", Json(flat.systemPrompt));
        rule.set("rule_type", Json("always_apply"));
        rawRules.push_back(std::move(rule));
    }

    Json body = Json::object();
    body.set("conversation_id", Json(conversationId));
    body.set("session_id", Json(sessionId));
    body.set("agent_type", Json("solo_agent"));
    body.set("agent_version", Json("v3"));
    body.set("function", Json("solo_agent"));
    body.set("config_name", Json(configName));
    body.set("model_name", Json(upstreamModel.empty() ? configName : upstreamModel));
    body.set("config_source", Json(caps.configSource > 0 ? caps.configSource : 1));
    body.set("is_custom_model", Json(false));
    body.set("provider", Json(""));
    body.set("ide_version", Json(cfg->ideVersion.empty() ? "3.4.42" : cfg->ideVersion));
    body.set("plugin_channel", Json("stable_cn"));
    body.set("session_type", Json("side_chat"));
    body.set("permission_profile_id", Json("auto_approval"));
    body.set("mode_type", Json(req.maxMode ? 1 : 1));
    body.set("is_solo_mode", Json(true));
    body.set("access_type", Json(0));
    body.set("request_seq", Json(1));
    body.set("server_history_cache_limit", Json(1000));
    body.set("history_message_limit", Json(1000));
    body.set("history_id_list", Json::array());
    body.set("missing_history", Json(nullptr));
    body.set("queue_id", Json(nullptr));
    body.set("agent_id", Json(nullptr));
    body.set("tunnel_id", Json(nullptr));
    body.set("available_tool_list", Json::array());
    body.set("mcp_tool_list", std::move(mcpToolList));
    body.set("mcp_tool_name", std::move(mcpToolName));
    body.set("skill_list", Json::array());
    body.set("skill_list_changed", Json(false));
    body.set("custom_agent_list", Json::array());
    body.set("custom_subagent_info", Json::object());
    body.set("enable_decouple_model_extra_config", Json(true));
    body.set("is_remote_req", Json(false));
    body.set("raw_rules", std::move(rawRules));
    body.set("query", Json(query));
    body.set("user_input", std::move(userInput));
    body.set("render_context", std::move(renderContext));
    body.set("user_id", Json(acc.auth.userId));
    body.set("device_id", Json(acc.deviceId));

    Json extra = Json::object();
    extra.set("auth_token", Json(acc.auth.accessToken));
    extra.set("user_scope", Json("marscode"));
    body.set("extra", std::move(extra));

    Json extraConfig = Json::object();
    extraConfig.set("disable_parallel_agent", Json(true));
    extraConfig.set("enable_todo_list", Json(true));
    extraConfig.set("enable_core_memory", Json(false));
    extraConfig.set("enable_ask_user_question_tool_user_config", Json(true));
    extraConfig.set("enable_init_command_user_config", Json(false));
    extraConfig.set("enable_chat_memory_user_config", Json(false));
    extraConfig.set("enable_cloud_memory_client_config", Json(false));
    extraConfig.set("disable_exit_plan_mode_tool", Json(true));
    extraConfig.set("hooks_configured", Json(false));
    body.set("extra_config", std::move(extraConfig));
    body.set("biz_context", Json::object());
    Json biz = Json::object();
    biz.set("window_type", Json("Agent"));
    body.set("biz_context", std::move(biz));
    if (!req.reasoningEffort.empty())
        body.set("reasoning_effort_level", Json(req.reasoningEffort));
    return body.dump();
}

// agent-v3 的 tool_call 事件按 toolcall_id 聚合，turn_completion 时统一给出。
struct AgentTool {
    std::string id, name, args, key;
};

std::string jsonValueToString(const Json& value) {
    if (value.isString()) return value.asString();
    return value.dump();
}

} // namespace

UpResult upstreamAgentV3(const UpRequest& req, Account& acc, const ModelCaps& caps, const UpSink& sink) {
    UpResult r;
    auto cfg = settings::get();
    std::string configName = caps.configName.empty() ? req.model : caps.configName;
    std::string upstreamModel = caps.modelName;
    if (req.maxMode && !caps.maxModelName.empty()) upstreamModel = caps.maxModelName;
    if (upstreamModel.empty()) upstreamModel = configName;

    std::string host;
    { std::lock_guard lock(acc.refreshMtx); host = acc.auth.isSaas() ? acc.auth.host : kAgentV3Host; }
    if (host.empty()) host = kAgentV3Host;

    for (int attempt = 0; attempt < 2; ++attempt) {
        r = UpResult{};
        // 每次尝试使用全新的 conversation/session，避免上游按首条文本/
        // conversation_id 复用到已卡死的任务（trae2api-hub #39 复现）。
        std::string conversationId = randomHex(12);
        std::string sessionId = randomHex(12);
        std::string buildError;
        std::string plain = buildAgentV3Body(req, acc, caps, conversationId, sessionId,
                                             upstreamModel, configName, buildError);
        if (plain.empty()) {
            r.error = "构造 agent-v3 请求失败: " + buildError;
            return r;
        }
        SealedBody sealed;
        std::string sealError;
        if (!sealAgentV3Body(plain, sealed, sealError)) {
            r.error = "封装 agent-v3 请求失败: " + sealError;
            return r;
        }
        http::Headers hd = ideHeaders(acc, cfg->ideVersion, cfg->ideVersionCode, true);
        hd.set("x-app-version", cfg->ideVersion);
        hd.set("app-version", cfg->ideVersion);
        hd.set("package-type", "stable_cn");
        hd.set("x-harness", "1");
        hd.set("x-bridge-transport", "aha");
        hd.set("x-agent-host-type", "0");
        hd.set("x-trae-exec-review-capability", "exec_review_v1");
        hd.set("x-user-region", "CN");
        hd.set("x-lgw-req-sdk-type", "3");
        hd.set("x-lscbd-aid", "787976");
        hd.set("x-lscbd-platform", "windows");
        hd.set("x-ss-dp", "787976");
        hd.set("x-ahanet-timeout", "86400");
        hd.set("x-request-id", "req_" + crypto::genUuid());
        hd.set("x-trae-request-id", "req_" + crypto::genUuid());
        hd.set("x-request-pin", sealed.pin);
        hd.set("x-requested-at", sealed.requestedAt);
        hd.set("x-requested-at-ms", sealed.requestedAtMs);

        LOG_I("agent-v3 请求: model=%s config=%s max=%d messages=%zu tools=%zu conversation=%s",
              upstreamModel.c_str(), configName.c_str(), req.maxMode ? 1 : 0,
              req.messages.size(), req.tools.size(), conversationId.c_str());

        auto stream = http::openStream("POST", host + kAgentV3Path, hd, sealed.body,
                                       cfg->firstEventTimeoutSec * 1000,
                                       cfg->upstreamTimeoutSec * 1000);
        if (!stream || stream->status == 0) {
            r.error = "打开失败: " + (stream ? stream->error : std::string("null"));
            return r;
        }
        r.httpStatus = stream->status;
        if (stream->status != 200) {
            std::string line, errBody;
            while (stream->readLine(line) && errBody.size() < 1200) errBody += line + "\n";
            r.httpStatus = stream->status;
            r.code = stream->status == 401 ? 1001 : 0;
            r.error = "agent-v3 HTTP " + std::to_string(stream->status) + ": " + errBody.substr(0, 600);
            return r;
        }

        bool sawDone = false, sawTurn = false, aborted = false, hasText = false;
        bool taskCompletion = true;
        std::vector<AgentTool> toolOrder;
        std::map<std::string, size_t> toolIndex;
        auto emit = [&](UpEvent e) -> bool {
            if (!sink(e)) { aborted = true; return false; }
            return true;
        };
        auto emitText = [&](const std::string& text, bool reasoning) -> bool {
            if (text.empty()) return true;
            UpEvent e;
            e.type = reasoning ? UpEvent::Reason : UpEvent::Text;
            e.text = text;
            if (!reasoning) hasText = true;
            return emit(std::move(e));
        };
        auto flushTools = [&]() -> bool {
            int idx = 0;
            for (auto& t : toolOrder) {
                std::string name = t.name;
                std::string args = t.args.empty() ? "{}" : t.args;
                // run_mcp 包装：{server_name:"client", tool_name, args}
                if (name == "run_mcp") {
                    Json wrapper;
                    if (Json::parse(args, wrapper) && wrapper.isObject()) {
                        const Json* innerName = wrapper.find("tool_name");
                        if (!innerName) innerName = wrapper.find("name");
                        const Json* innerArgs = wrapper.find("args");
                        if (!innerArgs) innerArgs = wrapper.find("arguments");
                        if (innerName && innerName->isString() && !innerName->asString().empty()) {
                            name = innerName->asString();
                            if (name.rfind("client_", 0) == 0 && name.size() > 7) name = name.substr(7);
                            if (innerArgs) args = jsonValueToString(*innerArgs);
                            else args = "{}";
                        }
                    }
                }
                if (name.empty()) { ++idx; continue; }
                UpEvent e;
                e.type = UpEvent::ToolCall;
                e.toolIndex = idx++;
                e.toolId = t.id.empty() ? ("call_" + randomHex(12)) : t.id;
                e.toolName = name;
                e.toolArgs = args.empty() ? "{}" : args;
                if (!emit(std::move(e))) return false;
            }
            return true;
        };

        SseParser sse;
        sse.setHandler([&](const std::string& evName, const std::string& payload) -> bool {
            std::string ev = evName.empty() ? "message" : evName;
            for (auto& c : ev) c = (char)tolower((unsigned char)c);
            Json data;
            bool parsed = Json::parse(payload, data);
            if (!parsed) {
                if (ev == "error") {
                    r.error = "agent-v3 error: " + payload.substr(0, 400);
                    return false;
                }
                return true;
            }
            if (ev == "error") {
                r.code = (int)data.get("code", Json(0)).asInt(0);
                std::string msg = data.get("message", Json("")).asString();
                if (msg.empty()) msg = data.get("msg", Json("")).asString();
                r.error = "trae " + std::to_string(r.code) + ": " + msg;
                return false;
            }
            if (ev == "thought") {
                const Json* reasoning = data.find("reasoning_content");
                if (reasoning && reasoning->isString() && !reasoning->asString().empty()) {
                    if (!emitText(reasoning->asString(), true)) return false;
                }
                const Json* thought = data.find("thought");
                if (thought && thought->isString() && !thought->asString().empty()) {
                    if (!emitText(thought->asString(), false)) return false;
                }
                return true;
            }
            if (ev == "output" || ev == "message" || ev == "text") {
                const Json* reasoning = data.find("reasoning_content");
                if (reasoning && reasoning->isString() && !reasoning->asString().empty()) {
                    if (!emitText(reasoning->asString(), true)) return false;
                }
                const Json* txt = data.find("response");
                if (!txt) txt = data.find("content");
                if (txt && txt->isString() && !txt->asString().empty()) {
                    if (!emitText(txt->asString(), false)) return false;
                }
                return true;
            }
            if (ev == "tool_call") {
                std::string tcid;
                const Json* v = data.find("toolcall_id");
                if (!v) v = data.find("tool_call_id");
                if (!v) v = data.find("toolCallId");
                if (v && v->isString()) tcid = v->asString();
                std::string name = data.get("tool_name", Json("")).asString();
                if (name.empty()) name = data.get("name", Json("")).asString();
                if (name.empty()) name = data.get("toolName", Json("")).asString();
                if (tcid.empty() && name.empty()) return true;
                std::string slotKey = tcid.empty() ? ("name:" + name) : tcid;
                auto it = toolIndex.find(slotKey);
                if (it == toolIndex.end()) {
                    AgentTool t;
                    t.id = tcid.empty() ? ("call_" + randomHex(12)) : tcid;
                    t.key = slotKey;
                    t.name = name;
                    toolIndex[slotKey] = toolOrder.size();
                    toolOrder.push_back(std::move(t));
                    it = toolIndex.find(slotKey);
                }
                AgentTool& slot = toolOrder[it->second];
                if (!name.empty()) slot.name = name;
                const Json* args = data.find("arguments");
                if ((!args || args->isNull()) && data.find("args")) args = data.find("args");
                if (args) {
                    if (args->isString()) slot.args += args->asString();
                    else if (args->isObject() || args->isArray()) slot.args = args->dump();
                }
                return true;
            }
            if (ev == "token_usage" || ev == "notify_usage" || ev == "usage") {
                const Json* u = data.find("usage");
                if (u && u->isObject()) {
                    r.usage = *u;
                } else {
                    long long pt = data.get("prompt_tokens", Json(0)).asInt(0);
                    long long ct = data.get("completion_tokens", Json(0)).asInt(0);
                    long long tt = data.get("total_tokens", Json(0)).asInt(0);
                    if (tt == 0) tt = pt + ct;
                    if (pt > 0 || ct > 0 || tt > 0) {
                        r.usage = Json::object();
                        r.usage.set("prompt_tokens", Json(pt));
                        r.usage.set("completion_tokens", Json(ct));
                        r.usage.set("total_tokens", Json(tt));
                        Json pd = Json::object();
                        pd.set("cached_tokens", Json(data.get("cache_read_input_tokens", Json(0)).asInt(0)));
                        pd.set("cache_creation_input_tokens", Json(data.get("cache_creation_input_tokens", Json(0)).asInt(0)));
                        r.usage.set("prompt_tokens_details", pd);
                        Json cd = Json::object();
                        cd.set("reasoning_tokens", Json(data.get("reasoning_tokens", Json(0)).asInt(0)));
                        r.usage.set("completion_tokens_details", cd);
                    }
                }
                try { AccountPool::instance().updateCreditsFromEvent(acc, data); } catch (...) {}
                return true;
            }
            if (ev == "turn_completion" || ev == "done" || ev == "chat_done") {
                if (ev == "turn_completion") {
                    sawTurn = true;
                    const Json* tc = data.find("task_completion");
                    if (tc && tc->isBool()) taskCompletion = tc->asBool();
                } else {
                    sawTurn = true;
                }
                std::string reason = data.get("finish_reason", Json("")).asString();
                if (reason.empty()) reason = data.get("stop_reason", Json("")).asString();
                for (auto& c : reason) c = (char)tolower((unsigned char)c);
                if (reason == "end_turn") reason = "stop";
                else if (reason == "tool_use") reason = "tool_calls";
                else if (reason == "max_tokens") reason = "length";
                if (!reason.empty()) r.finishReason = reason;
                sawDone = true;
                return false; // 官方事件顺序中 turn_completion 是最后一个事件
            }
            // agent_identity/task_created/model_config/agent_status/history/
            // metadata/timing_cost/context_usage/required_context 等仅记账，忽略。
            return true;
        });

        std::string line;
        while (!sawDone && !aborted) {
            if (!stream->readLine(line)) break;
            sse.feed(line.c_str(), line.size());
            sse.feed("\n", 1);
        }
        sse.finish();

        if (aborted) {
            r.clientAborted = true;
            return r;
        }
        if (!r.error.empty()) {
            // 4011 但尚未输出任何正文：换全新 conversation_id 重试一次。
            if (attempt == 0 && r.code == 4011 && !hasText && toolOrder.empty()) {
                LOG_W("agent-v3 4011 且尚未输出，已轮换 conversation_id 重试一次");
                continue;
            }
            return r;
        }
        if (!sawTurn) {
            r.error = stream->error.empty() ? "agent-v3 流提前结束，未收到 turn_completion" : stream->error;
            r.code = -1;
            return r;
        }
        if (!toolOrder.empty()) {
            if (!flushTools()) { r.clientAborted = true; return r; }
            r.finishReason = "tool_calls";
        } else if (!hasText) {
            r.error = taskCompletion ? "agent-v3 返回空内容" : "agent-v3 会话未完成（task_completion=false）且无输出";
            r.code = taskCompletion ? -2 : -3;
            return r;
        } else if (r.finishReason.empty()) {
            r.finishReason = "stop";
        }
        r.ok = true;
        r.model = configName;
        stream->close();
        return r;
    }
    return r;
}
