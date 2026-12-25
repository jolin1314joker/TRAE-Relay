#include "window/WindowController.h"
#include "ui/Dpi.h"
#include <algorithm>
#include <commdlg.h>
#include <ctime>
#include <vector>
#include "app/Config.h"

namespace ui {
using namespace visual;
namespace {
struct CredentialTableLayout {
    static constexpr int top = 286, rowHeight = 56, contentHeight = 54;
    static constexpr int checkinHeight = 24;
    static constexpr int checkinHintTop = (contentHeight + checkinHeight) / 2 - 4;
    int edge[7];
    explicit CredentialTableLayout(int width) {
        const int left = 48, right = width - 48;
        const int actionW = 248, checkinW = 92;
        const int flexible = std::max(260, (right - left) - actionW - checkinW);
        edge[0] = left;
        edge[1] = edge[0] + flexible * 28 / 100;
        edge[2] = edge[0] + flexible * 62 / 100;
        edge[3] = edge[0] + flexible * 82 / 100;
        edge[4] = right - actionW - checkinW;
        edge[5] = right - actionW;
        edge[6] = right;
    }
    R cell(int column, int y, int height) const { return {edge[column], y, edge[column+1]-edge[column], height}; }
};
std::vector<std::wstring> pickCredentialFiles(HWND owner) {
    std::vector<wchar_t> buffer(32768, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Trae 账号文件 (*.txt;*.json)\0*.txt;*.json\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrTitle = L"选择号商 TXT / JSON 账号文件（可多选）";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_HIDEREADONLY;
    std::vector<std::wstring> paths;
    if (!GetOpenFileNameW(&ofn)) return paths;
    const wchar_t* p = buffer.data();
    std::wstring first = p;
    p += first.size() + 1;
    if (*p == L'\0') {
        paths.push_back(std::move(first));
    } else {
        while (*p != L'\0') {
            std::wstring name = p;
            paths.push_back(first + L"\\" + name);
            p += name.size() + 1;
        }
    }
    return paths;
}
std::wstring dateText(long long value) {if(value<=0)return L"未查询";time_t t=(time_t)value;tm local{};localtime_s(&local,&t);wchar_t b[40];wcsftime(b,40,L"%Y-%m-%d %H:%M",&local);return b;}
std::string utf8(const std::wstring& text){int n=WideCharToMultiByte(CP_UTF8,0,text.data(),(int)text.size(),nullptr,0,nullptr,nullptr);std::string out(n,0);WideCharToMultiByte(CP_UTF8,0,text.data(),(int)text.size(),out.data(),n,nullptr,nullptr);return out;}
const wchar_t* checkinHint(const CredentialRow& row) {
    if(row.enterprise) return L"不适用";
    if(row.checkinDay==credentials::checkinDay()) {
        if(row.checkinResult==0||row.checkinResult==1) return L"今日已签到";
        if(row.checkinResult==-2) return L"设备今日已签到";
        if(row.checkinResult==-3) return L"到账待确认";
        if(row.checkinResult==-1) return row.autoCheckin?L"失败，稍后重试":L"签到失败";
    }
    if(row.autoCheckin) return Config::instance().checkinEnabled?L"等待签到":L"总开关已关闭";
    return L"";
}
}
void WindowController::createCredentialsControls(){
    makeControl(pageCredentials_,L"加载默认目录凭据",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_DEFAULT);
    makeControl(pageCredentials_,L"托管凭据（TXT 导入 / 网页登录）",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_WEB);
    makeControl(pageCredentials_,L"导入 TXT 账号",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_IMPORT);
    makeControl(pageCredentials_,L"网页登录",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_LOGIN);
    makeControl(pageCredentials_,L"刷新积分",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_REFRESH);
    makeControl(pageCredentials_,L"立即签到",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_CHECKIN_ALL);
    makeControl(pageCredentials_,L"上一页",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_PREV);
    makeControl(pageCredentials_,L"下一页",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_NEXT);
    for(int i=0;i<7;++i)makeControl(pageCredentials_,L"",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_SLOT0+i);
    for(int i=0;i<CRED_PAGE_SIZE;++i){
        auto name=makeControl(pageCredentials_,L"",WS_VISIBLE|ES_AUTOHSCROLL|ES_CENTER,IDC_CRED_NAME+i);SendMessageW(name,EM_SETLIMITTEXT,60,0);
        makeControl(pageCredentials_,L"启用",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_ENABLE+i);
        makeControl(pageCredentials_,L"多开",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_MULTI+i);
        makeControl(pageCredentials_,L"注入",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_INJECT+i);
        makeControl(pageCredentials_,L"删除",WS_VISIBLE|BS_OWNERDRAW|BS_NOTIFY,IDC_CRED_DELETE+i);
    }
    refreshCredentialsPage();
}
void WindowController::layoutCredentialsPage(){
    if(!pageCredentials_)return;int w=logicalWidth(pageCredentials_),h=logicalHeight(pageCredentials_);
    place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_DEFAULT),{52,88,280,32});
    place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_WEB),{52,126,310,32});
    place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_IMPORT),{52,174,142,36});
    place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_LOGIN),{206,174,112,36});
    place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_REFRESH),{330,174,112,36});
    place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_CHECKIN_ALL),{454,174,112,36});
    const int pageSize = credVisibleRows(h);
    const int pages = std::max(1, ((int)credentialRows_.size() + pageSize - 1) / pageSize);
    credentialPage_ = std::clamp(credentialPage_, 0, pages - 1);
    const bool isWeb = credentials::source() == "web";
    const CredentialTableLayout table(w);
    for(int i=0;i<CRED_PAGE_SIZE;++i){
        const int y=CredentialTableLayout::top+i*CredentialTableLayout::rowHeight;
        HWND name=GetDlgItem(pageCredentials_,IDC_CRED_NAME+i);
        HDC dc=GetDC(name);auto old=SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(name,WM_GETFONT,0,0)));
        TEXTMETRICW metrics{};GetTextMetricsW(dc,&metrics);SelectObject(dc,old);ReleaseDC(name,dc);
        const int nameHeight=MulDiv(metrics.tmHeight,96,dpi::forWindow(name));
        int rowIndex=credentialPage_*pageSize+i;
        bool exists=isWeb&&i<pageSize&&rowIndex<(int)credentialRows_.size();
        bool enterprise=exists&&credentialRows_[rowIndex].enterprise;
        place(pageCredentials_,name,{table.edge[0]+10,y+(enterprise?7:(CredentialTableLayout::contentHeight-nameHeight)/2),table.edge[1]-table.edge[0]-20,nameHeight});
        const int actionX=table.edge[5]+(table.edge[6]-table.edge[5]-236)/2;
        const int actionY=y+(CredentialTableLayout::contentHeight-32)/2;
        place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_ENABLE+i),{actionX,actionY,54,32});
        place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_MULTI+i),{actionX+60,actionY,54,32});
        place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_INJECT+i),{actionX+120,actionY,54,32});
        place(pageCredentials_,GetDlgItem(pageCredentials_,IDC_CRED_DELETE+i),{actionX+180,actionY,54,32});
        for(int base:{IDC_CRED_NAME,IDC_CRED_ENABLE,IDC_CRED_MULTI,IDC_CRED_INJECT,IDC_CRED_DELETE})
            ShowWindow(GetDlgItem(pageCredentials_,base+i),exists?SW_SHOW:SW_HIDE);
    }
    UsagePagerLayout pager{pageCredentials_,credentialPage_,pages,w,h,dpi::forWindow(pageCredentials_),!isWeb||credentialRows_.empty(),credentialPage_+1<pages};
    credentialPagerX_=layoutPager(pager,IDC_CRED_PREV,IDC_CRED_NEXT,IDC_CRED_SLOT0,credentialSlotPage_);
}
void WindowController::refreshCredentialsPage(){
    if(!pageCredentials_)return;auto list=credentials::rows();bool editing=false;for(int i=0;i<CRED_PAGE_SIZE;++i)if(GetFocus()==GetDlgItem(pageCredentials_,IDC_CRED_NAME+i))editing=true;
    const int pageSize = credVisibleRows(logicalHeight(pageCredentials_));
    if(!editing)credentialRows_=list;credentialPage_=std::clamp(credentialPage_,0,std::max(0,((int)credentialRows_.size()-1)/pageSize));
    std::string src=credentials::source();
    bool isDefault=(src=="default"), isWeb=(src=="web"), working=credentialWorking_||credentials::busy();
    setChecked(IDC_CRED_DEFAULT,isDefault);setChecked(IDC_CRED_WEB,isWeb);
    ShowWindow(GetDlgItem(pageCredentials_,IDC_CRED_IMPORT),SW_SHOW);
    ShowWindow(GetDlgItem(pageCredentials_,IDC_CRED_LOGIN),isWeb?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(pageCredentials_,IDC_CRED_REFRESH),isWeb?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(pageCredentials_,IDC_CRED_CHECKIN_ALL),isWeb?SW_SHOW:SW_HIDE);
    for(int id:{IDC_CRED_DEFAULT,IDC_CRED_WEB,IDC_CRED_IMPORT,IDC_CRED_LOGIN,IDC_CRED_REFRESH,IDC_CRED_CHECKIN_ALL})enableControl(GetDlgItem(pageCredentials_,id),!working);
    setControlText(GetDlgItem(pageCredentials_,IDC_CRED_IMPORT),credentialWorking_?L"导入中…":L"导入 TXT 账号");
    setControlText(GetDlgItem(pageCredentials_,IDC_CRED_LOGIN),credentials::busy()?L"等待登录…":L"网页登录");
    setControlText(GetDlgItem(pageCredentials_,IDC_CRED_REFRESH),credentialWorking_?L"处理中…":L"刷新积分");
    setControlText(GetDlgItem(pageCredentials_,IDC_CRED_CHECKIN_ALL),credentialWorking_?L"签到中…":L"立即签到");
    for(int i=0;i<CRED_PAGE_SIZE;++i){int idx=credentialPage_*pageSize+i;bool exists=isWeb&&i<pageSize&&idx<(int)credentialRows_.size();
        for(int base:{IDC_CRED_NAME,IDC_CRED_ENABLE,IDC_CRED_MULTI,IDC_CRED_INJECT,IDC_CRED_DELETE})ShowWindow(GetDlgItem(pageCredentials_,base+i),exists?SW_SHOW:SW_HIDE);
        if(!exists)continue;auto&r=credentialRows_[idx];auto name=GetDlgItem(pageCredentials_,IDC_CRED_NAME+i);if(GetFocus()!=name)setControlText(name,toWide(r.name).c_str());
        enableControl(name,!working);enableControl(GetDlgItem(pageCredentials_,IDC_CRED_ENABLE+i),!r.enabled&&!working);
        enableControl(GetDlgItem(pageCredentials_,IDC_CRED_MULTI+i),!working);
        enableControl(GetDlgItem(pageCredentials_,IDC_CRED_INJECT+i),!working);
        enableControl(GetDlgItem(pageCredentials_,IDC_CRED_DELETE+i),!working);
    }
    layoutCredentialsPage();
    InvalidateRect(pageCredentials_,nullptr,FALSE);
    for(int id:{IDC_CRED_DEFAULT,IDC_CRED_WEB})InvalidateRect(GetDlgItem(pageCredentials_,id),nullptr,FALSE);
}
void WindowController::paintCredentialsPage(Canvas& dc,int w,int h){
    std::string src=credentials::source();
    bool isWeb=(src=="web");
    paintPageHeader(dc,w,L"凭据管理");
    paintPanel(dc,32,72,w-64,154);
    auto notice = credentialMessage_.empty() ? credentials::message() : credentialMessage_;
    if (!notice.empty()) {
        int nx = !isWeb ? 210 : 580;
        dc.text(toWide(notice),{nx,174,std::max(100,w-nx-52),36},FSmall,C_MUTED);
    }
    if(!isWeb) {
        const wchar_t* tip = src.empty()
            ? L"当前未启用任何凭据来源。\n可开启左侧任一开关，或直接点击「导入 TXT 账号」。"
            : L"正在使用本机默认目录凭据。\n再次点击开关可关闭，或点击「导入 TXT 账号」切换为托管凭据。";
        dc.text(tip,{380,94,std::max(160,w-432),56},FSmall,C_MUTED,{TextAlign::Left,TextVertical::Center,true});
        return;
    }
    const int listH = std::max(280, h - 240 - 100);
    paintPanel(dc,32,240,w-64,listH);
    const CredentialTableLayout table(w);
    const wchar_t* headings[]={L"账号名称（可编辑）",L"获取时间",L"积分",L"状态",L"今日签到",L"操作"};
    for(int column=0;column<6;++column)dc.text(headings[column],table.cell(column,252,28),FLabel,C_MUTED,{TextAlign::Center});
    drawDivider(dc,48,284,w-48);
    const int pageSize = credVisibleRows(h);
    const long long todayDay = credentials::checkinDay();
    for(int i=0;i<pageSize;++i){int idx=credentialPage_*pageSize+i;if(idx>=(int)credentialRows_.size())break;auto&r=credentialRows_[idx];int y=CredentialTableLayout::top+i*CredentialTableLayout::rowHeight;
        if(i%2)dc.fill({48,y,w-96,CredentialTableLayout::contentHeight},C_ROW_STRIPE);
        if(i>0)drawDivider(dc,48,y-1,w-48);
        if(r.enterprise)dc.text(L"企业 · "+toWide(r.tenantName),table.cell(0,y+29,20),FSmall,C_MUTED,{TextAlign::Center});
        dc.text(dateText(r.acquired),table.cell(1,y,CredentialTableLayout::contentHeight),FBody,C_TEXT,{TextAlign::Center});
        wchar_t credit[40];swprintf(credit,40,L"%.1f",r.credits);auto amount=!r.creditError.empty()?L"刷新失败":r.credits<0?L"未查询":credit;
        dc.text(r.enterprise?L"—":amount,table.cell(2,y,CredentialTableLayout::contentHeight),FBody,C_TEXT,{TextAlign::Center});
        dc.text(r.enabled?L"已启用":L"未启用",table.cell(3,y,CredentialTableLayout::contentHeight),FBody,r.enabled?C_SUCCESS:C_MUTED,{TextAlign::Center});
        const wchar_t* chkText = L"未签到";
        COLORREF chkColor = C_MUTED;
        if (r.enterprise) {
            chkText = L"不适用";
        } else if (r.checkinDay == todayDay) {
            if (r.checkinResult == 0 || r.checkinResult == 1 || r.checkinResult == -2) {
                chkText = L"已签到";
                chkColor = C_SUCCESS;
            } else if (r.checkinResult == -3) {
                chkText = L"待确认";
                chkColor = C_AMBER;
            } else if (r.checkinResult == -1) {
                chkText = L"签到失败";
                chkColor = C_CORAL;
            }
        }
        dc.text(chkText, table.cell(4,y,CredentialTableLayout::contentHeight), FBody, chkColor, {TextAlign::Center});
    }
    if(credentialRows_.empty()){dc.text(L"暂无凭据，请点击「导入 TXT 账号」或「网页登录」添加。",{48,308,w-96,44},FBody,C_MUTED,{TextAlign::Center});return;}
    const int pages = std::max(1, ((int)credentialRows_.size() + pageSize - 1) / pageSize);
    wchar_t pageInfo[96]{};
    swprintf(pageInfo, 96, L"第 %d / %d 页 · 共 %d 个账号", credentialPage_ + 1, pages, (int)credentialRows_.size());
    dc.text(pageInfo, {credentialPagerX_ - 240, pagerY(h), 224, 34}, FBody, C_MUTED, {TextAlign::Right});
}
bool WindowController::credentialCommand(int id,int code,HWND control){
    const int pageSize = credVisibleRows(logicalHeight(pageCredentials_));
    if(id>=IDC_CRED_NAME&&id<IDC_CRED_NAME+CRED_PAGE_SIZE){if(code==EN_KILLFOCUS){int idx=credentialPage_*pageSize+id-IDC_CRED_NAME;if(idx<(int)credentialRows_.size()){wchar_t name[128]{};GetWindowTextW(control,name,128);std::string error;if(!credentials::rename(credentialRows_[idx].id,utf8(name),error))credentialMessage_=error;refreshCredentialsPage();}}return true;}
    if(code!=BN_CLICKED)return false;std::string error;bool handled=true;credentialMessage_.clear();
    if(id==IDC_CRED_DEFAULT||id==IDC_CRED_WEB){
        std::string target = id==IDC_CRED_DEFAULT ? "default" : "web";
        std::string next = (credentials::source() == target) ? "" : target;
        bool selected=credentials::setSource(next,error);credentialPage_=0;
        if(selected&&next=="default"){
            if(credentials::discover(error)){auto defaults=credentials::rows();auto enabled=std::find_if(defaults.begin(),defaults.end(),[](const auto& row){return row.enabled;});
                if(enabled==defaults.end()&&!defaults.empty())credentials::enable(defaults.front().id,error);
                auto active=AccountPool::instance().accounts();if(!active.empty())AccountPool::instance().refreshCreditsAsync(active.front());
            }
        }
    }
    else if(id==IDC_CRED_IMPORT){
        auto files=pickCredentialFiles(hwnd_);
        if(!files.empty() && !credentialWorking_.exchange(true)){
            credentialWorker_=std::jthread([this,files=std::move(files)]{
                credentials::ImportResult res;
                std::string err;
                bool ok=credentials::importFromTxtFiles(files,res,err);
                credentialMessage_=ok?res.summary:err;
                credentialImportError_=!ok;
                credentialWorking_=false;
                PostMessageW(hwnd_,WM_APP_CRED_IMPORT_DONE,ok?1:0,0);
            });
        }
    }
    else if(id==IDC_CRED_LOGIN){credentials::startLogin(error);}
    else if(id==IDC_CRED_REFRESH){if(!credentialWorking_.exchange(true))credentialWorker_=std::jthread([this]{credentials::refreshAll();credentialWorking_=false;PostMessageW(hwnd_,WM_APP_CRED_IMPORT_DONE,1,0);});}
    else if(id==IDC_CRED_CHECKIN_ALL){
        if(!credentialWorking_.exchange(true))
            credentialWorker_=std::jthread([this]{
                credentials::CheckinAllResult res;
                credentials::checkinAll(res);
                credentialMessage_=res.summary;
                credentialImportError_=false;
                credentialWorking_=false;
                PostMessageW(hwnd_,WM_APP_CRED_IMPORT_DONE,1,0);
            });
    }
    else if(id==IDC_CRED_PREV){credentialPage_=std::max(0,credentialPage_-1);}
    else if(id==IDC_CRED_NEXT){++credentialPage_;}
    else if(id>=IDC_CRED_SLOT0&&id<IDC_CRED_SLOT0+7){int page=credentialSlotPage_[id-IDC_CRED_SLOT0];if(page>0)credentialPage_=page-1;}
    else if(id>=IDC_CRED_ENABLE&&id<IDC_CRED_ENABLE+CRED_PAGE_SIZE){int idx=credentialPage_*pageSize+id-IDC_CRED_ENABLE;if(idx<(int)credentialRows_.size()&&!credentialRows_[idx].enabled){if(credentials::enable(credentialRows_[idx].id,error)){auto current=AccountPool::instance().accounts();if(!current.empty())AccountPool::instance().refreshCreditsAsync(current.front());}}}
    else if(id>=IDC_CRED_MULTI&&id<IDC_CRED_MULTI+CRED_PAGE_SIZE){
        int idx=credentialPage_*pageSize+id-IDC_CRED_MULTI;
        if(idx<(int)credentialRows_.size()){
            std::string cid=credentialRows_[idx].id;
            std::string cname=credentialRows_[idx].name;
            if(credentials::launchMultiOpen(cid,error)) credentialMessage_="已启动独立多开 Trae 实例："+cname;
        }
    }
    else if(id>=IDC_CRED_INJECT&&id<IDC_CRED_INJECT+CRED_PAGE_SIZE){
        int idx=credentialPage_*pageSize+id-IDC_CRED_INJECT;
        if(idx<(int)credentialRows_.size()){
            bool killRunning=false;
            if(credentials::isTraeClientRunning()){
                int r=MessageBoxW(hwnd_,L"检测到桌面版 Trae 正在运行。\n注入需要关闭当前 Trae 后覆盖登录凭据并重新启动，是否继续？",L"注入本机 Trae",MB_YESNO|MB_ICONQUESTION);
                if(r!=IDYES) return true;
                killRunning=true;
            }
            if(credentials::injectDesktopClient(credentialRows_[idx].id,killRunning,error))
                credentialMessage_="已注入本机桌面 Trae 并启动："+credentialRows_[idx].name;
        }
    }
    else if(id>=IDC_CRED_DELETE&&id<IDC_CRED_DELETE+CRED_PAGE_SIZE){
        int idx=credentialPage_*pageSize+id-IDC_CRED_DELETE;
        if(idx<(int)credentialRows_.size()){
            std::wstring prompt=L"确定要删除账号“"+toWide(credentialRows_[idx].name)+L"”的凭据吗？\n删除后需重新导入或登录。";
            if(MessageBoxW(hwnd_,prompt.c_str(),L"删除凭据",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES)
                credentials::remove(credentialRows_[idx].id,error);
        }
    }
    else handled=false;
    if(handled){if(!error.empty())credentialMessage_=error;refreshCredentialsPage();refreshStatusPage(hwnd_);if(!error.empty())MessageBoxW(hwnd_,toWide(error).c_str(),L"凭据管理",MB_OK|MB_ICONWARNING);}return handled;
}
}
