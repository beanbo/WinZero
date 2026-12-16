#pragma once
#include "winzero/blocks.h"
#include "winzero/controls.h"
#include <algorithm>
#include <bit>
#include <expected>
#include <limits>
#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#endif
#include <numeric>
#include <string_view>

namespace viewer {
constexpr size_t MaxLine=4u<<20;
constexpr size_t PageRows=256;
constexpr size_t MaxVisibleBytes=4096;

// Row identity is the original one-based line number within a document generation.
// Only the offsets and search hits scale with file size. All reads run on worker lanes.
struct Traffic {
    uint64_t bytes{},reads{};
    void Read(uint64_t n) { bytes+=n; ++reads; }
};
struct Index {
    Traffic io;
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

enum class Problem { Open, Read, Changed, Cancelled, Encoding, LineLimit, IndexLimit, Query, Page };
struct Failure {
    bool operator==(const Failure&) const = default;
    Problem code;
    uint64_t offset{};
    uint32_t system{};
    std::string Message() const {
        switch (code) {
        case Problem::Open: return "Cannot open file (Windows "+std::to_string(system)+")";
        case Problem::Read: return "Read failed at byte "+std::to_string(offset)+" (Windows "+std::to_string(system)+")";
        case Problem::Changed: return "File changed. Reopen to refresh.";
        case Problem::Cancelled: return "Cancelled";
        case Problem::Encoding: return "Invalid UTF-8 or binary data at block "+std::to_string(offset);
        case Problem::LineLimit: return "Line exceeds 4 MiB";
        case Problem::IndexLimit: return "Index exceeds 16 million lines";
        case Problem::Query: return "Invalid query";
        case Problem::Page: return "Invalid page";
        }
        return "Invalid document";
    }
};
using Result = std::expected<void,Failure>;
inline Result Failed(Problem reason,uint64_t offset=0,uint32_t system=0) {
    return std::unexpected(Failure{reason,offset,system});
}
inline Result ReadFailure(const wz::BlockRead& r,uint64_t base=0) {
    if (r.state==wz::ReadState::Changed) return Failed(Problem::Changed,base+r.bytes);
    if (r.state==wz::ReadState::Cancelled) return Failed(Problem::Cancelled,base+r.bytes);
    return Failed(Problem::Read,base+r.bytes,r.error);
}

// The candidate mask covers 16 complete start positions. Neither load crosses the block.
inline size_t FindLiteral(std::string_view text,std::string_view query,size_t pos) {
#if defined(_M_X64) || defined(__x86_64__)
    if (query.size()>1 && query.size()<=text.size()) {
        const auto first=_mm_set1_epi8(query.front()),last=_mm_set1_epi8(query.back());
        const size_t count=text.size()-query.size()+1;
        while (pos<count && count-pos>=16) {
            const char* p=text.data()+pos;
            auto a=_mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            auto b=_mm_loadu_si128(reinterpret_cast<const __m128i*>(p+query.size()-1));
            unsigned mask=_mm_movemask_epi8(_mm_and_si128(_mm_cmpeq_epi8(a,first),_mm_cmpeq_epi8(b,last)));
            for (;mask;mask&=mask-1) {
                size_t hit=pos+std::countr_zero(mask);
                if (text.substr(hit,query.size())==query) return hit;
            }
            pos+=16;
        }
    }
#endif
    return text.find(query,pos);
}

// Full lines borrow the read buffer. Only an unfinished line crosses a read boundary.
inline Result Build(Index& target,std::stop_token stop,size_t limit=SIZE_MAX,std::string_view query={},
                    double* firstMatch=nullptr) {
    if (target.file->Error()) return Failed(Problem::Open,0,target.file->Error());
    if (query.find_first_of("\r\n")!=query.npos) return Failed(Problem::Query);
    target.io={};
    target.offsets.assign(1,0);
    target.source.reset();
    target.offsets.reserve((size_t)std::min<uint64_t>({limit,1u<<21,target.file->Size()/40})+1);
    target.matches.clear();
    target.filtered=!query.empty();
    std::string carry;
    const size_t capacity=(size_t)std::max<uint64_t>(1,std::min<uint64_t>(
        target.file->Size(),limit==SIZE_MAX ? 2u<<20 : 64u<<10));
    auto storage=std::make_unique_for_overwrite<uint8_t[]>(capacity);
    std::span<uint8_t> block(storage.get(),capacity);
    bool enough=false;
    Result status;
    auto accept=[&](uint64_t base,std::string_view text) {
        if (!ValidUtf8(text)) {
            status=Failed(Problem::Encoding,base);
            return false;
        }
        size_t pos=0;
#if defined(_M_X64) || defined(__x86_64__)
        // Skip up to 64 bytes per scan, then visit only LF positions. Full indexing
        // does not need a string_view or a separate substring search for every row.
        if (query.empty() && limit==SIZE_MAX) {
            const auto nl=_mm_set1_epi8('\n');
            for (size_t i=0;i+64<=text.size();i+=64) {
                if ((i&16383)==0 && stop.stop_requested()) return false;
                const auto* p=reinterpret_cast<const __m128i*>(text.data()+i);
                auto mask=[&](size_t k) {
                    return uint64_t(_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128(p+k),nl)));
                };
                auto hits=mask(0)|(mask(1)<<16)|(mask(2)<<32)|(mask(3)<<48);
                while (hits) {
                    size_t end=i+std::countr_zero(hits)+1;
                    if (end-pos>MaxLine) { status=Failed(Problem::LineLimit,base+pos);return false; }
                    if (target.offsets.size()>(1u<<24)) { status=Failed(Problem::IndexLimit,base+pos);return false; }
                    target.offsets.push_back(base+end);
                    pos=end;
                    hits&=hits-1;
                }
            }
        }
#endif
        while (pos<text.size()) {
            if (stop.stop_requested()) return false;
            auto e=text.find('\n',pos);
            size_t end=e==text.npos ? text.size() : e+1;
            if (end-pos>MaxLine) { status=Failed(Problem::LineLimit,base+pos);return false; }
            if (!query.empty() && text.substr(pos,end-pos).contains(query)) {
                if (firstMatch && target.matches.empty()) *firstMatch=wz::MonotonicSec();
                target.matches.push_back(target.offsets.size());
            }
            if (target.offsets.size()>(1u<<24)) { status=Failed(Problem::IndexLimit,base+pos);return false; }
            target.offsets.push_back(base+end);
            if (target.offsets.size()-1==limit) { enough=true;return false; }
            pos=end;
        }
        return true;
    };
    auto read=target.file->Walk(0,block,[&](uint64_t at,std::span<const uint8_t> bytes) {
        target.io.Read(bytes.size());
        std::string_view text(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        const bool final=at+bytes.size()==target.file->Size();
        if (!carry.empty()) {
            const uint64_t base=at-carry.size();
            const auto nl=text.find('\n');
            const size_t used=nl==text.npos ? text.size() : nl+1;
            if (used>MaxLine-carry.size()) { status=Failed(Problem::LineLimit,base);return false; }
            carry.append(text.data(),used);
            if (nl==text.npos && !final) return true;
            if (!accept(base,carry)) return false;
            carry.clear();
            text.remove_prefix(used);
            at+=used;
        }
        const auto last=text.rfind('\n');
        size_t ready=final ? text.size() : last==text.npos ? 0 : last+1;
        if (!accept(at,text.substr(0,ready))) return false;
        if (text.size()-ready>MaxLine) { status=Failed(Problem::LineLimit,at+ready);return false; }
        carry.assign(text.substr(ready));
        return true;
    },stop);
    if (!status) return status;
    if (stop.stop_requested()) return Failed(Problem::Cancelled);
    if (read.state!=wz::ReadState::End && !enough) return ReadFailure(read);
    if (!target.file->Current()) return Failed(Problem::Changed);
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
inline Result Filter(Index& result,std::shared_ptr<const Index> source,std::string_view query,
                          std::stop_token stop,double& firstMatch) {
    if (query.empty() || !source || source->filtered || query.find_first_of("\r\n")!=query.npos)
        return Failed(Problem::Query);
    result.io={};
    result.file=source->file;
    result.source=source;
    result.filtered=true;
    result.matches.clear();
    auto& lines=source->offsets;
    std::unique_ptr<uint8_t[]> storage;
    size_t capacity=0;
    size_t begin=0;
    while (begin+1<lines.size()) {
        if (stop.stop_requested()) return Failed(Problem::Cancelled);
        const uint64_t base=lines[begin];
        auto limit=std::upper_bound(lines.begin()+begin+1,lines.end(),base+(2u<<20));
        size_t end=std::max(begin+1,(size_t)(limit-lines.begin())-1);
        const size_t bytes=(size_t)(lines[end]-base);
        if (bytes>capacity) {
            capacity=std::max<size_t>(bytes,std::min<uint64_t>(2u<<20,result.file->Size()));
            storage=std::make_unique_for_overwrite<uint8_t[]>(capacity);
        }
        std::span<uint8_t> buf(storage.get(),bytes);
        auto r=result.file->Read(base,buf,stop);
        result.io.Read(r.bytes);
        if (r.state!=wz::ReadState::Complete || r.bytes!=buf.size()) return ReadFailure(r,base);
        std::string_view text(reinterpret_cast<const char*>(buf.data()),buf.size());
        size_t row=begin,pos=0;
        while ((pos=FindLiteral(text,query,pos))!=text.npos) {
            if (stop.stop_requested()) return Failed(Problem::Cancelled);
            if (base+pos>=lines[row+1]) {
                row=(size_t)(std::upper_bound(lines.begin()+row+1,lines.begin()+end+1,base+pos)-lines.begin())-1;
            }
            if (result.matches.empty()) firstMatch=wz::MonotonicSec();
            result.matches.push_back(++row);
            pos=(size_t)(lines[row]-base);
        }
        begin=end;
    }
    return result.file->Current() ? Result{} : Failed(Problem::Changed);
}

// Coalesce adjacent lines into bounded windows. Sparse search results never pull in the gaps.
inline Result LoadPage(Page& page,std::shared_ptr<const Index> index,size_t first,bool reverse,
                            std::stop_token stop,size_t requested=PageRows) {
    auto n=index->Count();
    if (first>n || requested>PageRows) return Failed(Problem::Page);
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
        if (stop.stop_requested()) return Failed(Problem::Cancelled);
        size_t end=k+1;
        uint64_t start=index->Lines()[number(k)-1];
        while (end<count && number(end)==number(end-1)+1 && index->Lines()[number(end)]-start<=(1u<<20)) ++end;
        size_t len=(size_t)(index->Lines()[number(end-1)]-start);
        buf.resize(len);
        auto r=index->file->Read(start,buf,stop);
        if (r.state!=wz::ReadState::Complete || r.bytes!=len) return ReadFailure(r,start);
        std::string_view data(reinterpret_cast<const char*>(buf.data()),len);
        for (;k<end;++k) {
            auto id=number(k);
            next.content[reverse ? count-1-k : k]=DisplayText(data.substr(
                (size_t)(index->Lines()[id-1]-start),(size_t)(index->Lines()[id]-index->Lines()[id-1])));
        }
    }
    if (!index->file->Current()) return Failed(Problem::Changed);
    page=std::move(next);
    return {};
}
}  // namespace viewer
