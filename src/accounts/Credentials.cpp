#include "accounts/Credentials.h"
#include "accounts/WebLogin.h"
#include "accounts/RequestDevice.h"
#include "accounts/Saas.h"
#include "accounts/TokenRefresh.h"
#include "common/Crypto.h"
#include "upstream/ModelCatalog.h"
#include <windows.h>
#include <wincrypt.h>
#include <tlhelp32.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <ctime>
#include <map>
#include "common/Log.h"

namespace credentials {
namespace {
std::recursive_mutex guard;
Json registry=Json::object();
bool initialized=false, healthy=true;
std::string notice;
std::atomic<bool> refreshing{false};
bool autoCheckinEnabled(const Json& row) {
    return row.get("source",Json("")).asString() == "web" &&
           row.get("accountType",Json("")).asString() != "saas" &&
           row.get("autoCheckin",Json(true)).asBool();
}
bool checkinDue(const Json& row, long long day, long long now) {
    if (row.get("accountType",Json("")).asString() == "saas") return false;
    const auto source = row.get("source",Json("")).asString();
    if (source == "web") {
        if (!autoCheckinEnabled(row)) return false;
    } else if (source != "default" || registry.get("source",Json("")).asString() != "default" ||
               row.get("id",Json("")).asString() != registry.get("active",Json("")).asString()) return false;
    auto savedDay = row.get("checkinDay",Json(0)).asInt();
    int result = (int)row.get("checkinResult",Json(2)).asInt();
    if (savedDay == day && (result == 0 || result == 1 || result == -2 || result == -3)) return false;
    return savedDay != day || row.get("checkinRetryAt",Json(0)).asInt() <= now;
}
std::filesystem::path root(){return std::filesystem::u8path(exeDir())/L"auth";}
void migrateLegacyDirectory(){
    auto legacy=std::filesystem::u8path(exeDir())/L"credentials";
    if(std::filesystem::exists(root())||!std::filesystem::exists(legacy))return;
    std::error_code error;
    std::filesystem::rename(legacy,root(),error);
    if(error)throw std::runtime_error("旧凭据目录迁移到 auth 失败，请关闭其他实例后重试");
}
std::string str(const Json& j,const char* k){return j.get(k,Json("")).asString();}
std::filesystem::path vault(const std::string& id){if(id.empty()||id.find_first_not_of("0123456789abcdef-")!=std::string::npos)throw std::runtime_error("凭据标识无效");return root()/std::filesystem::u8path(id+".dpapi");}
std::string readFile(const std::filesystem::path& p){std::ifstream in(p,std::ios::binary);if(!in)throw std::runtime_error("无法读取凭据文件");return std::string(std::istreambuf_iterator<char>(in),{});}
void atomicWrite(const std::filesystem::path& p,const std::string& text){
    std::filesystem::create_directories(p.parent_path());auto tmp=p;tmp+=L".tmp";
    {std::ofstream out(tmp,std::ios::binary|std::ios::trunc);if(!out||!out.write(text.data(),text.size())||!out.flush())throw std::runtime_error("凭据保存失败");}
    if(!MoveFileExW(tmp.c_str(),p.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("凭据文件替换失败");
}
void commit(const Json& next){if(!healthy)throw std::runtime_error("凭据目录损坏，请先恢复 index.json，已停止覆盖");atomicWrite(root()/L"index.json",next.dump(true));registry=next;}
std::string protect(const std::string& bytes,bool decrypt){
    DATA_BLOB in{(DWORD)bytes.size(),(BYTE*)bytes.data()},out{};
    BOOL ok=decrypt?CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out):CryptProtectData(&in,L"TraeRelay account",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out);
    if(!ok)throw std::runtime_error("无法解密或加密凭据，请使用保存时的 Windows 用户");
    std::string result((char*)out.pbData,out.cbData);SecureZeroMemory(out.pbData,out.cbData);LocalFree(out.pbData);return result;
}
Json pack(const Account& a){
    Json j=a.auth.raw.isObject()?a.auth.raw:Json::object();
    j.set("generation",a.auth.credentialGeneration);j.set("token",a.auth.accessToken);j.set("refreshToken",a.auth.refreshToken);j.set("userId",a.auth.userId);j.set("expiredAt",a.auth.expiredRaw);j.set("host",a.auth.host);j.set("clientId",a.auth.clientId);j.set("privateBlob",a.auth.devicePrivateBlob);j.set("deviceInfo",a.auth.deviceInfo);j.set("machineId",a.machineId);j.set("deviceId",a.deviceId);j.set("editionId",a.editionId);return j;
}
void writeAccount(const Account& a){auto text=pack(a).dump();auto encrypted=protect(text,false);SecureZeroMemory(text.data(),text.size());atomicWrite(vault(a.auth.credentialId),encrypted);}
std::shared_ptr<Account> load(const Json& row, bool prepareDevice = true){
    auto text=protect(readFile(vault(str(row,"id"))),true);Json j;bool ok=Json::parse(text,j);SecureZeroMemory(text.data(),text.size());if(!ok)throw std::runtime_error("凭据内容损坏");
    auto a=std::make_shared<Account>();auto& d=a->auth;d.raw=j;d.credentialId=str(row,"id");d.credentialGeneration=str(row,"generation");d.accessToken=str(j,"token");d.refreshToken=str(j,"refreshToken");d.userId=str(j,"userId");d.expiredRaw=str(j,"expiredAt");d.expiredTs=Storage::parseExpiry(d.expiredRaw);d.host=str(j,"host");d.clientId=str(j,"clientId");d.devicePrivateBlob=str(j,"privateBlob");d.deviceInfo=j.get("deviceInfo",Json());a->machineId=str(j,"machineId");a->deviceId=str(j,"deviceId");a->editionId=str(j,"editionId");a->nickname=str(row,"name");a->credits=row.get("credits",Json(-1)).asDouble(-1);
    saas::restoreIdentity(d);
    a->enterpriseUsage=row.get("enterpriseUsage",Json::object());if(d.accessToken.empty())throw std::runtime_error("凭据缺少 token，请重新登录");
    if (prepareDevice && !d.isSaas() && requestDevice::ensure(*a, str(row,"source") == "default")) writeAccount(*a);
    return a;
}
int find(const std::string& id){auto& rows=registry["rows"];for(size_t i=0;i<rows.size();++i)if(str(rows[i],"id")==id)return (int)i;return -1;}
bool switchTo(const std::string& id,Json next,std::string& error){
    try {
        if(refreshing.load()){error="正在处理账号任务，请完成后再切换";return false;}
        auto current=AccountPool::instance().accounts();
        std::unique_lock<std::recursive_mutex> tokenLock;
        if(!current.empty()){
            tokenLock=std::unique_lock<std::recursive_mutex>(current.front()->refreshMtx,std::try_to_lock);
            if(!tokenLock.owns_lock()){error="正在刷新当前账号凭据，请稍后再切换或删除";return false;}
        }
        std::shared_ptr<Account>a;int i=find(id);if(!id.empty()){if(i<0)throw std::runtime_error("凭据不存在");a=load(registry["rows"][i]);}
        next.set("active",id);
        if(!AccountPool::instance().replaceActive(a,[&]{commit(next);})){error="当前账号仍有请求，请等请求结束后再切换或删除";return false;}
        ModelCatalog::instance().requestRefresh();
        return true;
    }catch(const std::exception&e){error=e.what();return false;}
}
bool add(std::shared_ptr<Account>a,const std::string& src,std::string& error){
    std::lock_guard lock(guard);try{auto current=AccountPool::instance().accounts();std::unique_lock<std::recursive_mutex> tokenLock;if(!current.empty()){tokenLock=std::unique_lock<std::recursive_mutex>(current.front()->refreshMtx,std::try_to_lock);if(!tokenLock.owns_lock()){error="Credential refresh in progress; retry shortly";return false;}}Json next=registry;int existing=-1;auto fingerprint=crypto::sha512Hex(a->auth.userId+"|"+a->editionId+(a->auth.isSaas()?"|saas|"+a->auth.tenantId:"" ));for(size_t i=0;i<next["rows"].size();++i){auto& r=next["rows"][i];if(str(r,"fingerprint")==fingerprint&&str(r,"source")==src){existing=(int)i;break;}}
        Json r=existing>=0?next["rows"][existing]:Json::object();std::string id=existing>=0?str(r,"id"):crypto::genUuid();a->auth.credentialId=id;a->auth.credentialGeneration=crypto::genUuid();
        if(str(registry,"active")==id){auto current=AccountPool::instance().accounts();if(!current.empty()&&current.front()->active.load()>0){error="该账号有请求进行中，请结束后重新登录";return false;}}
        if (!a->auth.isSaas()) {
            // 重新登录或重新读取时复用已保存的设备；本次取得的登录凭据照常更新。
            if (existing >= 0) {
                auto previous = load(r, false);
                a->auth.raw.set("requestDevice", previous->auth.raw.get("requestDevice", Json::object()));
                if (src == "default" && requestDevice::validId(previous->deviceId))
                    a->deviceId = previous->deviceId;
            }
            requestDevice::ensure(*a, src == "default");
        }
        r.set("id",id);r.set("generation",a->auth.credentialGeneration);r.set("source",src);r.set("accountType",a->auth.isSaas()?"saas":"personal");r.set("tenantName",a->auth.tenantName);r.set("enterpriseUsage",Json::object());r.set("fingerprint",fingerprint);if(str(r,"name").empty())r.set("name",a->nickname);else a->nickname=str(r,"name");if(existing<0||src=="web")r.set("acquired",Json((int64_t)time(nullptr)));r.set("credits",Json(-1));r.set("creditTime",Json(0));r.set("creditError","");writeAccount(*a);
        if(!r.find("autoCheckin"))r.set("autoCheckin",Json(autoCheckinEnabled(r)));
        if(existing>=0)next["rows"][existing]=r;else next["rows"].push_back(r);
        if(str(registry,"active")==id){if(!AccountPool::instance().replaceActive(a,[&]{commit(next);})){error="Account is busy; saved credentials will be used on restart";return false;}ModelCatalog::instance().requestRefresh();}else commit(next);return true;
    }catch(const std::exception&e){error=e.what();return false;}
}
}
void initialize(){
    std::lock_guard lock(guard);if(initialized)return;initialized=true;registry.set("source","");registry.set("active","");registry.set("rows",Json::array());
    try {migrateLegacyDirectory();auto p=root()/L"index.json";if(std::filesystem::exists(p)){Json j;if(!Json::parse(readFile(p),j)||!j.get("rows",Json()).isArray()||(str(j,"source")!=""&&str(j,"source")!="default"&&str(j,"source")!="web"))throw std::runtime_error("凭据索引损坏，未加载账号");registry=j;
            if(!str(j,"source").empty()) {
                int i=find(str(j,"active"));if(i>=0&&str(j["rows"][i],"source")==str(j,"source")) {
                    // 注册服务暂时不可用时保留完整索引，允许稍后重新启用账号。
                    try { AccountPool::instance().replaceActive(load(j["rows"][i])); }
                    catch (const std::exception& e) { notice=e.what(); }
                }
            }
        }
        // 首次启动不自动读取本机默认目录凭据，由用户在「凭据管理」中主动选择。
    }catch(const std::exception&e){healthy=false;notice=e.what();}
}
std::string displayName(const Account& a){std::lock_guard lock(guard);int i=find(a.auth.credentialId);return i>=0?str(registry["rows"][i],"name"):a.nickname;}
std::string source(){std::lock_guard lock(guard);return str(registry,"source");}
std::string message(){std::lock_guard lock(guard);auto login=webLogin::message();return login.empty()?notice:login;}
bool busy(){return refreshing||webLogin::busy();}
std::vector<CredentialRow> rows(){std::lock_guard lock(guard);std::vector<CredentialRow>out;auto accounts=AccountPool::instance().accounts();
    for(size_t i=0;i<registry["rows"].size();++i){auto&r=registry["rows"][i];if(str(r,"source")!=str(registry,"source"))continue;CredentialRow v;v.id=str(r,"id");v.name=str(r,"name");v.enterprise=str(r,"accountType")=="saas";v.autoCheckin=autoCheckinEnabled(r);v.checkinDay=r.get("checkinDay",Json(0)).asInt();v.checkinResult=(int)r.get("checkinResult",Json(2)).asInt();v.tenantName=str(r,"tenantName");v.enterpriseUsage=r.get("enterpriseUsage",Json::object());v.source=str(r,"source");v.acquired=r.get("acquired",Json(0)).asInt();v.credits=r.get("credits",Json(-1)).asDouble(-1);v.creditTime=r.get("creditTime",Json(0)).asInt();v.creditError=str(r,"creditError");v.enabled=str(registry,"active")==v.id&&!accounts.empty();if(v.enabled){v.enterprise=accounts.front()->auth.isSaas();v.tenantName=accounts.front()->auth.tenantName;v.enterpriseUsage=saas::usage(*accounts.front());v.credits=accounts.front()->credits.load();if(accounts.front()->creditsCheckedAt.load()>v.creditTime){v.creditTime=accounts.front()->creditsCheckedAt.load();v.creditError.clear();}}out.push_back(v);}return out;
}
bool discover(std::string& error){std::lock_guard lock(guard);if(str(registry,"source")!="default"){error="请先选择默认目录来源";return false;}bool any=false;
    for(auto&ed:Storage::discoverEditions()){auto a=std::make_shared<Account>();if(!Storage::readAuth(ed.userDir,a->auth,error))continue;a->machineId=Storage::readMachineId(ed.userDir);a->deviceId=Storage::readAhaDeviceId(ed.userDir);a->editionId=ed.id;a->nickname="Trae-"+a->auth.userId.substr(a->auth.userId.size()>4?a->auth.userId.size()-4:0);if(!add(a,"default",error))return false;any=true;}
    if(!any&&error.empty())error="默认目录中未发现已登录账号";if(any)error.clear();return any;
}
bool setSource(const std::string& src,std::string& error){std::lock_guard lock(guard);if(src!=""&&src!="default"&&src!="web")return false;if(source()==src)return true;Json next=registry;next.set("source",src);return switchTo("",next,error);}
bool enable(const std::string& id,std::string& error){std::lock_guard lock(guard);int i=find(id);if(i<0||str(registry["rows"][i],"source")!=source()){error="请选择当前来源中的账号";return false;}return switchTo(id,registry,error);}
bool remove(const std::string& id,std::string& error){std::lock_guard lock(guard);int idx=find(id);if(idx<0){error="账号已删除";return false;}Json next=registry;Json rows=Json::array();for(size_t i=0;i<registry["rows"].size();++i)if((int)i!=idx)rows.push_back(registry["rows"][i]);next.set("rows",rows);
    try{if(str(registry,"active")==id){if(!switchTo("",next,error))return false;}else commit(next);std::error_code ec;std::filesystem::remove(vault(id),ec);if(ec){error="账号已停用并移出列表，但加密文件删除失败";return false;}return true;}catch(const std::exception&e){error=e.what();return false;}
}
bool rename(const std::string& id,const std::string& name,std::string& error){std::lock_guard lock(guard);try{int i=find(id);if(i<0||name.find_first_not_of(" \t\r\n")==std::string::npos||name.size()>200){error="名称不能为空，最多 200 字节";return false;}auto next=registry;next["rows"][i].set("name",name);commit(next);return true;}catch(const std::exception&e){error=e.what();return false;}}
bool persist(const Account& a,std::string& error){std::lock_guard lock(guard);if(a.auth.credentialId.empty())return true;int i=find(a.auth.credentialId);if(i<0||str(registry["rows"][i],"generation")!=a.auth.credentialGeneration)return true;try{writeAccount(a);return true;}catch(const std::exception&e){error=e.what();return false;}}
bool refreshWeb(AuthData& auth,std::string& error){return webLogin::refresh(auth,error);}
void refreshAll(){if(refreshing.exchange(true))return;try{auto list=rows();for(auto&r:list){std::shared_ptr<Account>a;{std::lock_guard lock(guard);int i=find(r.id);if(i<0)continue;auto active=AccountPool::instance().accounts();if(!active.empty()&&active.front()->auth.credentialId==r.id)a=active.front();else a=load(registry["rows"][i]);}
        auto before = a->creditsUpdated.load();
        AccountPool::instance().refreshCredits(a.get());{std::lock_guard lock(guard);int i=find(r.id);if(i>=0){auto next=registry;auto&row=next["rows"][i];row.set("credits",Json(a->credits.load()));row.set("accountType",a->auth.isSaas()?"saas":"personal");row.set("tenantName",a->auth.tenantName);row.set("enterpriseUsage",saas::usage(*a));if(a->creditsUpdated.load()>before)row.set("creditTime",Json((int64_t)time(nullptr)));row.set("creditError",a->creditsUpdated.load()==before?"刷新失败":"");commit(next);}}}
        std::lock_guard lock(guard);notice.clear();
    }catch(const std::exception&e){std::lock_guard lock(guard);notice=e.what();}refreshing=false;
}
bool decodeJwtPayload(const std::string& jwt, Json& outPayload) {
    size_t dot1 = jwt.find('.');
    if (dot1 == std::string::npos) return false;
    size_t dot2 = jwt.find('.', dot1 + 1);
    if (dot2 == std::string::npos || dot2 <= dot1 + 1) return false;
    std::string seg = jwt.substr(dot1 + 1, dot2 - dot1 - 1);
    for (char& ch : seg) {
        if (ch == '-') ch = '+';
        else if (ch == '_') ch = '/';
    }
    while (seg.size() % 4 != 0) seg.push_back('=');
    std::vector<uint8_t> bytes;
    if (!crypto::base64Decode(seg, bytes) || bytes.empty()) return false;
    std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    bool ok = Json::parse(text, outPayload) && outPayload.isObject();
    SecureZeroMemory(text.data(), text.size());
    return ok;
}
void applyJwtClaims(AuthData& d) {
    Json payload;
    if (!decodeJwtPayload(d.accessToken, payload)) return;
    if (const Json* data = payload.find("data"); data && data->isObject()) {
        std::string uid = str(*data, "id");
        if (!uid.empty()) d.userId = uid;
        std::string tid = str(*data, "tenant_id");
        if (!tid.empty()) d.tenantId = tid;
    }
    if (d.userId.empty()) {
        std::string sub = str(payload, "sub");
        if (!sub.empty()) d.userId = sub;
    }
    if (const Json* exp = payload.find("exp"); exp && exp->isNumber()) {
        long long ts = exp->asInt(0);
        if (ts > 0) {
            d.expiredTs = ts;
            d.expiredRaw = std::to_string(ts);
        }
    }
}
std::vector<Json> extractAccountObjects(const Json& root) {
    std::vector<Json> items;
    if (root.isObject()) {
        for (const char* key : { "accounts", "items" }) {
            if (const Json* arr = root.find(key); arr && arr->isArray()) {
                for (size_t i = 0; i < arr->size(); ++i) {
                    if (arr->at(i).isObject()) items.push_back(arr->at(i));
                }
                return items;
            }
        }
        if (!str(root, "token").empty() || !str(root, "refreshToken").empty() ||
            !str(root, "accessToken").empty() || !str(root, "refresh_token").empty()) {
            items.push_back(root);
        }
    } else if (root.isArray()) {
        for (size_t i = 0; i < root.size(); ++i) {
            if (root.at(i).isObject()) items.push_back(root.at(i));
        }
    }
    return items;
}
std::string firstNonEmpty(const Json& j, std::initializer_list<const char*> keys) {
    for (const char* k : keys) {
        std::string v = str(j, k);
        if (!v.empty()) return v;
    }
    return {};
}
std::string readTextFileUtf8(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("无法读取文件");
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
    return text;
}
std::string suffix4(const std::string& id) {
    return id.size() > 4 ? id.substr(id.size() - 4) : id;
}
bool startLogin(std::string& error){if(refreshing.load()){error="Account task in progress; retry shortly";return false;}if(source()!="web"){error="请先选择托管凭据来源";return false;}return webLogin::start([](std::shared_ptr<Account>a,std::string&e){return add(a,"web",e);},error);}
bool importFromTxtFiles(const std::vector<std::wstring>& filePaths, ImportResult& out, std::string& error) {
    out = ImportResult{};
    if (filePaths.empty()) {
        error = "未选择任何账号文件";
        return false;
    }
    if (webLogin::busy() || refreshing.exchange(true)) {
        error = "正在处理账号任务，请完成后再导入";
        return false;
    }
    struct Reset { ~Reset() { refreshing = false; } } reset;

    std::string lastErr;
    bool switchedToWeb = false;
    for (const auto& wpath : filePaths) {
        std::string text;
        try {
            text = readTextFileUtf8(std::filesystem::path(wpath));
        } catch (const std::exception& e) {
            lastErr = e.what();
            out.skipped++;
            continue;
        }
        Json root;
        std::string parseErr;
        if (!Json::parse(text, root, &parseErr)) {
            SecureZeroMemory(text.data(), text.size());
            lastErr = "JSON 解析失败: " + parseErr;
            out.skipped++;
            continue;
        }
        SecureZeroMemory(text.data(), text.size());
        auto items = extractAccountObjects(root);
        if (items.empty()) {
            lastErr = "文件中未找到有效的 accounts 条目";
            out.skipped++;
            continue;
        }
        for (const auto& item : items) {
            std::string name = firstNonEmpty(item, { "name", "nickname", "label" });
            std::string accessTok = firstNonEmpty(item, { "token", "accessToken", "access_token" });
            std::string refreshTok = firstNonEmpty(item, { "refreshToken", "RefreshToken", "refresh_token" });
            std::string deviceId = firstNonEmpty(item, { "deviceId", "device_id", "ahaDeviceId" });
            std::string machineId = firstNonEmpty(item, { "machineId", "machine_id" });
            if (accessTok.empty() && refreshTok.empty()) {
                lastErr = "条目缺少 token 和 refreshToken";
                out.skipped++;
                continue;
            }
            auto a = std::make_shared<Account>();
            a->editionId = "cn";
            a->auth.host = "https://api.trae.cn";
            a->auth.clientId = "ono9krqynydwx5";
            a->auth.accessToken = accessTok;
            a->auth.refreshToken = refreshTok;
            a->auth.raw = Json::object();
            if (!machineId.empty()) a->machineId = machineId;
            if (requestDevice::validId(deviceId)) a->deviceId = deviceId;
            if (!a->auth.accessToken.empty()) applyJwtClaims(a->auth);
            const long long nowSec = (long long)time(nullptr);
            const bool isExpired = a->auth.expiredTs > 0 && a->auth.expiredTs <= nowSec;
            if ((a->auth.accessToken.empty() || token::needsRefresh(a->auth, nowSec)) &&
                !a->auth.refreshToken.empty()) {
                auto rr = token::exchangeToken(a->auth);
                if (rr.ok) {
                    a->auth = rr.auth;
                    if (a->auth.userId.empty() || a->auth.expiredTs == 0) applyJwtClaims(a->auth);
                } else {
                    LOG_W("TXT 导入账号令牌预刷新失败: %s", rr.error.c_str());
                    if (a->auth.accessToken.empty() || isExpired) {
                        std::string displayLabel = !name.empty() ? name : suffix4(a->auth.userId);
                        lastErr = "账号 " + displayLabel + " 的令牌已过期且刷新失败（" + rr.error +
                                  "），请改用续期后的最新文件（如 1-999号 续期备份.json 或 records.json）";
                        out.skipped++;
                        continue;
                    }
                }
            } else if (isExpired) {
                std::string displayLabel = !name.empty() ? name : suffix4(a->auth.userId);
                lastErr = "账号 " + displayLabel + " 的令牌已过期且缺少 refreshToken，请改用续期后的最新文件";
                out.skipped++;
                continue;
            }
            if (a->auth.userId.empty() || a->auth.accessToken.empty()) {
                lastErr = a->auth.userId.empty() ? "无法从 token 解析 userId" : "缺少有效 accessToken";
                out.skipped++;
                continue;
            }
            a->nickname = !name.empty() ? name : ("Trae-" + suffix4(a->auth.userId));
            if (!switchedToWeb) {
                std::lock_guard lock(guard);
                if (source() != "web") {
                    std::string switchErr;
                    if (!setSource("web", switchErr)) {
                        error = switchErr;
                        return false;
                    }
                }
                switchedToWeb = true;
            }
            std::string addErr;
            if (!add(a, "web", addErr)) {
                lastErr = addErr;
                out.skipped++;
                LOG_W("TXT 导入账号失败: %s", addErr.c_str());
                continue;
            }
            out.imported++;
            out.lastImportedId = a->auth.credentialId;
            LOG_I("TXT 导入账号成功 name=%s uid=%s", a->nickname.c_str(), logRedact(a->auth.userId).c_str());
        }
    }
    if (out.imported == 0) {
        error = lastErr.empty() ? "未能导入任何账号" : lastErr;
        return false;
    }
    out.summary = "已导入 " + std::to_string(out.imported) + " 个账号";
    if (out.skipped > 0) out.summary += "，跳过 " + std::to_string(out.skipped) + " 个无效条目";
    // 在持有 refreshing=true 之外由调用方/本函数处理自动启用
    refreshing = false;
    bool shouldAutoEnable = AccountPool::instance().accounts().empty() || out.imported == 1;
    if (shouldAutoEnable && !out.lastImportedId.empty()) {
        std::string enErr;
        if (enable(out.lastImportedId, enErr)) {
            auto active = AccountPool::instance().accounts();
            if (!active.empty()) AccountPool::instance().refreshCreditsAsync(active.front());
        } else if (!enErr.empty()) {
            LOG_W("导入后自动启用失败: %s", enErr.c_str());
        }
    }
    {
        std::lock_guard lock(guard);
        notice = out.summary;
    }
    return true;
}

namespace {
std::wstring widenUtf8Local(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
std::string sanitizeFolderName(const std::string& name, const std::string& fallback) {
    std::string out;
    for (unsigned char c : name) {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || c < 32)
            continue;
        out.push_back(static_cast<char>(c));
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    return out.empty() ? fallback : out;
}
bool spawnTraeProcess(const std::string& exeUtf8, const std::string& argsUtf8, std::string& error) {
    std::wstring exe = widenUtf8Local(exeUtf8);
    std::wstring cmd = L"\"" + exe + L"\"" + (argsUtf8.empty() ? L"" : (L" " + widenUtf8Local(argsUtf8)));
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                        CREATE_NEW_PROCESS_GROUP | DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
        error = "启动 Trae 客户端失败（错误码 " + std::to_string(GetLastError()) + "）";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
bool terminateTraeProcesses(DWORD waitMs) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    std::vector<DWORD> pids;
    PROCESSENTRY32W pe{ sizeof(pe) };
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"Trae CN.exe") == 0) pids.push_back(pe.th32ProcessID);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    std::vector<HANDLE> handles;
    for (DWORD pid : pids) {
        HANDLE hp = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
        if (hp) {
            TerminateProcess(hp, 0);
            handles.push_back(hp);
        }
    }
    if (!handles.empty()) {
        WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), TRUE, waitMs);
        for (HANDLE hp : handles) CloseHandle(hp);
    }
    return true;
}
} // namespace

