// UpstreamSolo.cpp - /api/ide/v2/llm_raw_chat：结构化历史、多模态和原生工具调用
#include "upstream/Upstream.h"
#include "accounts/AccountPool.h"
#include "common/Crypto.h"
#include "common/Log.h"
#include "common/Settings.h"
#include "common/SseParser.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <map>
#include <regex>
#include <thread>

static const char* kSoloHost = "https://trae-api-cn.mchost.guru";

// 错误信息同时进入日志和客户端。仅提取诊断字段，遇到凭据、链接或个人信息时截断。
static std::string safeSoloDetail(std::string text) {
    for (char& c : text)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    static const std::regex sensitive(
        R"(authorization|bearer|cookie|password|secret|api[ _-]?key|token\b|session[ _-]?id|user[ _-]?id|https?://|sk-|eyJ|[a-z0-9_.+-]{1,64}@|[a-z0-9_./+=-]{32}|[0-9]{7}|密钥|令牌|密码)",
        std::regex::icase);
    std::smatch match;
    if (std::regex_search(text, match, sensitive))
        text = match.prefix().str() + "[已脱敏]";
    if (text.size() > 320) {
        size_t end = 320;
        while (end && (text[end] & 0xc0) == 0x80) --end;
        text.resize(end);
        text += "...";
    }
    return text;
}

std::string upstreamErrorDetail(http::Stream& stream) {
    constexpr size_t limit = 4096;
    const std::string body = stream.readBodyPrefix(limit + 1);
    std::string detail;
    Json obj;
    if (!stream.error.empty()) detail = stream.error;
    else if (body.empty()) detail = "正文为空";
    else if (body.size() > limit) detail = "错误正文超过 4096 字节";
    else if (Json::parse(body, obj)) {
        const Json* err = obj.find("error");
        const Json& fields = err && err->isObject() ? *err : obj;
        for (const char* key : {"code", "error_code", "type", "message", "msg", "detail", "error", "error_description"}) {
            const Json* v = fields.find(key);
            if (!v || (!v->isString() && !v->isInt())) continue;
            if (!detail.empty()) detail += " ";
            detail += std::string(key) + "=" + (v->isInt() ? v->dump() : v->asString());
        }
        if (detail.empty()) detail = "JSON 无错误描述";
    } else if (body.find_first_of("{[<") != std::string::npos || body.find('\0') != std::string::npos) {
        detail = "未识别的错误正文";
    } else {
        detail = body;
    }

    const auto* retry = stream.headers.get("Retry-After");
    static const std::regex retryFormat(R"([0-9]{1,10}|[A-Za-z]{3}, \d\d [A-Za-z]{3} \d{4} \d\d:\d\d:\d\d GMT)");
    return std::string("Retry-After=") + (!retry ? "缺失" : std::regex_match(*retry, retryFormat) ? *retry : "格式异常")
        + " " + safeSoloDetail(detail);
}

// 每个请求使用独立会话，计费接口的会话汇总才能直接归属本次请求。
static bool readUsageTokens(const Json& object, const char* key, long long& value) {
    const Json* field = object.find(key);
    if (!field || !field->isInt() || field->asInt(-1) < 0) return false;
    value = field->asInt();
    return true;
}

static double readSessionCredits(const Json& session) {
    const Json* details = session.find("usage_group_details");
    if (details && details->isArray()) {
        double sum = 0.0;
        bool found = false;
        for (size_t i = 0; i < details->size(); ++i) {
            const Json& item = details->at(i);
            const Json* bySource = item.find("credits_by_source");
            if (!bySource || !bySource->isObject()) continue;
            for (const auto& [src, val] : bySource->members()) {
                (void)src;
                if (val.isNumber()) {
                    sum += val.asDouble(0.0);
                    found = true;
                } else if (val.isString()) {
                    try {
                        sum += std::stod(val.asString());
                        found = true;
                    } catch (...) {
                    }
                }
            }
        }
        if (found) return sum;
    }
    const Json* cf = session.find("credits_float");
    if (cf && cf->isNumber()) return cf->asDouble(0.0);
    const Json* af = session.find("amount_float");
    if (af && af->isNumber()) return af->asDouble(0.0);
    return 0.0;
}

