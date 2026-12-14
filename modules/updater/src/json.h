#pragma once
#include "winzero/base.h"
#include <charconv>
#include <stdexcept>

namespace wz::detail {

// Release feeds are small and untrusted. Keep types, fail on duplicate keys, bound recursion and node count.
struct Json {
    char kind{};
    std::string key, value;
    std::vector<Json> children;

    const Json* Find(const std::string& field) const {
        for (auto& child : children) if (child.key == field) return &child;
        return nullptr;
    }
    const Json& Require(const std::string& field, char type) const {
        auto child = Find(field);
        if (!child || child->kind != type) throw std::invalid_argument("Invalid release field: "+field);
        return *child;
    }
};

class Reader {
    std::string_view text_;
    size_t remaining_ = 100000;
    static void Check(bool ok) {
        if (!ok) throw std::invalid_argument("Invalid release JSON");
    }
    char Peek() const { return text_.empty() ? 0 : text_.front(); }
    bool Eat(char ch) {
        if (Peek()!=ch) return false;
        text_.remove_prefix(1);
        return true;
    }
    void Spaces() { while (Eat(' ') || Eat('\n') || Eat('\r') || Eat('\t')) {} }
    wchar_t Hex() {
        Check(text_.size()>=4);
        unsigned value = 0;
        auto r = std::from_chars(text_.data(),text_.data()+4,value,16);
        Check(r.ptr==text_.data()+4);
        text_.remove_prefix(4);
        return (wchar_t)value;
    }
    std::string String() {
        Check(Eat('"'));
        std::string value;
        while (!Eat('"')) {
            Check((unsigned char)Peek() >= 32);
            if (!Eat('\\')) {
                value += Peek();
                text_.remove_prefix(1);
            } else if (Eat('u')) {
                std::wstring chars(1,Hex());
                if (chars[0]>=0xd800 && chars[0]<=0xdbff) {
                    Check(Eat('\\') && Eat('u'));
                    chars += Hex();
                }
                auto encoded = WideToUtf8(chars);
                Check(!encoded.empty());
                value += encoded;
            } else {
                auto i = std::string_view("\"\\/bfnrt").find(Peek());
                Check(i != text_.npos);
                text_.remove_prefix(1);
                value += "\"\\/\b\f\n\r\t"[i];
            }
        }
        return value;
    }
    void Digits() {
        Check(Peek()>='0' && Peek()<='9');
        while (Peek()>='0' && Peek()<='9') text_.remove_prefix(1);
    }
    Json Value(int depth) {
        Check(depth<48 && remaining_-- > 0);
        Spaces();
        Json out;
        out.kind = Peek();
        if (Eat('{') || Eat('[')) {
            const bool object = out.kind=='{';
            const char close = object ? '}' : ']';
            Spaces();
            if (Eat(close)) return out;
            do {
                Spaces();
                std::string key;
                if (object) {
                    key = String();
                    Check(!out.Find(key));
                    Spaces();
                    Check(Eat(':'));
                }
                auto child = Value(depth+1);
                child.key = std::move(key);
                out.children.push_back(std::move(child));
                Spaces();
            } while (Eat(','));
            Check(Eat(close));
        } else if (Peek()=='"') out.value = String();
        else if (text_.starts_with("true") || text_.starts_with("null")) text_.remove_prefix(4);
        else if (text_.starts_with("false")) text_.remove_prefix(5);
        else {
            Eat('-');
            if (!Eat('0')) Digits();
            if (Eat('.')) Digits();
            if (Eat('e') || Eat('E')) {
                if (!Eat('+')) Eat('-');
                Digits();
            }
        }
        return out;
    }
public:
    explicit Reader(const std::string& input) : text_(input) {
        Check(input.size() <= 4u*1024*1024 && !Utf8ToWide(input).empty());
    }
    Json Read() {
        auto value = Value(0);
        Spaces();
        Check(text_.empty());
        return value;
    }
};
}  // namespace wz::detail