bool isTraeClientRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    bool running = false;
    PROCESSENTRY32W pe{ sizeof(pe) };
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"Trae CN.exe") == 0) { running = true; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return running;
}

bool launchMultiOpen(const std::string& id, std::string& error) {
    std::shared_ptr<Account> a;
    try {
        std::lock_guard lock(guard);
        int i = find(id);
        if (i < 0) { error = "账号不存在"; return false; }
        auto active = AccountPool::instance().accounts();
        if (!active.empty() && active.front()->auth.credentialId == id) a = active.front();
        else a = load(registry["rows"][i]);
    } catch (const std::exception& e) { error = e.what(); return false; }
    std::string exe = Storage::detectTraeExePath();
    if (exe.empty()) { error = "未找到本机 Trae CN.exe 安装路径"; return false; }
    // 尽量确保令牌新鲜（失败不阻塞，保留原 token 供调试或提示）
    AccountPool::instance().ensureFreshToken(*a);
    std::string folder = sanitizeFolderName(a->nickname, "account") + "_" + suffix4(a->auth.userId);
    std::string profileDir = exeDir() + "\\trae-profiles\\" + folder;
    if (!Storage::writeAuthToDataDir(profileDir, a->auth, a->nickname, a->deviceId, a->machineId, error))
        return false;
    std::string args = "--user-data-dir=\"" + profileDir + "\"";
    if (!spawnTraeProcess(exe, args, error)) return false;
    LOG_I("已多开启动 Trae 实例: %s (%s)", a->nickname.c_str(), profileDir.c_str());
    return true;
}

