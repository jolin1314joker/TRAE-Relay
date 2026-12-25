#pragma once
#include "accounts/AccountPool.h"
#include <functional>

struct CredentialRow {
    std::string id, name, source, creditError;
    long long acquired = 0, creditTime = 0;
    double credits = -1;
    bool enabled = false;
    bool enterprise = false;
    bool autoCheckin = false;
    long long checkinDay = 0;
    int checkinResult = 2;
    std::string tenantName;
    Json enterpriseUsage = Json::object();
};

namespace credentials {
struct ImportResult {
    int imported = 0;
    int skipped = 0;
    std::string lastImportedId;
    std::string summary;
};
void initialize();
std::vector<CredentialRow> rows();
std::string source();
std::string message();
std::string displayName(const Account& account);
bool busy();
bool setSource(const std::string& source, std::string& error);
bool enable(const std::string& id, std::string& error);
bool remove(const std::string& id, std::string& error);
bool rename(const std::string& id, const std::string& name, std::string& error);
bool discover(std::string& error);
bool importFromTxtFiles(const std::vector<std::wstring>& filePaths, ImportResult& out, std::string& error);
bool isTraeClientRunning();
bool launchMultiOpen(const std::string& id, std::string& error);
bool injectDesktopClient(const std::string& id, bool killRunning, std::string& error);
void refreshAll();
struct CheckinAllResult {
    int succeeded = 0;
    int already = 0;
    int failed = 0;
    int skipped = 0;
    std::string summary;
};
void checkinAll(CheckinAllResult& out);
bool setAutoCheckin(const std::string& id, bool enabled, std::string& error);
long long checkinDay();
bool hasDueCheckin(long long day, long long now);
void runAutoCheckins(std::stop_token stop);
void saveCheckinResult(const Account& account, long long day, int result);
int savedCheckinResult(const std::string& id, long long day);
bool startLogin(std::string& error);
void stopLogin();
bool refreshWeb(AuthData& auth, std::string& error);
bool persist(const Account& account, std::string& error);
}