static bool applySessionCacheUsage(const Json& response, const std::string& sessionId,
                                   Json& usage, std::string& reason,
                                   bool& estimatedFromCredits,
                                   SessionBillingBaseline* baseline = nullptr,
                                   const ModelCaps* caps = nullptr,
                                   int payIdentity = -1) {
    estimatedFromCredits = false;
    const Json* session = response.find("user_usage_group_by_session");
    if (!session || !session->isObject() ||
        session->get("session_id", Json("")).asString() != sessionId) {
        reason = "会话记录尚未落账或会话 ID 不匹配";
        return false;
    }
    const Json* extra = session->find("extra_info");
    long long input = 0, output = 0, cached = 0;
    if (!extra || !extra->isObject() ||
        !readUsageTokens(*extra, "input_token", input) ||
        !readUsageTokens(*extra, "output_token", output) ||
        input <= 0) {
        reason = "计费用量为空或缓存计数无效";
        return false;
    }
    bool hasCachedField = readUsageTokens(*extra, "cache_read_token", cached);
    for (const char* k : { "cache_read_input_tokens", "cached_tokens", "prompt_cache_hit_tokens" }) {
        long long alt = 0;
        if (readUsageTokens(*extra, k, alt)) {
            hasCachedField = true;
            if (alt > cached) cached = alt;
        }
    }
    if (!hasCachedField || cached > input) {
        reason = "计费用量为空或缓存计数无效";
        return false;
    }
    const long long baseIn = baseline ? baseline->input : 0;
    const long long baseOut = baseline ? baseline->output : 0;
    const long long baseCache = baseline ? baseline->cached : 0;
    const long long deltaIn = input - baseIn;
    const long long deltaOut = output - baseOut;
    long long deltaCache = cached - baseCache;
    long long prompt = 0, completion = 0;
    if (!readUsageTokens(usage, "prompt_tokens", prompt) ||
        !readUsageTokens(usage, "completion_tokens", completion) ||
        deltaIn <= 0 || deltaCache < 0 || deltaCache > deltaIn ||
        deltaIn != prompt || deltaOut != completion) {
        reason = "计费用量与本次 SSE 用量不一致";
        return false;
    }
    const double totalCredits = readSessionCredits(*session);
    const double deltaCredits = totalCredits - (baseline ? baseline->credits : 0.0);
    if (baseline) {
        baseline->input = input;
        baseline->output = output;
        baseline->cached = cached;
        baseline->credits = totalCredits;
    }
    Json details = usage.get("prompt_tokens_details", Json::object());
    if (!details.isObject()) details = Json::object();
    long long existing = details.get("cached_tokens", Json(0)).asInt(0);
    if (deltaCache == 0 && existing <= 0 && deltaCredits > 0.0 && caps &&
        _strnicmp(caps->configName.c_str(), "deepseek-v4.1-flash", 19) == 0) {
        (void)payIdentity;
        constexpr double inRate = 40.0;
        constexpr double cacheRate = 0.8;
        constexpr double outRate = 160.0;
        const double est = (deltaIn * inRate + deltaOut * outRate - deltaCredits * 1e6) / (inRate - cacheRate);
        if (est >= 64.0) {
            long long estCached = std::llround(est);
            if (estCached > deltaIn) estCached = deltaIn;
            if (estCached < 0) estCached = 0;
            deltaCache = estCached;
            estimatedFromCredits = true;
        }
    }
    // 不要用账单接口的 0 覆盖 SSE 已拿到的正值缓存命中。
    if (deltaCache > 0 || existing <= 0) {
        details.set("cached_tokens", Json(deltaCache));
        // 保留 SSE 的其余细分字段；cache_write_token=0 不代表没有建立缓存。
        usage.set("prompt_tokens_details", std::move(details));
    }
    return true;
}