bool injectDesktopClient(const std::string& id, bool killRunning, std::string& error) {
    std::shared_ptr<Account> a;
    try {
        std::lock_guard lock(guard);
        int i = find(id);
        if (i < 0) { error = "账号不存在"; return false; }
        auto active = AccountPool::instance().accounts();
        if (!active.empty() && active.front()->auth.credentialId == id) a = active.front();
        else a = load(registry["rows"][i]);
    } catch (const std::exception& e) { error = e.what(); return false; }
    std::string exe = Storage::detectTraeExePath();
    if (exe.empty()) { error = "未找到本机 Trae CN.exe 安装路径"; return false; }
    std::string dataDir = Storage::defaultTraeDataDir();
    if (dataDir.empty()) { error = "无法获取 %APPDATA%\\Trae CN 目录"; return false; }
    if (killRunning && isTraeClientRunning()) terminateTraeProcesses(3000);
    AccountPool::instance().ensureFreshToken(*a);
    if (!Storage::writeAuthToDataDir(dataDir, a->auth, a->nickname, a->deviceId, a->machineId, error))
        return false;
    if (!spawnTraeProcess(exe, "", error)) return false;
    LOG_I("已注入本机桌面 Trae 并启动: %s", a->nickname.c_str());
    return true;
}

void stopLogin(){webLogin::stop();}

