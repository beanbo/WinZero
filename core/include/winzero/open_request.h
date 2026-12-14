#pragma once
#include "winzero/platform.h"
#include <algorithm>
#include <deque>
#include <optional>

namespace wz {
// One history per UI thread and process generation. Retries are retained for 64
// distinct IDs. A duplicate with another path is rejected, never redirected.
struct OpenRequest {
    std::string id;
    std::string path;
    static constexpr ULONG_PTR query=0x575A0102;
    static bool ValidId(std::string_view id) {
        return id.size()==32 && id.find_first_not_of("0123456789abcdef")==id.npos;
    }
    static std::optional<OpenRequest> Parse(const std::vector<std::string>& args) {
        if (args.size()!=3 || args[0]!="--open" || !ValidId(args[1]) || args[2].empty() ||
            args[2].size()>16384 || args[2].find('\0')!=std::string::npos) return {};
        return OpenRequest{args[1],args[2]};
    }
};

enum class OpenStatus : unsigned { Unknown, Queued, Shown, Failed, Cancelled, Conflict, Busy, Timeout };
struct OpenTicket { OpenStatus status; bool accepted; };
class OpenHistory {
    struct Entry { OpenRequest request; OpenStatus status; };
    std::deque<Entry> history_;
public:
    OpenTicket Accept(OpenRequest request) {
        if (!OpenRequest::ValidId(request.id) || request.path.empty() || request.path.size()>16384)
            return {OpenStatus::Conflict,false};
        for (auto& e:history_) if (e.request.id==request.id)
            return {e.request.path==request.path ? e.status : OpenStatus::Conflict,false};
        if (history_.size()==64) {
            if (history_.front().status==OpenStatus::Queued) return {OpenStatus::Busy,false};
            history_.pop_front();
        }
        history_.push_back({std::move(request),OpenStatus::Queued});
        return {OpenStatus::Queued,true};
    }
    void Resolve(std::string_view id,OpenStatus outcome) {
        if (outcome!=OpenStatus::Shown && outcome!=OpenStatus::Failed && outcome!=OpenStatus::Cancelled) return;
        for (auto& e:history_) if (e.request.id==id && e.status==OpenStatus::Queued) e.status=outcome;
    }
    OpenStatus Status(std::string_view id) const {
        for (const auto& e:history_) if (e.request.id==id) return e.status;
        return OpenStatus::Unknown;
    }
    bool Query(const COPYDATASTRUCT* data,LRESULT& result) const {
        if (!data || data->dwData!=OpenRequest::query) return false;
        result=0;
        if (data->cbData==32 && data->lpData) {
            std::string_view id(static_cast<const char*>(data->lpData),32);
            if (OpenRequest::ValidId(id)) result=static_cast<LRESULT>(Status(id));
        }
        return true;
    }
    // Sender process only. No UI handler waits for file I/O or for another UI callback.
    static OpenStatus Wait(HWND window,const std::string& id,DWORD timeout=10000) {
        if (!window || !OpenRequest::ValidId(id)) return OpenStatus::Unknown;
        COPYDATASTRUCT data{OpenRequest::query,32,const_cast<char*>(id.data())};
        auto start=GetTickCount64();
        while (GetTickCount64()-start<timeout) {
            DWORD_PTR result=0;
            if (!SendMessageTimeoutW(window,WM_COPYDATA,0,(LPARAM)&data,
                    SMTO_ABORTIFHUNG|SMTO_BLOCK,std::min<DWORD>(250,timeout),&result))
                return IsWindow(window) ? OpenStatus::Timeout : OpenStatus::Cancelled;
            if (result>static_cast<DWORD_PTR>(OpenStatus::Timeout)) return OpenStatus::Unknown;
            if (result!=static_cast<DWORD_PTR>(OpenStatus::Queued)) return static_cast<OpenStatus>(result);
            Sleep(10);
        }
        return OpenStatus::Timeout;
    }
};
}  // namespace wz