void enrichSessionCacheUsage(const std::string& sessionId, http::Headers headers,
                             Json& usage, const std::string& host,
                             SessionBillingBaseline* baseline,
                             const ModelCaps* caps,
                             int payIdentity) {
    // 落账可能晚于 done：最多查三次，间隔 200/400ms，每阶段超时 800ms。
    // 总重试窗口到期后不再发起新请求；请求本身由 WinHTTP 短超时收束。
    constexpr int kAttempts = 3;
    constexpr int kTimeoutMs = 800;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    Json body = Json::object();
    body.set("session_id", Json(sessionId));
    headers.set("Accept", "application/json");
    std::string reason = "补查窗口已到期";
    int attempts = 0;
    for (int i = 0; i < kAttempts; ++i) {
        if (i > 0) {
            const auto delay = std::chrono::milliseconds(200 * i);
            if (std::chrono::steady_clock::now() + delay >= deadline) break;
            std::this_thread::sleep_for(delay);
        }
        if (std::chrono::steady_clock::now() >= deadline) break;
        headers.set("x-request-id", crypto::genUuid());
        ++attempts;
        auto response = http::send("POST",
            host + "/api/v1/commercial/get_session_usage",
            headers, body.dump(), kTimeoutMs, kTimeoutMs);
        if (!response.ok()) {
            reason = response.error.empty() ? "HTTP " + std::to_string(response.status) : response.error;
            // 鉴权/参数失败不重试，更不能把计费失败升级成聊天失败。
            if (response.status >= 400 && response.status < 500 &&
                response.status != 408 && response.status != 429) break;
            continue;
        }
        Json data;
        if (!Json::parse(response.body, data) || !data.isObject()) {
            reason = "计费接口返回无效 JSON";
            continue;
        }
        bool estimatedFromCredits = false;
        if (applySessionCacheUsage(data, sessionId, usage, reason, estimatedFromCredits, baseline, caps, payIdentity)) {
            LOG_I("缓存用量回填：session=%s cached=%lld%s attempts=%d", sessionId.c_str(),
                  usage.get("prompt_tokens_details", Json::object())
                       .get("cached_tokens", Json(0)).asInt(),
                  estimatedFromCredits ? " (账单精度反推)" : "", attempts);
            return;
        }
    }
    LOG_W("缓存用量补查失败，保留 SSE 用量：session=%s attempts=%d reason=%s",
          sessionId.c_str(), attempts, reason.c_str());
}

// 历史/客户端文本中若残留 opencode 原生标签，上游会将其识别为自己的工具
// 协议并在输出中途挂起。统一改写为中性标签后再上行。
static void sanitizeToolTags(std::string& text) {
    static const char* kFrom[] = {
        "</opencode_tool_call>", "<opencode_tool_call>",
        "</opencode_tool_result>", "<opencode_tool_result"
    };
    static const char* kTo[] = {
        "</tool_invoke>", "<tool_invoke>",
        "</tool_result>", "<tool_result"
    };
    for (size_t i = 0; i < 4; ++i) {
        size_t pos = 0;
        while ((pos = text.find(kFrom[i], pos)) != std::string::npos) {
            text.replace(pos, strlen(kFrom[i]), kTo[i]);
            pos += strlen(kTo[i]);
        }
    }
}

// 构造一条消息的 content parts：文本统一过标签消毒，图片原样透传（不得省略）。
static Json soloContent(const ChatMessage& m) {
    Json arr = Json::array();
    auto pushText = [&](std::string text) {
        sanitizeToolTags(text);
        if (text.empty()) return;
        Json t = Json::object();
        t.set("type", Json("text"));
        t.set("text", Json(text));
        arr.push_back(t);
    };
    if (!m.parts.empty()) {
        for (const auto& p : m.parts) {
            if (p.type == MessagePart::Text) {
                pushText(p.text);
            } else if (!p.url.empty()) {
                Json im = Json::object();
                im.set("type", Json("image_url"));
                Json iu = Json::object();
                iu.set("url", Json(p.url));
                im.set("image_url", iu);
                arr.push_back(im);
            }
        }
    } else {
        pushText(m.content);
    }
    return arr;
}

// 追加一条纯文本消息（system 协议注入等）；空文本不追加
static void appendSoloText(Json& messages, const std::string& role, std::string text) {
    sanitizeToolTags(text);
    if (text.empty()) return;
    Json m = Json::object();
    m.set("role", Json(role));
    Json arr = Json::array();
    Json t = Json::object();
    t.set("type", Json("text"));
    t.set("text", Json(text));
    arr.push_back(t);
    m.set("content", arr);
    messages.push_back(m);
}