long long checkinDay() {
    time_t now = time(nullptr);
    tm local{};
    if (localtime_s(&local, &now) != 0) return -1;
    return (local.tm_year + 1900LL) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday;
}

bool setAutoCheckin(const std::string& id, bool enabled, std::string& error) {
    std::lock_guard lock(guard);
    try {
        int i = find(id);
        if (i < 0) throw std::runtime_error("账号已删除");
        auto account = load(registry["rows"][i]);
        if (str(registry["rows"][i],"source") != "web" || account->auth.isSaas())
            throw std::runtime_error("每日自动签到仅适用于网页登录的个人账号");
        auto next = registry;
        next["rows"][i].set("autoCheckin",Json(enabled));
        commit(next);
        return true;
    } catch (const std::exception& e) { error = e.what(); return false; }
}

bool hasDueCheckin(long long day, long long now) {
    if (day < 0 || busy()) return false;
    std::lock_guard lock(guard);
    if (!healthy) return false;
    for (size_t i = 0; i < registry["rows"].size(); ++i)
        if (checkinDue(registry["rows"][i],day,now)) return true;
    return false;
}

int savedCheckinResult(const std::string& id, long long day) {
    std::lock_guard lock(guard);
    int i = find(id);
    if (i < 0 || registry["rows"][i].get("checkinDay",Json(0)).asInt() != day) return 2;
    return (int)registry["rows"][i].get("checkinResult",Json(2)).asInt();
}

