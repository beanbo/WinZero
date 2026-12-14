#pragma once
#include "winzero/blocks.h"
#include "winzero/controls.h"
#include <algorithm>
#include <limits>
#include <numeric>
#include <string_view>

namespace viewer {
constexpr size_t MaxLine=4u<<20;
constexpr size_t PageRows=256;
constexpr size_t MaxVisibleBytes=4096;

// Row identity is the original one-based line number within a document generation.
// Only the offsets and search hits scale with file size. All reads run on worker lanes.
struct Index {
    std::shared_ptr<wz::BlockReader> file;
    std::vector<uint64_t> offsets{0};
    std::vector<uint64_t> matches;
    bool filtered=false;
    std::shared_ptr<const Index> source;
    const auto& Lines() const { return source ? source->offsets : offsets; }
    size_t Bytes() const { return (Lines().capacity()+matches.capacity())*sizeof(uint64_t); }
    size_t Count() const { return filtered ? matches.size() : offsets.size()-1; }
    uint64_t Id(size_t row,bool reverse) const {
        auto n=reverse ? Count()-1-row : row;
        return filtered ? matches[n] : n+1;
    }
    std::optional<size_t> Find(uint64_t id,bool reverse) const {
        if (!id || id>=Lines().size()) return {};
        size_t pos=(size_t)(id-1);
        if (filtered) {
            auto it=std::lower_bound(matches.begin(),matches.end(),id);
            if (it==matches.end() || *it!=id) return {};
            pos=(size_t)(it-matches.begin());
        }
        return reverse ? Count()-1-pos : pos;
    }
};

inline bool ValidUtf8(std::string_view s) {
    return s.empty() || (s.size()<=INT_MAX && s.find('\0')==s.npos &&
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),(int)s.size(),nullptr,0)>0);
}
inline std::string DisplayText(std::string_view text) {
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    if (text.ends_with('\n')) text.remove_suffix(1);
    if (text.ends_with('\r')) text.remove_suffix(1);
    if (text.size()>MaxVisibleBytes) {
        size_t end=MaxVisibleBytes;
        while (end && (text[end]&0xc0)==0x80) --end;
        return std::string(text.substr(0,end))+"…";
    }
    return std::string(text);
}

struct Page final : wz::RowSource {
    std::shared_ptr<const Index> index;
    bool reverse=false;
    size_t begin=0;
    std::vector<std::string> content;
    size_t Count() const override { return index ? index->Count() : 0; }
    std::optional<size_t> Find(uint64_t id) const override { return index ? index->Find(id,reverse) : std::nullopt; }
    bool Covers(size_t pos,size_t rows) const {
        return pos>=begin && pos<=Count() && std::min(rows,Count()-pos)+pos<=begin+content.size();
    }
    wz::Row Read(size_t pos,std::stop_token cancel) override {
        if (cancel.stop_requested() || pos>=Count() || !Covers(pos,1)) return {0,0,{}};
        return {index->Id(pos,reverse),28,content[pos-begin]};
    }
};

inline std::string ReadFailure(const wz::BlockRead& r) {
    if (r.state==wz::ReadState::Changed) return "File changed. Reopen to refresh.";
    if (r.state==wz::ReadState::Cancelled) return "Cancelled";
    return "Read failed (Windows "+std::to_string(r.error)+")";
}