// 追加一条归一化消息（含多模态 parts；含图片时即使无文本也必须追加）
static void appendSoloChatMessage(Json& messages, const std::string& role, const ChatMessage& m) {
    Json content = soloContent(m);
    if (content.size() == 0) return;
    Json msg = Json::object();
    msg.set("role", Json(role));
    msg.set("content", content);
    messages.push_back(msg);
}

// 只转换本次上行消息，不修改原始消息或 Responses 会话缓存。
static Json soloMessages(const std::vector<ChatMessage>& input) {
    Json messages = Json::array();
    std::vector<Json> pendingImages;
    std::map<std::string, std::string> toolNames;
    auto flushImages = [&] {
        for (auto& image : pendingImages) messages.push_back(std::move(image));
        pendingImages.clear();
    };
    // 工具调用走上游原生 function calling（body.tools），不再注入文本协议
    for (const auto& m : input) {
        std::string role = m.role == "developer" ? "system" : m.role;
        // 同一轮并行工具的结果全部发完，再补图片，保持调用/结果连续配对。
        if (role != "tool") flushImages();
        if (role == "tool") {
            // 原生 function calling 结果：role=tool + tool_call_id 关联；
            // 文本同样过标签消毒（工具输出里可能包含协议标签源码）。
            const std::string callId = m.toolCallId.empty() ? "unknown" : m.toolCallId;
            Json content = soloContent(m);
            Json text = Json::array();
            Json images = Json::array();
            for (size_t i = 0; i < content.size(); ++i) {
                const Json& part = content.at(i);
                if (part.get("type", Json("")).asString() == "image_url")
                    images.push_back(part);
                else
                    text.push_back(part);
            }
            if (!images.empty()) {
                // llm_utils_chat 不向模型传递 tool.content 中的图片；
                // 改用用户图片消息承载，并明确其工具来源，避免当作用户新指令。
                const auto name = toolNames.find(m.toolCallId);
                Json source = Json::object();
                source.set("tool_call_id", Json(callId));
                source.set("tool_name", Json(!m.toolName.empty() ? m.toolName :
                    (name != toolNames.end() ? name->second : "")));
                std::string label = "Tool result image: " + source.dump();
                sanitizeToolTags(label);
                Json parts = Json::array();
                Json marker = Json::object();
                marker.set("type", Json("text"));
                marker.set("text", Json(label));
                parts.push_back(marker);
                for (size_t i = 0; i < images.size(); ++i) parts.push_back(images.at(i));
                Json imageMessage = Json::object();
                imageMessage.set("role", Json("user"));
                imageMessage.set("content", std::move(parts));
                pendingImages.push_back(std::move(imageMessage));
                if (text.empty()) {
                    Json notice = Json::object();
                    notice.set("type", Json("text"));
                    notice.set("text", Json("Images follow."));
                    text.push_back(notice);
                }
            }
            Json msg = Json::object();
            msg.set("role", Json("tool"));
            msg.set("tool_call_id", Json(callId));
            if (!m.toolName.empty()) msg.set("name", Json(m.toolName));
            msg.set("content", std::move(text));
            messages.push_back(msg);
            continue;
        }
        if (role == "assistant" && !m.toolCalls.empty()) {
            toolNames.clear();
            // 原生 function calling 历史：tool_calls 数组，函数体键名为
            // 上游要求的 function_call；name 为空的条目剔除（必填校验）。
            Json msg = Json::object();
            msg.set("role", Json("assistant"));
            msg.set("content", soloContent(m));
            Json tcs = Json::array();
            for (const auto& tc : m.toolCalls) {
                if (tc.name.empty()) continue;
                toolNames[tc.id] = tc.name;
                Json fc = Json::object();
                fc.set("name", Json(tc.name));
                fc.set("arguments", Json(tc.arguments.empty() ? "{}" : tc.arguments));
                Json t = Json::object();
                t.set("id", Json(tc.id.empty() ? ("call_" + crypto::genUuid()) : tc.id));
                t.set("type", Json("function"));
                t.set("function_call", fc);
                tcs.push_back(t);
            }
            msg.set("tool_calls", tcs);
            messages.push_back(msg);
            continue;
        }
        if (role == "system") {
            appendSoloChatMessage(messages, "system", m);
            continue;
        }
        appendSoloChatMessage(messages, role, m);
    }
    flushImages();
    if (messages.empty()) appendSoloText(messages, "user", "");
    return messages;
}