void saveCheckinResult(const Account& account, long long day, int result) {
    std::lock_guard lock(guard);
    int i = find(account.auth.credentialId);
    if (i < 0 || str(registry["rows"][i],"generation") != account.auth.credentialGeneration) return;
    auto next = registry;
    auto& row = next["rows"][i];
    row.set("checkinDay",Json(day));
    row.set("checkinResult",Json(result));
    row.set("checkinRetryAt",Json((int64_t)time(nullptr) + 15 * 60));
    if (account.creditsCheckedAt.load() > 0) {
        row.set("credits",Json(account.credits.load()));
        row.set("creditTime",Json(account.creditsCheckedAt.load()));
        row.set("creditError","");
    }
    commit(next);
}

void checkinAll(CheckinAllResult& out) {
    out = CheckinAllResult{};
    if (webLogin::busy() || refreshing.exchange(true)) {
        out.summary = "正在处理其他任务，请稍候";
        return;
    }
    struct Reset { ~Reset() { refreshing = false; } } reset;
    std::vector<std::string> ids;
    {
        std::lock_guard lock(guard);
        for (size_t i = 0; i < registry["rows"].size(); ++i)
            ids.push_back(str(registry["rows"][i], "id"));
    }
    std::map<std::string, int> results;
    for (const auto& id : ids) {
        std::shared_ptr<Account> account;
        const auto day = checkinDay();
        try {
            {
                std::lock_guard lock(guard);
                int i = find(id);
                if (i < 0) continue;
                const Json& row = registry["rows"][i];
                if (str(row, "accountType") == "saas") {
                    ++out.skipped;
                    continue;
                }
                if (row.get("checkinDay", Json(0)).asInt() == day) {
                    int prev = (int)row.get("checkinResult", Json(2)).asInt();
                    if (prev == 0 || prev == 1 || prev == -2) {
                        ++out.already;
                        continue;
                    }
                }
                auto active = AccountPool::instance().accounts();
                if (!active.empty() && active.front()->auth.credentialId == id) account = active.front();
                else account = load(row);
            }
            if (account->auth.isSaas() || account->auth.userId.empty()) {
                ++out.skipped;
                continue;
            }
            const auto key = account->editionId + ":" + account->auth.userId;
            const auto prior = results.find(key);
            int result = prior == results.end() ? AccountPool::instance().doCheckin(*account) : prior->second;
            if (prior != results.end() && result >= 0)
                AccountPool::instance().refreshCredits(account.get());
            results[key] = result;
            saveCheckinResult(*account, day, result);
            if (result == 0) ++out.succeeded;
            else if (result == 1 || result == -2) ++out.already;
            else ++out.failed;
        } catch (const std::exception& e) {
            LOG_W("一键签到失败: %s", e.what());
            ++out.failed;
            std::lock_guard lock(guard);
            int i = find(id);
            if (i >= 0) {
                registry["rows"][i].set("checkinDay", Json(day));
                registry["rows"][i].set("checkinResult", Json(-1));
                registry["rows"][i].set("checkinRetryAt", Json((int64_t)time(nullptr) + 15 * 60));
                try { commit(registry); } catch (...) {}
            }
        }
    }
    out.summary = "一键签到完成：新签 " + std::to_string(out.succeeded) +
                  "，已签 " + std::to_string(out.already);
    if (out.failed > 0) out.summary += "，失败 " + std::to_string(out.failed);
    if (out.skipped > 0) out.summary += "，跳过 " + std::to_string(out.skipped);
}

