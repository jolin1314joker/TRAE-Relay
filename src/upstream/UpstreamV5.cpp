// V5：支持同会话服务端续接（context_id + history_id_list），提升跨轮 KV 缓存命中。
#include "upstream/Upstream.h"
#include "accounts/AccountPool.h"
#include "common/Crypto.h"
#include "common/Log.h"
#include "common/Settings.h"
#include "common/SseParser.h"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>

namespace {
constexpr const char* kHost = "https://api5-normal.mchost.guru";
constexpr const char* kPath = "/api/agent/v5/generate";

Json object(const char* text) {
    Json value;
    Json::parse(text, value);
    return value;
}

std::string hexId(size_t bytes) {
    static const char digits[] = "0123456789abcdef";
    const auto data = crypto::randomBytes(bytes);
    std::string out;
    out.reserve(bytes * 2);
    for (auto byte : data) { out += digits[byte >> 4]; out += digits[byte & 15]; }
    return out;
}

http::Headers headers(Account& acc) {
    auto cfg = settings::get();
    auto hd = ideHeaders(acc, cfg->ideVersion, cfg->ideVersionCode, true);
    hd.set("app-version", cfg->ideVersion);
    hd.set("x-app-version", cfg->ideVersion);
    hd.set("package-type", "stable_cn");
    hd.set("x-user-region", "CN");
    hd.set("x-harness", "1");
    hd.set("x-bridge-transport", "aha");
    hd.set("x-agent-host-type", "0");
    hd.set("x-lgw-req-sdk-type", "3");
    hd.set("x-trae-exec-review-capability", "exec_review_v1");
    hd.set("x-request-id", "req_" + crypto::genUuid());
    hd.set("x-trae-request-id", "req_" + hexId(12));
    const auto trace = hexId(16), span = hexId(8);
    hd.set("x-custom-trace-id", trace);
    hd.set("traceparent", "00-" + trace + "-" + span + "-01");
    hd.set("x-flow-traceparent", "04-" + trace + "-" + span + "-01");
    return hd;
}

Json unwrap(Json root) {
    for (const char* key : { "data", "Result", "result" }) {
        if (const auto* p = root.find(key); p && p->isObject()) return *p;
    }
    return root;
}

std::string renamedImage(const Json& value) {
    if (const auto* id = value.find("override_resource_id"); id && id->isString()) return id->asString();
    if (value.isObject()) for (const auto& item : value.members()) {
        auto id = renamedImage(item.second);
        if (!id.empty()) return id;
    }
    if (value.isArray()) for (size_t i = 0; i < value.size(); ++i) {
        auto id = renamedImage(value[i]);
        if (!id.empty()) return id;
    }
    return {};
}

bool uploadImage(const std::string& url, Account& acc, Json& images, std::string& error) {
    auto cfg = settings::get();
    std::string mime, bytes;
    if (url.rfind("data:", 0) == 0) {
        const auto comma = url.find(','), semi = url.find(';');
        std::vector<uint8_t> decoded;
        if (semi == std::string::npos || comma == std::string::npos || semi > comma ||
            url.substr(semi, comma - semi) != ";base64" ||
            !crypto::base64Decode(url.substr(comma + 1), decoded)) {
            error = "图片 data URI 不是有效的 base64 数据";
            return false;
        }
        mime = url.substr(5, semi - 5);
        bytes.assign(reinterpret_cast<const char*>(decoded.data()), decoded.size());
    } else {
        auto response = http::send("GET", url, {}, "", cfg->upstreamTimeoutSec * 1000);
        if (!response.ok()) { error = "读取图片失败：HTTP " + std::to_string(response.status); return false; }
        const auto* type = response.headers.get("Content-Type");
        mime = type ? type->substr(0, type->find(';')) : "image/png";
        bytes = std::move(response.body);
    }
    const char* extension = mime == "image/png" ? "png" : mime == "image/jpeg" ? "jpg" :
                            mime == "image/webp" ? "webp" : mime == "image/gif" ? "gif" : nullptr;
    if (!extension) { error = "图片格式不受支持：" + mime; return false; }
    auto ask = [&](const char* path, const Json& body, Json& out) {
        auto response = http::send("POST", std::string(kHost) + path, headers(acc), body.dump(),
                                   cfg->upstreamTimeoutSec * 1000);
        if (!response.ok() || !Json::parse(response.body, out)) {
            error = std::string("图片上传接口失败：") + path + " HTTP " + std::to_string(response.status);
            return false;
        }
        out = unwrap(std::move(out));
        return true;
    };
    Json request = object(R"({"targets":[],"biz_type":"image"})");
    request["targets"].push_back(crypto::genUuid() + "." + extension);
    Json target;
    if (!ask("/api/ide/v1/get_resource_upload_url", request, target)) return false;
    const auto* stores = target.find("store_infos");
    const auto* hosts = target.find("upload_hosts");
    if (!stores || stores->empty() || !hosts || hosts->empty()) {
        error = "图片上传接口未返回存储地址";
        return false;
    }
    const auto& store = (*stores)[0];
    std::string host = hosts->isArray() ? (*hosts)[0].asString() : hosts->asString();
    const auto uri = store.get("store_uri", Json("")).asString();
    if (host.empty() || uri.empty()) { error = "图片上传地址为空"; return false; }
    if (host.find("://") == std::string::npos) host = "https://" + host;
    uint32_t crc = 0xffffffff;
    for (unsigned char byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    char checksum[9];
    snprintf(checksum, sizeof(checksum), "%08x", crc ^ 0xffffffff);
    http::Headers upload;
    upload.set("Authorization", store.get("auth", Json("")).asString());
    upload.set("Content-CRC32", checksum);
    upload.set("Content-Type", mime);
    auto put = http::send("PUT", host + "/" + uri, upload, bytes, cfg->upstreamTimeoutSec * 1000);
    if (!put.ok()) { error = "上传图片内容失败：HTTP " + std::to_string(put.status); return false; }
    Json commit = object(R"({"oids":[],"success_oids":[],"biz_type":"image"})"), completed;
    commit["oids"].push_back(uri);
    commit["success_oids"].push_back(uri);
    commit.set("session_key", target.get("session_key", Json("")));
    if (!ask("/api/ide/v1/commit_resource_upload_result", commit, completed)) return false;
    auto id = renamedImage(completed);
    if (id.empty()) id = renamedImage(target);
    Json image = object(R"({"type":"image"})");
    image.set("image_id", id.empty() ? uri : id);
    images.push_back(std::move(image));
    return true;
}

std::string messageText(const ChatMessage& message, Account& acc, Json& images,
                        std::map<std::string, size_t>& uploaded, std::string& error) {
    if (message.parts.empty()) return message.content;
    std::string text;
    for (const auto& part : message.parts) {
        if (!text.empty()) text += '\n';
        if (part.type == MessagePart::Text) text += part.text;
        else {
            auto found = uploaded.find(part.url);
            size_t number;
            if (found == uploaded.end()) {
                if (!uploadImage(part.url, acc, images, error)) return {};
                number = images.size();
                uploaded.emplace(part.url, number);
            } else number = found->second;
            text += "[Image #" + std::to_string(number) + "]";
        }
    }
    return text;
}

struct V5Session {
    std::string key;
    std::string conversationId;
    std::string contextId;
    std::string userMessageId;
    std::string agentRunId;
    Json history = Json::array();
    std::map<std::string, std::string> pendingTools; // tool_call_id -> upstream call.name
    size_t nonSystemCount = 0;
    bool waitingToolResults = false;
    SessionBillingBaseline billing;
};

class V5SessionStore {
public:
    static V5SessionStore& instance() {
        static V5SessionStore store;
        return store;
    }

    bool findByKey(const std::string& key, V5Session& out) {
        if (key.empty()) return false;
        std::lock_guard<std::mutex> lock(m_mtx);
        for (auto it = m_items.begin(); it != m_items.end(); ++it) {
            if (it->key == key) {
                out = *it;
                m_items.erase(it);
                m_items.push_back(out);
                return true;
            }
        }
        return false;
    }

    bool findByToolIds(const std::vector<std::string>& ids, V5Session& out) {
        if (ids.empty()) return false;
        std::lock_guard<std::mutex> lock(m_mtx);
        for (auto it = m_items.rbegin(); it != m_items.rend(); ++it) {
            if (!it->waitingToolResults) continue;
            for (const auto& id : ids) {
                if (!id.empty() && it->pendingTools.find(id) != it->pendingTools.end()) {
                    out = *it;
                    auto fwd = std::next(it).base();
                    m_items.erase(fwd);
                    m_items.push_back(out);
                    return true;
                }
            }
        }
        return false;
    }

    void put(V5Session session) {
        if (session.key.empty() || session.contextId.empty()) return;
        std::lock_guard<std::mutex> lock(m_mtx);
        for (auto it = m_items.begin(); it != m_items.end(); ++it) {
            if (it->key == session.key) {
                m_items.erase(it);
                break;
            }
        }
        m_items.push_back(std::move(session));
        while (m_items.size() > 64) m_items.pop_front();
    }

    void erase(const std::string& key) {
        if (key.empty()) return;
        std::lock_guard<std::mutex> lock(m_mtx);
        for (auto it = m_items.begin(); it != m_items.end(); ++it) {
            if (it->key == key) {
                m_items.erase(it);
                return;
            }
        }
    }

private:
    std::mutex m_mtx;
    std::deque<V5Session> m_items;
};

std::string plainTextPreview(const ChatMessage& m, size_t maxBytes) {
    std::string out;
    if (!m.parts.empty()) {
        for (const auto& p : m.parts) {
            if (p.type != MessagePart::Text) continue;
            if (!out.empty()) out += '\n';
            out += p.text;
            if (out.size() >= maxBytes) break;
        }
    } else {
        out = m.content;
    }
    if (out.size() > maxBytes) out.resize(utf8SafeCut(out, maxBytes));
    return out;
}

std::string computeSessionKey(const UpRequest& req, Account& acc, const ModelCaps& caps) {
    std::string uid;
    { std::lock_guard lock(acc.refreshMtx); uid = acc.auth.userId; }
    const auto config = caps.configName.empty() ? req.model : caps.configName;
    std::string firstSys, firstNonSys;
    for (const auto& m : req.messages) {
        if (m.role == "system" || m.role == "developer") {
            if (firstSys.empty()) firstSys = plainTextPreview(m, 512);
        } else {
            if (firstNonSys.empty()) firstNonSys = plainTextPreview(m, 512);
        }
        if (!firstSys.empty() && !firstNonSys.empty()) break;
    }
    std::string raw = uid + "\n" + config + "\n" + (req.maxMode ? "1" : "0") + "\n" +
                      req.instructions + "\n" + firstSys + "\n" + firstNonSys;
    return crypto::sha512Hex(raw);
}

size_t countNonSystem(const std::vector<ChatMessage>& msgs) {
    size_t n = 0;
    for (const auto& m : msgs) {
        if (m.role != "system" && m.role != "developer") ++n;
    }
    return n;
}

std::vector<const ChatMessage*> trailingToolMessages(const std::vector<ChatMessage>& msgs) {
    std::vector<const ChatMessage*> out;
    for (auto it = msgs.rbegin(); it != msgs.rend(); ++it) {
        if (it->role == "tool") out.push_back(&(*it));
        else break;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

Json newRequest(const UpRequest& req, Account& acc, const ModelCaps& caps,
                const std::string& conversationId, std::string& error) {
    Json imageParts = Json::array();
    std::map<std::string, size_t> uploaded;
    std::map<std::string, std::string> toolNames;
    for (const auto& message : req.messages)
        for (const auto& call : message.toolCalls) toolNames[call.id] = call.name;
    std::string system = req.instructions, history;
    for (const auto& message : req.messages) {
        auto text = messageText(message, acc, imageParts, uploaded, error);
        if (!error.empty()) return {};
        if (message.role == "system" || message.role == "developer") {
            if (!system.empty()) system += "\n\n";
            system += text;
            continue;
        }
        if (!history.empty()) history += "\n\n";
        if (message.role == "assistant") {
            history += "Assistant: " + text;
            for (const auto& call : message.toolCalls)
                history += "\n[Assistant called tool " + call.name + " (call_id=" + call.id +
                           ") with arguments: " + call.arguments + "]";
        } else if (message.role == "tool") {
            const auto name = message.toolName.empty() ? toolNames[message.toolCallId] : message.toolName;
            history += "Tool result (call_id=" + message.toolCallId + ", name=" + name + "): " + text;
        } else history += "User: " + text;
    }
    std::string prompt = system;
    if (!req.tools.empty()) {
        prompt += "\n\n[Tool use in this session]\n"
            "The tools of this session are loaded on demand. To use any tool, call "
            "ToolSearch({\"tool_names\":[\"<ToolName>\"]}) first, then "
            "DeferExecuteTool({\"toolName\":\"<ToolName>\",\"params\":{<arguments>}}). "
            "Every tool call uses these two functions, including when earlier history shows "
            "a different form. Invoke tools through function calls; never write calls as plain text.\n";
        prompt += "Available client tools:";
        for (const auto& tool : req.tools) prompt += "\n- " + tool.name + ": " + tool.description;
    }
    prompt += "\n\n[Conversation history]\n" + history +
        "\n\nContinue after the last message in this history. The assistant tool calls and "
        "tool results shown above already happened. Use any returned results to answer the "
        "current request; do not repeat a completed call unless a new call is needed.";
    Json body = object(R"({
        "run_context":{
            "agent":{"agent_type":"solo_agent_remote","is_custom_model":false,"provider":"","mode_type":0,"config_source":1,"access_type":0},
            "capabilities":{"available_tool_list":[],"mcp_tool_names":{},"mcp_tools":[],"sub_session_agent_groups":{},"skills":[],"available_plugins":[],"connectors":[],"authorization_service_mode":"connector","supports_server_skills":true,"mcp_folder_base_path":""},
            "base_render_context":{"render_context":{},"extra_config":{"enable_todo_list":true,"enable_core_memory":false,"enable_ask_user_question_tool_user_config":true,"enable_init_command_user_config":false,"enable_chat_memory_user_config":false,"hooks_configured":false,"enable_cloud_memory_client_config":false}},
            "observation":{"session_type":"side_chat"},"history_message_limit":1000
        },
        "history_id_list":[],
        "input":{"user_message":{"messages":[],"materials":{"references":{},"chat_memory_context":{"user_profile":null,"project_memory":null,"recent_topics":[]},"goal":{"reason":4},"session_initial_items":null},"skill_list_changed":false}},
        "turn_context":{"todo_list":[],"explicit_skill_names":[],"is_user_retry":false,"todo_list_source":"todo"},
        "options":{},"render_state":{"current_mode":"","plan_mode_activated":false,"notify_user_status":""},
        "turn":{},"biz_context":{"repo_urls":null,"window_type":"Agent"},
        "compaction_capabilities":{"recovery":true,"precompute":true,"finish_idle_precompute":true,"sync_wait_async":true},
        "output_length_recovery_supported":true,"trustlayer_context":{}
    })");
    const auto config = caps.configName.empty() ? req.model : caps.configName;
    body["run_context"]["agent"].set("model_name", config);
    body["run_context"]["agent"].set("config_name", config);
    body["run_context"]["agent"].set("mode_type", req.maxMode ? 2 : 0);
    if (req.maxMode) body.set("after_compaction", true);
    if (!req.reasoningEffort.empty()) body["options"].set("reasoning_effort_level", req.reasoningEffort);
    Json text = object(R"({"type":"text"})");
    text.set("text_content", prompt);
    body["input"]["user_message"]["messages"].push_back(std::move(text));
    for (size_t i = 0; i < imageParts.size(); ++i)
        body["input"]["user_message"]["messages"].push_back(std::move(imageParts[i]));
    const auto messageId = hexId(12);
    body["turn"].set("user_message_id", messageId);
    body["turn"].set("session_id", conversationId);
    body["turn"].set("conversation_id", conversationId);
    body["turn"].set("agent_run_id", "arun_" + hexId(10));
    Json variables = object(R"({"agent_type":"solo_agent_remote","conversation_name":"New chat","user_timezone":"Asia/Shanghai","locale":"en","system_type":"Windows","home_dir":"/root","workspace_folder":"","workspace_folders":"","workspace_path":"","project_name":"","global_rule":"","workspace_rule":"","environment_context":"","runtime_environment_context":"","response_can_be_text":true,"enable_todo_list":false})");
    variables.set("input", prompt);
    variables.set("raw_input", prompt);
    { std::lock_guard lock(acc.refreshMtx); variables.set("unique_user_id", acc.deviceId); }
    const time_t now = time(nullptr) + 8 * 3600;
    tm clock{};
    gmtime_s(&clock, &now);
    char date[24], stamp[80];
    strftime(date, sizeof(date), "%Y-%m-%d", &clock);
    strftime(stamp, sizeof(stamp), "%Y%m%d 00:00:00, %A, UTC+8", &clock);
    variables.set("date", date);
    variables.set("current_time", stamp);
    Json memory = object(R"({"schemaVersion":1,"settingsRevision":0,"enabled":false,"status":"disabled","text":""})");
    memory.set("requestId", "000000000000000000000000");
    variables.set("external_memory_context", memory.dump());
    body["run_context"]["base_render_context"]["render_context"].set("variables", variables.dump());
    if (!req.tools.empty()) {
        auto& capabilities = body["run_context"]["capabilities"];
        capabilities["available_tool_list"].push_back("ToolSearch");
        capabilities["available_tool_list"].push_back("DeferExecuteTool");
        Json names = Json::array();
        Json server = object(R"({"server_name":"client","server_label":null,"description":null,"defer_loading_server_name":"client","tools":[]})");
        for (const auto& tool : req.tools) {
            names.push_back(tool.name);
            Json entry = object(R"({"label":null})");
            entry.set("name", tool.name);
            entry.set("full_label", tool.name);
            entry.set("description", tool.description);
            entry.set("input_schema", tool.parameters);
            server["tools"].push_back(std::move(entry));
        }
        capabilities["mcp_tool_names"].set("client", std::move(names));
        capabilities["mcp_tools"].push_back(std::move(server));
    }
    return body;
}

bool buildContinuationBody(const UpRequest& req, Account& acc, const V5Session& session,
                           const std::vector<const ChatMessage*>& trailingTools,
                           size_t curNonSystem, Json& outBody, std::string& outMode,
                           std::string& error) {
    auto baseEnvelope = [&]() {
        Json b = object(R"({
            "context_id":"",
            "history_id_list":[],
            "input":{},
            "turn_context":{"todo_list":[],"explicit_skill_names":[],"is_user_retry":false,"todo_list_source":"todo"},
            "options":{},"render_state":{"current_mode":"","plan_mode_activated":false,"notify_user_status":""},
            "turn":{},"biz_context":{"repo_urls":null,"window_type":"Agent"},
            "compaction_capabilities":{"recovery":true,"precompute":true,"finish_idle_precompute":true,"sync_wait_async":true},
            "output_length_recovery_supported":true,"trustlayer_context":{}
        })");
        b.set("context_id", session.contextId);
        b.set("history_id_list", session.history);
        if (!req.reasoningEffort.empty()) b["options"].set("reasoning_effort_level", req.reasoningEffort);
        return b;
    };

    // Mode 1: tool_results
    if (session.waitingToolResults && !trailingTools.empty()) {
        bool matched = false;
        for (const auto* m : trailingTools) {
            if (!m->toolCallId.empty() && session.pendingTools.find(m->toolCallId) != session.pendingTools.end()) {
                matched = true;
                break;
            }
        }
        if (matched) {
            Json imageParts = Json::array();
            std::map<std::string, size_t> uploaded;
            Json results = Json::array();
            for (const auto* m : trailingTools) {
                auto text = messageText(*m, acc, imageParts, uploaded, error);
                if (!error.empty()) return false;
                auto it = session.pendingTools.find(m->toolCallId);
                std::string mapped = (it != session.pendingTools.end() && !it->second.empty())
                    ? it->second : m->toolName;
                Json item = object(R"({"status":"success","is_truncated":false})");
                item.set("tool_call_id", m->toolCallId);
                item.set("tool_name", mapped);
                item.set("content", text);
                results.push_back(std::move(item));
            }
            outBody = baseEnvelope();
            outBody["turn"].set("session_id", session.conversationId);
            outBody["turn"].set("conversation_id", session.conversationId);
            outBody["turn"].set("user_message_id", session.userMessageId);
            outBody["turn"].set("agent_run_id", session.agentRunId);
            outBody["input"] = object(R"({"tool_results":{"materials":{"goal":{"reason":4},"session_initial_items":null}}})");
            outBody["input"]["tool_results"].set("results", std::move(results));
            outMode = "tool_results";
            return true;
        }
    }

    // Mode 2: user_followup
    if (!session.waitingToolResults && !req.messages.empty() &&
        req.messages.back().role == "user" &&
        session.nonSystemCount > 0 &&
        curNonSystem == session.nonSystemCount + 2) {
        Json imageParts = Json::array();
        std::map<std::string, size_t> uploaded;
        auto text = messageText(req.messages.back(), acc, imageParts, uploaded, error);
        if (!error.empty()) return false;
        outBody = baseEnvelope();
        outBody["turn"].set("session_id", session.conversationId);
        outBody["turn"].set("conversation_id", session.conversationId);
        outBody["turn"].set("user_message_id", session.userMessageId);
        outBody["turn"].set("agent_run_id", session.agentRunId);
        outBody["input"] = object(R"({"user_message":{"messages":[],"materials":{"references":{},"chat_memory_context":{"user_profile":null,"project_memory":null,"recent_topics":[]},"goal":{"reason":4},"session_initial_items":null},"skill_list_changed":false}})");
        Json txtNode = object(R"({"type":"text"})");
        txtNode.set("text_content", text.empty() ? std::string("Continue.") : text);
        outBody["input"]["user_message"]["messages"].push_back(std::move(txtNode));
        for (size_t i = 0; i < imageParts.size(); ++i)
            outBody["input"]["user_message"]["messages"].push_back(std::move(imageParts[i]));
        outMode = "user_followup";
        return true;
    }

    return false;
}

// arguments_delta 既有 JSON 文本分片，也有嵌套对象/数组的稀疏快照。
Json mergeValue(Json value, const Json& next) {
    if (value.isObject() && next.isObject()) {
        for (const auto& [key, item] : next.members())
            value.set(key, value.find(key) ? mergeValue(*value.find(key), item) : item);
        return value;
    }
    if (value.isArray() && next.isArray()) {
        for (size_t i = 0; i < next.size(); ++i) {
            if (i >= value.size()) value.push_back(next[i]);
            else value[i] = mergeValue(value[i], next[i]);
        }
        return value;
    }
    if (value.isString() && next.isString()) {
        const auto& before = value.asString();
        const auto& after = next.asString();
        return after.compare(0, before.size(), before) == 0 ? next : Json(before + after);
    }
    if (next.isObject() && next.empty() && !value.isNull()) return value;
    return next;
}

struct Call {
    std::string id, name;
    std::vector<std::string> pieces;
    Json arguments() const {
        std::string text;
        for (const auto& piece : pieces) text += piece;
        Json result;
        if (Json::parse(text, result) && result.isObject()) return result;
        result = Json::object();
        for (const auto& piece : pieces) {
            Json value;
            if (Json::parse(piece, value) && value.isObject()) result = mergeValue(std::move(result), value);
        }
        return result;
    }
};

const ToolDef* declared(const std::vector<ToolDef>& tools, const std::string& name) {
    for (const auto& tool : tools) if (_stricmp(tool.name.c_str(), name.c_str()) == 0) return &tool;
    for (const auto& prefix : { std::string("mcp__client__"), std::string("client__"), std::string("client_") })
        if (name.rfind(prefix, 0) == 0)
            for (const auto& tool : tools)
                if (_stricmp(tool.name.c_str(), name.c_str() + prefix.size()) == 0) return &tool;
    return nullptr;
}

std::string schemas(const std::vector<ToolDef>& tools, const Json& args) {
    Json names = args.get("tool_names", args.get("names", Json::array()));
    if (names.empty()) {
        const auto name = args.get("tool_name", args.get("query", Json("")));
        if (name.isString() && !name.asString().empty()) names.push_back(name);
    }
    std::string text;
    for (const auto& tool : tools) {
        bool wanted = names.empty();
        for (size_t i = 0; i < names.size(); ++i) if (declared(tools, names[i].asString()) == &tool) wanted = true;
        if (!wanted) continue;
        text += "## " + tool.name + "\n" + tool.description + "\n\nParameters:\n```json\n" + tool.parameters + "\n```\n\n";
    }
    if (text.empty()) for (const auto& tool : tools)
        text += "## " + tool.name + "\n" + tool.description + "\nParameters:\n" + tool.parameters + "\n\n";
    return "Use DeferExecuteTool to invoke these client tools.\n\n" + text;
}

void addUsage(Json& total, const Json& data) {
    const auto usage = data.get("usage", data);
    const auto prompt = usage.get("prompt_tokens", Json(0)).asInt();
    const auto completion = usage.get("completion_tokens", Json(0)).asInt();
    if (prompt == 0 && completion == 0) return;

    auto maxNonNeg = [](long long cur, const Json& obj, const char* key) {
        if (!obj.isObject()) return cur;
        const Json* f = obj.find(key);
        if (!f || !f->isInt()) return cur;
        long long v = f->asInt(-1);
        return (v >= 0 && v > cur) ? v : cur;
    };
    const Json* pdet = usage.find("prompt_tokens_details");
    const Json* cdet = usage.find("completion_tokens_details");
    long long cached = 0;
    for (const char* k : { "cache_read_input_tokens", "prompt_cache_hit_tokens", "cached_tokens", "cache_read_input_tokens_total" }) {
        cached = maxNonNeg(cached, usage, k);
        cached = maxNonNeg(cached, data, k);
    }
    if (pdet && pdet->isObject()) {
        for (const char* k : { "cached_tokens", "cache_read_input_tokens" }) {
            cached = maxNonNeg(cached, *pdet, k);
        }
    }
    long long reasoning = 0;
    for (const char* k : { "reasoning_tokens", "reasoning_tokens_total" }) {
        reasoning = maxNonNeg(reasoning, usage, k);
        reasoning = maxNonNeg(reasoning, data, k);
    }
    if (cdet && cdet->isObject()) {
        reasoning = maxNonNeg(reasoning, *cdet, "reasoning_tokens");
    }

    // 工具发现同样计费；按真实各轮用量求和，与账单的请求汇总保持一致。
    total["prompt_tokens"] = total.get("prompt_tokens", Json(0)).asInt() + prompt;
    total["completion_tokens"] = total.get("completion_tokens", Json(0)).asInt() + completion;
    total["total_tokens"] = total["prompt_tokens"].asInt() + total["completion_tokens"].asInt();
    auto& details = total["prompt_tokens_details"];
    details["cached_tokens"] = details.get("cached_tokens", Json(0)).asInt() + cached;
    details["cache_creation_input_tokens"] = details.get("cache_creation_input_tokens", Json(0)).asInt() + usage.get("cache_creation_input_tokens", Json(0)).asInt();
    auto& output = total["completion_tokens_details"];
    output["reasoning_tokens"] = output.get("reasoning_tokens", Json(0)).asInt() + reasoning;
}
} // namespace

UpResult upstreamV5(const UpRequest& req, Account& acc, const ModelCaps& caps, const UpSink& sink) {
    auto cfg = settings::get();
    const std::string sessionKey = computeSessionKey(req, acc, caps);
    const size_t curNonSystem = countNonSystem(req.messages);
    const auto trailingTools = trailingToolMessages(req.messages);
    std::vector<std::string> trailingToolIds;
    trailingToolIds.reserve(trailingTools.size());
    for (const auto* m : trailingTools) {
        if (!m->toolCallId.empty()) trailingToolIds.push_back(m->toolCallId);
    }

    V5Session matchedSession;
    bool hasSession = false;
    if (!trailingToolIds.empty() && V5SessionStore::instance().findByToolIds(trailingToolIds, matchedSession)) {
        hasSession = true;
    } else if (V5SessionStore::instance().findByKey(sessionKey, matchedSession)) {
        hasSession = true;
    }

    auto runAttempt = [&](bool allowContinuation, bool forceFreshConvId, bool& usedContinuation, bool& emittedToClient) -> UpResult {
        UpResult result;
        usedContinuation = false;
        emittedToClient = false;

        Json body;
        std::string mode;
        std::string activeConvId;
        std::string contextId;
        Json history = Json::array();

        if (allowContinuation && hasSession && !matchedSession.contextId.empty() && !matchedSession.history.empty()) {
            std::string contErr;
            if (buildContinuationBody(req, acc, matchedSession, trailingTools, curNonSystem, body, mode, contErr)) {
                usedContinuation = true;
                activeConvId = matchedSession.conversationId;
                contextId = matchedSession.contextId;
                history = matchedSession.history;
                LOG_I("V5 续接(%s)：ctx=%s history_ids=%zu", mode.c_str(),
                      contextId.substr(0, std::min<size_t>(12, contextId.size())).c_str(),
                      history.size());
            } else if (!contErr.empty()) {
                result.error = contErr;
                return result;
            }
        }

        if (!usedContinuation) {
            activeConvId = forceFreshConvId ? hexId(16) : sessionKey.substr(0, 32);
            body = newRequest(req, acc, caps, activeConvId, result.error);
            if (!result.error.empty()) return result;
            LOG_I("V5 新会话：config=%s mode_type=%d effort=%s history=%zu tools=%zu",
                  req.model.c_str(), req.maxMode ? 2 : 0, req.reasoningEffort.c_str(), req.messages.size(), req.tools.size());
        }

        const auto userMessageId = body["turn"]["user_message_id"].asString();
        const auto agentRunId = body["turn"]["agent_run_id"].asString();

        struct QueueScope {
            Account& account;
            bool waiting = false;
            void set(bool value) {
                if (waiting == value) return;
                waiting = value;
                if (value) ++account.queued;
                else --account.queued;
            }
            ~QueueScope() { set(false); }
        } queue{acc};

        bool firstTokenEmitted = false;
        auto markFirstToken = [&]() {
            if (!firstTokenEmitted) {
                firstTokenEmitted = true;
                UpEvent meta;
                meta.type = UpEvent::Meta;
                sink(meta);
            }
        };
        auto emit = [&](UpEvent event) {
            if (event.type != UpEvent::Meta) emittedToClient = true;
            if (sink(event)) return true;
            result.clientAborted = true;
            return false;
        };
        auto cancel = [&] {
            if (contextId.empty()) return;
            Json stop = object(R"({"action":"cancel"})");
            stop.set("context_id", contextId);
            http::send("POST", std::string(kHost) + "/api/agent/v5/stop", headers(acc), stop.dump(), 3000, 3000);
        };

        for (int round = 0; round < 10; ++round) {
            auto stream = http::openStream("POST", std::string(kHost) + kPath, headers(acc), body.dump(),
                                           cfg->firstEventTimeoutSec * 1000, cfg->upstreamTimeoutSec * 1000);
            if (!stream || stream->status == 0) {
                result.error = "V5 打开失败：" + (stream ? stream->error : std::string("连接为空"));
                return result;
            }
            result.httpStatus = stream->status;
            if (stream->status != 200) {
                result.code = stream->status == 401 && round == 0 ? 1001 : 0;
                result.error = "V5 HTTP " + std::to_string(stream->status) + ": " + upstreamErrorDetail(*stream);
                return result;
            }
            bool completed = false;
            std::string finish, status, heldReason;
            std::vector<Call> calls;
            SseParser parser;
            parser.setHandler([&](const std::string& event, const std::string& payload) {
                if (event == "request_wait_in_queue" || event == "queue_begin") { queue.set(true); return true; }
                if (event == "queue_end") { queue.set(false); return true; }
                if (event == "output_text_delta" || event == "reasoning_delta" || event == "tool_call_delta" ||
                    event == "request_completion" || event == "error") queue.set(false);
                Json data;
                if (!Json::parse(payload, data) || !data.isObject()) return true;
                if (!data.get("parent_agent_run_id", Json("")).asString().empty()) return true;
                if (event == "context_config") contextId = data.get("context_id", Json(contextId)).asString();
                else if (event == "history") {
                    const auto entry = data.get("history", Json::object());
                    const auto id = entry.get("history_id", Json(""));
                    const auto replaced = data.get("replaces_history_ids", entry.get("replaces_history_ids", Json::array()));
                    if (!replaced.empty()) {
                        Json kept = Json::array();
                        for (size_t i = 0; i < history.size(); ++i) {
                            bool remove = false;
                            for (size_t j = 0; j < replaced.size(); ++j) if (history[i].asString() == replaced[j].asString()) remove = true;
                            if (!remove) kept.push_back(history[i]);
                        }
                        history = std::move(kept);
                    }
                    bool known = false;
                    for (size_t i = 0; i < history.size(); ++i) if (history[i].asString() == id.asString()) known = true;
                    if (!known && !id.asString().empty()) history.push_back(id);
                } else if (event == "reasoning_delta") {
                    const auto delta = data.get("delta", Json("")).asString();
                    if (!delta.empty()) markFirstToken();
                    if (!req.tools.empty() && heldReason.size() < 4096) heldReason += delta;
                    else { UpEvent out; out.type = UpEvent::Reason; out.text = heldReason + delta; heldReason.clear(); return emit(std::move(out)); }
                } else if (event == "output_text_delta") {
                    if (!heldReason.empty()) { UpEvent out; out.type = UpEvent::Reason; out.text = std::move(heldReason); heldReason.clear(); if (!emit(std::move(out))) return false; }
                    UpEvent out; out.type = UpEvent::Text; out.text = data.get("delta", Json("")).asString();
                    if (!out.text.empty()) { markFirstToken(); return emit(std::move(out)); }
                } else if (event == "tool_call_delta") {
                    markFirstToken();
                    const auto id = data.get("tool_call_id", data.get("id", Json(""))).asString();
                    auto call = std::find_if(calls.begin(), calls.end(), [&](const Call& item) { return item.id == id; });
                    if (call == calls.end()) { calls.push_back({id, "", {}}); call = calls.end() - 1; }
                    const auto name = data.get("tool_name", Json("")).asString();
                    if (!name.empty()) call->name = name;
                    const auto delta = data.get("arguments_delta", Json(""));
                    if (delta.isString()) call->pieces.push_back(delta.asString());
                    else if (delta.isObject()) call->pieces.push_back(delta.dump());
                } else if (event == "token_usage") {
                    addUsage(result.usage, data);
                    AccountPool::instance().updateCreditsFromEvent(acc, data);
                } else if (event == "error") {
                    result.code = (int)data.get("code", Json(0)).asInt();
                    result.error = "V5 " + std::to_string(result.code) + ": " + data.get("message", data.get("msg", Json("上游错误"))).asString();
                    return false;
                } else if (event == "request_completion") {
                    status = data.get("status", Json("")).asString();
                    finish = data.get("finish_reason", data.get("stop_reason", Json(""))).asString();
                    if (finish.empty() && status == "completed") finish = "stop";
                    completed = true;
                    return false;
                }
                return true;
            });
            std::string line;
            while (!completed && result.error.empty() && !result.clientAborted && stream->readLine(line)) {
                parser.feed(line.data(), line.size());
                parser.feed("\n", 1);
            }
            parser.finish();
            const auto streamError = stream->error;
            stream->close();
            if (result.clientAborted) { cancel(); return result; }
            if (!result.error.empty()) return result;
            if (!completed || finish.empty()) {
                result.error = !status.empty() ? "V5 结束状态：" + status :
                               streamError.empty() ? "V5 流提前结束，未收到 request_completion" : streamError;
                result.code = -1;
                cancel();
                return result;
            }
            std::vector<UpEvent> outgoing;
            std::map<std::string, std::string> pendingTools;
            Json searches = Json::array();
            for (const auto& call : calls) {
                auto args = call.arguments();
                if (call.name == "ToolSearch") {
                    Json response = object(R"({"tool_name":"ToolSearch","status":"success","is_truncated":false})");
                    response.set("tool_call_id", call.id);
                    response.set("content", schemas(req.tools, args));
                    searches.push_back(std::move(response));
                    continue;
                }
                std::string name = call.name;
                if (name == "DeferExecuteTool") {
                    name = args.get("toolName", args.get("tool_name", args.get("name", Json("")))).asString();
                    args = args.get("params", args.get("arguments", args.get("input", Json::object())));
                    if (args.isString()) { Json parsed; if (Json::parse(args.asString(), parsed)) args = std::move(parsed); }
                }
                const auto* tool = declared(req.tools, name);
                if (!tool || !args.isObject()) {
                    result.error = "V5 返回未声明的工具或无效参数：" + name;
                    return result;
                }
                UpEvent out;
                out.type = UpEvent::ToolCall;
                out.toolIndex = (int)outgoing.size();
                out.toolId = call.id.empty() ? "call_" + crypto::genUuid() : call.id;
                out.toolName = tool->name;
                out.toolArgs = args.dump();
                pendingTools[out.toolId] = call.name;
                outgoing.push_back(std::move(out));
            }
            if (finish == "tool_calls" && !searches.empty() && outgoing.empty()) {
                if (contextId.empty()) { result.error = "V5 工具发现缺少 context_id"; return result; }
                body.erase("run_context");
                body.set("context_id", contextId);
                body.set("history_id_list", history);
                body["input"] = object(R"({"tool_results":{"materials":{"goal":{"reason":4},"session_initial_items":null}}})");
                body["input"]["tool_results"].set("results", std::move(searches));
                continue;
            }
            if (!heldReason.empty()) { UpEvent out; out.type = UpEvent::Reason; out.text = std::move(heldReason); if (!emit(std::move(out))) { cancel(); return result; } }
            for (auto& out : outgoing) if (!emit(std::move(out))) { cancel(); return result; }
            if (finish == "tool_calls" && outgoing.empty()) { result.error = "V5 未返回完整工具调用"; return result; }
            result.finishReason = outgoing.empty() ? finish : "tool_calls";
            result.model = caps.configName.empty() ? req.model : caps.configName;
            result.ok = true;

            SessionBillingBaseline billing = usedContinuation ? matchedSession.billing : SessionBillingBaseline{};
            // 真实计费按本轮 user_message_id 归属（续接时按累计差值计算）；V5 回传 0 时由 5 位小数账单反推。
            enrichSessionCacheUsage(userMessageId, headers(acc), result.usage, kHost, &billing, &caps, acc.payIdentity.load());

            if (!contextId.empty() && !history.empty()) {
                V5Session next;
                next.key = usedContinuation ? matchedSession.key : sessionKey;
                next.conversationId = activeConvId;
                next.contextId = contextId;
                next.userMessageId = userMessageId;
                next.agentRunId = agentRunId;
                next.history = history;
                next.pendingTools = std::move(pendingTools);
                next.nonSystemCount = curNonSystem;
                next.waitingToolResults = !outgoing.empty();
                next.billing = billing;
                V5SessionStore::instance().put(std::move(next));
            }
            return result;
        }
        result.error = "V5 工具发现轮数超过上限";
        cancel();
        return result;
    };

    bool usedContinuation = false, emittedToClient = false;
    UpResult result = runAttempt(true, false, usedContinuation, emittedToClient);
    if (!result.ok && !result.clientAborted && usedContinuation && !emittedToClient) {
        V5SessionStore::instance().erase(matchedSession.key);
        V5SessionStore::instance().erase(sessionKey);
        LOG_W("V5 续接失败，回退新建会话: %s", result.error.c_str());
        result = runAttempt(false, true, usedContinuation, emittedToClient);
    }
    return result;
}