UpResult upstreamSolo(const UpRequest& req, Account& acc, const ModelCaps& caps, const UpSink& sink) {
    UpResult r;
    auto cfg = settings::get();
    std::string configName = caps.configName.empty() ? req.model : caps.configName;

    bool personalAccount;
    { std::lock_guard lock(acc.refreshMtx); personalAccount = !acc.auth.isSaas(); }
    const std::string sessionId = crypto::genUuid();
    Json body = Json::object();
    body.set("session_id", Json(sessionId));
    // 个人账号按请求隔离计费归属；企业账号保持原有双 UUID 行为。
    body.set("conversation_id", Json(personalAccount ? sessionId : crypto::genUuid()));
    body.set("messages", soloMessages(req.messages));
    // Raw v2 的 function 通过请求头传递，模型名使用详情目录中的原生档案。
    const std::string ideFunction = caps.ideFunction.empty() ? "chat_v3" : caps.ideFunction;
    body.set("stream", Json(true));
    body.set("config_name", Json(configName));
    // Raw v2：普通模式为 0，Max 为 2；上下文容量由 __dev / __max 档案决定。
    std::string upstreamModel = caps.modelName;
    if (req.maxMode && !caps.maxModelName.empty()) upstreamModel = caps.maxModelName;
    body.set("mode_type", Json(req.maxMode ? 2 : 0));
    body.set("model_name", Json(upstreamModel.empty() ? configName : upstreamModel));
    body.set("config_source", Json(caps.configSource));
    body.set("is_custom_model", Json(false));
    // Raw v2 使用 reasoning_effort_level，继续透传现有档位设置。
    if (!req.reasoningEffort.empty()) {
        body.set("reasoning_effort_level", Json(req.reasoningEffort));
    }
    LOG_I("Raw v2：config=%s model=%s function=%s mode_type=%d effort=%s",
          configName.c_str(), upstreamModel.c_str(), ideFunction.c_str(),
          req.maxMode ? 2 : 0, req.reasoningEffort.c_str());
    // 原生 function calling：tools[].function.parameters 上游要求为 JSON
    // 字符串（OpenAI 为对象）；工具调用以 tool_calls 增量事件返回。
    if (!req.tools.empty()) {
        Json toolsArr = Json::array();
        for (const auto& td : req.tools) {
            Json fn = Json::object();
            fn.set("name", Json(td.name));
            fn.set("description", Json(td.description));
            fn.set("parameters", Json(td.parameters.empty() ? "{}" : td.parameters));
            Json wrap = Json::object();
            wrap.set("type", Json("function"));
            wrap.set("function", fn);
            toolsArr.push_back(wrap);
        }
        body.set("tools", toolsArr);
        body.set("tool_choice", Json("auto"));
    }

    http::Headers hd = ideHeaders(acc, cfg->ideVersion, cfg->ideVersionCode, true);
    hd.set("X-Ide-Function", ideFunction);
    hd.set("X-App-Function", ideFunction);
    std::string host;
    { std::lock_guard lock(acc.refreshMtx); host = acc.auth.isSaas() ? acc.auth.host : kSoloHost; }
    auto stream = http::openStream("POST", host + "/api/ide/v2/llm_raw_chat",
                                   hd, body.dump(), cfg->firstEventTimeoutSec * 1000,
                                   cfg->upstreamTimeoutSec * 1000);
    if (!stream || stream->status == 0) {
        r.error = "打开失败: " + (stream ? stream->error : std::string("null"));
        return r;
    }
    r.httpStatus = stream->status;
    if (stream->status != 200) {
        r.httpStatus = stream->status;
        r.code = stream->status == 401 ? 1001 : 0;
        r.error = "raw chat v2 HTTP " + std::to_string(stream->status) + ": " + upstreamErrorDetail(*stream);
        return r;
    }

    bool sawDone = false, aborted = false;
    // Each stream owns its queue count, including on errors and early returns.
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
    // 原生 function calling：上游 tool_calls 为流式增量（首帧 id/name，
    // 后续帧按 index 追加 arguments 片段）。先按 index 累积，done 时一次性
    // 下发完整调用，与下游"完整工具事件"语义对齐。
    struct NativeTool { std::string id, name, args; };
    std::map<int, NativeTool> nativeTools;
    bool firstTokenEmitted = false;
    auto emit = [&](UpEvent e) -> bool {
        if (e.type == UpEvent::Text || e.type == UpEvent::Reason || e.type == UpEvent::ToolCall)
            firstTokenEmitted = true;
        if (!sink(e)) {
            aborted = true;
            return false;
        }
        return true;
    };
    auto flushNativeTools = [&]() -> bool {
        for (auto& kv : nativeTools) {
            if (kv.second.name.empty()) continue;
            UpEvent e;
            e.type = UpEvent::ToolCall;
            e.toolIndex = kv.first;
            e.toolId = kv.second.id;
            e.toolName = kv.second.name;
            e.toolArgs = kv.second.args.empty() ? "{}" : kv.second.args;
            if (!emit(e)) return false;
        }
        return true;
    };
    SseParser sse;
    sse.setHandler([&](const std::string& evName, const std::string& payload) -> bool {
        std::string ev = evName.empty() ? "message" : evName;
        for (auto& c : ev) c = (char)tolower((unsigned char)c);
        if (ev == "request_wait_in_queue" || ev == "queue_begin") {
            queue.set(true);
            return true;
        }
        if (ev == "queue_end") {
            queue.set(false);
            return true;
        }
        if (ev == "done" || ev == "error" || payload == "[DONE]") queue.set(false);
        if (payload == "[DONE]") {
            sawDone = true;
            return false;
        }
        Json data;
        if (!Json::parse(payload, data)) return true;
        if (ev == "error") {
            r.code = (int)data.get("code", Json(0)).asInt(0);
            r.error = "trae " + std::to_string(r.code) + ": " + data.get("message", Json("")).asString();
            return false;
        }
        if (ev == "token_usage" || ev == "notify_usage" || ev == "usage") {
            // usage 提取:优先嵌套 usage 对象(协议预留);否则读平铺字段
            // (2026-09-19 探针实测:上游 token_usage 为平铺
            // prompt_tokens/completion_tokens/total_tokens,见 dist/sse_probe.log)
            const Json* u = data.find("usage");
            if (u && u->isObject()) {
                r.usage = *u;
                Json pd = r.usage.get("prompt_tokens_details", Json::object());
                if (!pd.isObject()) pd = Json::object();
                long long cached = pd.get("cached_tokens", Json(0)).asInt(0);
                if (cached <= 0) cached = u->get("cache_read_input_tokens", Json(0)).asInt(0);
                if (cached <= 0) cached = u->get("cached_tokens", Json(0)).asInt(0);
                if (cached <= 0) cached = data.get("cache_read_input_tokens", Json(0)).asInt(0);
                if (cached > 0) {
                    pd.set("cached_tokens", Json(cached));
                    r.usage.set("prompt_tokens_details", std::move(pd));
                }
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
            AccountPool::instance().updateCreditsFromEvent(acc, data);
            return true;
        }
        if (ev == "progress_notice" || ev == "metadata" || ev == "extra_info" || ev == "timing_cost")
            return true;
        if (ev == "done") {
            // 工具调用参数在 done 前已累积完整，先于结束事件下发
            if (!flushNativeTools()) { aborted = true; return false; }
            std::string fr = data.get("finish_reason", Json("")).asString();
            r.finishReason = fr.empty() ? "stop" : fr;
            sawDone = true;
            return false;
        }
        if (ev == "output" || ev == "message" || ev == "text") {
            queue.set(false);
            // 原生工具调用（流式增量，按 index 累积，done 时统一 flush）
            const Json* tcs = data.find("tool_calls");
            if (tcs && tcs->isArray()) {
                if (!tcs->empty() && !firstTokenEmitted) {
                    firstTokenEmitted = true;
                    UpEvent meta;
                    meta.type = UpEvent::Meta;
                    sink(meta);
                }
                for (size_t i = 0; i < tcs->size(); ++i) {
                    const Json& tc = tcs->at(i);
                    int idx = (int)tc.get("index", Json((double)i)).asInt((long long)i);
                    std::string id = tc.get("id", Json("")).asString();
                    std::string name, argsField, partialField;
                    const Json* fc = tc.find("function_call");
                    if (fc && fc->isObject()) {
                        name = fc->get("name", Json("")).asString();
                        argsField = fc->get("arguments", Json("")).asString();
                        partialField = fc->get("partial_arguments", Json("")).asString();
                    } else {
                        // 兼容 OpenAI 形态 function.name / function.arguments
                        const Json* fn = tc.find("function");
                        if (fn && fn->isObject()) {
                            name = fn->get("name", Json("")).asString();
                            argsField = fn->get("arguments", Json("")).asString();
                            partialField = fn->get("partial_arguments", Json("")).asString();
                        }
                    }
                    NativeTool& nt = nativeTools[idx];
                    if (!id.empty()) nt.id = id;
                    if (!name.empty()) nt.name = name;
                    // 参数分片口径：partial_arguments 是本帧增量片段，直接追加；
                    // arguments 在不同模型上既可能是增量片段，也可能是从头开始的
                    // 累计快照——若新串以已累积内容为前缀则按快照覆盖，否则追加。
                    if (!partialField.empty()) {
                        nt.args += partialField;
                    } else if (!argsField.empty()) {
                        if (nt.args.empty()) {
                            nt.args = argsField;
                        } else if (argsField.size() >= nt.args.size() &&
                                   argsField.compare(0, nt.args.size(), nt.args) == 0) {
                            nt.args = argsField;  // 累计快照
                        } else if (argsField == nt.args) {
                            // 重复快照，忽略
                        } else {
                            nt.args += argsField; // 增量片段
                        }
                    }
                }
            }
            // llm_utils_chat 的 content / response 都是增量；重复片段也是正文，
            // 不能按累计快照去重（例如连续两个 /my 必须原样保留）。
            const Json* txt = data.find("content");
            if (txt && txt->isString() && !txt->asString().empty()) {
                UpEvent e;
                e.type = UpEvent::Text;
                e.text = txt->asString();
                if (!emit(e)) return false;
            }
            txt = data.find("response");
            if (txt && txt->isString() && !txt->asString().empty()) {
                UpEvent e;
                e.type = UpEvent::Text;
                e.text = txt->asString();
                if (!emit(e)) return false;
            }
            // reasoning / reasoning_content 同样为增量，保持上游分片原文。
            const Json* rs = data.find("reasoning");
            if (rs && rs->isString() && !rs->asString().empty()) {
                UpEvent e;
                e.type = UpEvent::Reason;
                e.text = rs->asString();
                if (!emit(e)) return false;
            }
            rs = data.find("reasoning_content");
            if (rs && rs->isString() && !rs->asString().empty()) {
                UpEvent e;
                e.type = UpEvent::Reason;
                e.text = rs->asString();
                if (!emit(e)) return false;
            }
        }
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
    if (!r.error.empty()) return r;
    if (!sawDone) {
        r.error = (queue.waiting ? "上游排队期间：" : "") +
            (stream->error.empty() ? std::string("上游提前关闭流，未收到结束事件") : stream->error);
        r.code = -1;
        return r;
    }
    r.ok = true;
    r.model = configName;
    stream->close();
    if (personalAccount) {
        try {
            // 沿用本次上游请求的账号鉴权，在两种 API 最终 usage/使用记录之前补齐。
            enrichSessionCacheUsage(sessionId, hd, r.usage, kSoloHost);
        } catch (const std::exception& e) {
            LOG_W("缓存用量补查异常，保留 SSE 用量：session=%s reason=%s",
                  sessionId.c_str(), e.what());
        }
    }
    return r;
}