void runAutoCheckins(std::stop_token stop) {
    // 与列表的批量刷新互斥，避免同一非活动账号的两个副本同时轮换 refresh token。
    if (webLogin::busy() || refreshing.exchange(true)) return;
    struct Reset { ~Reset() { refreshing = false; } } reset;
    std::vector<std::string> ids;
    {
        std::lock_guard lock(guard);
        for (size_t i = 0; i < registry["rows"].size(); ++i)
            if (checkinDue(registry["rows"][i],checkinDay(),time(nullptr)))
                ids.push_back(str(registry["rows"][i],"id"));
    }
    std::map<std::string,int> results;
    for (const auto& id : ids) {
        if (stop.stop_requested()) break;
        std::shared_ptr<Account> account;
        const auto day = checkinDay();
        try {
            {
                std::lock_guard lock(guard);
                int i = find(id);
                if (i < 0 || !checkinDue(registry["rows"][i],day,time(nullptr))) continue;
                auto active = AccountPool::instance().accounts();
                if (!active.empty() && active.front()->auth.credentialId == id) account = active.front();
                else account = load(registry["rows"][i]);
            }
            if (account->auth.isSaas() || account->auth.userId.empty()) {
                saveCheckinResult(*account,day,-1);
                continue;
            }
            const auto key = account->editionId + ":" + account->auth.userId;
            const auto prior = results.find(key);
            int result = prior == results.end() ? AccountPool::instance().doCheckin(*account) : prior->second;
            if (prior != results.end() && result >= 0)
                AccountPool::instance().refreshCredits(account.get());
            results[key] = result;
            saveCheckinResult(*account,day,result);
        } catch (const std::exception& e) {
            LOG_W("自动签到失败: %s", e.what());
            // 单个账号失效不阻塞其他账号；持久化失败也要阻止每秒重新发起。
            std::lock_guard lock(guard);
            int i = find(id);
            if (i >= 0) {
                registry["rows"][i].set("checkinDay",Json(day));
                registry["rows"][i].set("checkinResult",Json(-1));
                registry["rows"][i].set("checkinRetryAt",Json((int64_t)time(nullptr) + 15 * 60));
                try { commit(registry); } catch (...) {}
            }
        }
    }
}
}