// Keep the incomplete UTF-8 suffix and CRLF together by carrying the unfinished line.
inline std::string Build(Index& target,std::stop_token stop,size_t limit=SIZE_MAX,std::string_view query={},
                         double* firstMatch=nullptr) {
    if (target.file->Error()) return "Cannot open file (Windows "+std::to_string(target.file->Error())+")";
    target.offsets.assign(1,0);
    target.source.reset();
    target.offsets.reserve((size_t)std::min<uint64_t>({limit,1u<<21,target.file->Size()/40})+1);
    target.matches.clear();
    target.filtered=!query.empty();
    std::string carry;
    std::vector<uint8_t> block((size_t)std::max<uint64_t>(1,std::min<uint64_t>(
        target.file->Size(),limit==SIZE_MAX ? 1u<<20 : 64u<<10)));
    bool enough=false;
    std::string error;
    auto read=target.file->Walk(0,block,[&](uint64_t at,std::span<const uint8_t> bytes) {
        uint64_t base=at-carry.size();
        carry.append(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        auto last=carry.rfind('\n');
        size_t ready=at+bytes.size()==target.file->Size() ? carry.size() :
                     last==std::string::npos ? 0 : last+1;
        if (!ValidUtf8(std::string_view(carry).substr(0,ready))) {
            error="Invalid UTF-8 or binary data at block "+std::to_string(base);
            return false;
        }
        size_t pos=0;
        while (pos<ready) {
            if (stop.stop_requested()) return false;
            auto e=carry.find('\n',pos);
            size_t end=e==std::string::npos ? ready : e+1;
            if (end-pos>MaxLine) { error="Line exceeds 4 MiB"; return false; }
            if (!query.empty() && std::string_view(carry).substr(pos,end-pos).find(query)!=query.npos) {
                if (firstMatch && target.matches.empty()) *firstMatch=wz::MonotonicSec();
                target.matches.push_back(target.offsets.size());
            }
            if (target.offsets.size()>(1u<<24)) {error="Index exceeds 16 million lines";return false;}
            target.offsets.push_back(base+end);
            if (target.offsets.size()-1==limit) { enough=true;return false; }
            pos=end;
        }
        carry.erase(0,ready);
        if (carry.size()>MaxLine) { error="Line exceeds 4 MiB";return false; }
        return true;
    },stop);
    if (!error.empty()) return error;
    if (stop.stop_requested()) return "Cancelled";
    if (read.state!=wz::ReadState::End && !enough) return ReadFailure(read);
    if (!target.file->Current()) return "File changed. Reopen to refresh.";
    if (target.filtered) {
        // A search may supersede initial indexing. Publish the offsets independently
        // of its filtered view so clearing or changing the query can reuse them.
        auto full=std::make_shared<Index>();
        full->file=target.file;
        full->offsets.swap(target.offsets);
        target.source=std::move(full);
    }
    return {};
}

// Reuse the complete stable index for filtering. Each read ends at a line boundary
// so a match can never span rows or disappear at a block boundary.
inline std::string Filter(Index& result,std::shared_ptr<const Index> source,std::string_view query,
                          std::stop_token stop,double& firstMatch) {
    if (query.empty() || !source || source->filtered || query.find_first_of("\r\n")!=query.npos)
        return "Invalid query";
    result.file=source->file;
    result.source=source;
    result.filtered=true;
    result.matches.clear();
    auto& lines=source->offsets;
    std::vector<uint8_t> buf;
    size_t begin=0;
    while (begin+1<lines.size()) {
        if (stop.stop_requested()) return "Cancelled";
        const uint64_t base=lines[begin];
        auto limit=std::upper_bound(lines.begin()+begin+1,lines.end(),base+(1u<<20));
        size_t end=std::max(begin+1,(size_t)(limit-lines.begin())-1);
        buf.resize((size_t)(lines[end]-base));
        auto r=result.file->Read(base,buf,stop);
        if (r.state!=wz::ReadState::Complete || r.bytes!=buf.size()) return ReadFailure(r);
        std::string_view text(reinterpret_cast<const char*>(buf.data()),buf.size());
        size_t row=begin,pos=0;
        while ((pos=text.find(query,pos))!=text.npos) {
            if (stop.stop_requested()) return "Cancelled";
            if (base+pos>=lines[row+1]) {
                row=(size_t)(std::upper_bound(lines.begin()+row+1,lines.begin()+end+1,base+pos)-lines.begin())-1;
            }
            if (result.matches.empty()) firstMatch=wz::MonotonicSec();
            result.matches.push_back(++row);
            pos=(size_t)(lines[row]-base);
        }
        begin=end;
    }
    return result.file->Current() ? "" : "File changed. Reopen to refresh.";
}

// Coalesce adjacent lines into bounded windows. Sparse search results never pull in the gaps.
inline std::string LoadPage(Page& page,std::shared_ptr<const Index> index,size_t first,bool reverse,
                            std::stop_token stop,size_t requested=PageRows) {
    auto n=index->Count();
    if (first>n || requested>PageRows) return "Invalid page";
    auto count=std::min(n-first,requested);
    Page next;
    next.index=index;
    next.begin=first;
    next.reverse=reverse;
    next.content.resize(count);
    std::vector<uint8_t> buf;
    size_t k=0;
    auto number=[&](size_t i) {return index->Id(first+(reverse ? count-1-i : i),reverse);};
    while (k<count) {
        if (stop.stop_requested()) return "Cancelled";
        size_t end=k+1;
        uint64_t start=index->Lines()[number(k)-1];
        while (end<count && number(end)==number(end-1)+1 && index->Lines()[number(end)]-start<=(1u<<20)) ++end;
        size_t len=(size_t)(index->Lines()[number(end-1)]-start);
        buf.resize(len);
        auto r=index->file->Read(start,buf,stop);
        if (r.state!=wz::ReadState::Complete || r.bytes!=len) return ReadFailure(r);
        std::string_view data(reinterpret_cast<const char*>(buf.data()),len);
        for (;k<end;++k) {
            auto id=number(k);
            next.content[reverse ? count-1-k : k]=DisplayText(data.substr(
                (size_t)(index->Lines()[id-1]-start),(size_t)(index->Lines()[id]-index->Lines()[id-1])));
        }
    }
    if (!index->file->Current()) return "File changed. Reopen to refresh.";
    page=std::move(next);
    return {};
}
}  // namespace viewer
