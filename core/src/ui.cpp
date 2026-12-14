#include "winzero/ui.h"
#include <commctrl.h>

#include <algorithm>
#include <cmath>

namespace wz {

Theme Theme::Dark() {
    Theme t;
    t.is_dark = true;
    t.bg = 0x0b0e14;
    t.surface = 0x121722;
    t.surface2 = 0x192030;
    t.surface_hover = 0x222c42;
    t.border = 0x263147;
    t.text = 0xe8eef8;
    t.text2 = 0x94a3b8;
    t.muted = 0x64748b;
    t.accent = 0x38bdf8;
    t.accent_bg = 0x102536;
    t.accent_text = 0x0b0e14;
    t.success = 0x10b981;
    t.success_bg = 0x0f2c22;
    t.warning = 0xf59e0b;
    t.warning_bg = 0x2a2112;
    t.danger = 0xef4444;
    t.danger_bg = 0x2b1318;
    return t;
}

Theme Theme::Light() {
    Theme t;
    t.is_dark = false;
    t.bg = 0xf4f6fa;
    t.surface = 0xffffff;
    t.surface2 = 0xeef2f7;
    t.surface_hover = 0xe2e8f0;
    t.border = 0xcbd5e1;
    t.text = 0x0f172a;
    t.text2 = 0x475569;
    t.muted = 0x64748b;
    t.accent = 0x0284c7;
    t.accent_bg = 0xe0f2fe;
    t.accent_text = 0xffffff;
    t.success = 0x059669;
    t.success_bg = 0xd1fae5;
    t.warning = 0xd97706;
    t.warning_bg = 0xfef3c7;
    t.danger = 0xdc2626;
    t.danger_bg = 0xfee2e2;
    return t;
}

Theme Theme::HighContrast() {
    auto color=[](int slot) {
        auto value=GetSysColor(slot);
        return (GetRValue(value)<<16)|(GetGValue(value)<<8)|GetBValue(value);
    };
    Theme p;
    p.bg=p.surface=p.surface2=p.surface_hover=p.accent_bg=p.success_bg=p.danger_bg=color(COLOR_WINDOW);
    p.text=p.text2=p.muted=p.border=p.success=p.danger=p.warning=color(COLOR_WINDOWTEXT);
    p.accent=color(COLOR_HIGHLIGHT);
    p.accent_text=color(COLOR_HIGHLIGHTTEXT);
    p.is_dark=GetGValue(GetSysColor(COLOR_WINDOW))<128;
    return p;
}

void UiContext::BeginFrame(float widthDip, float heightDip) {
    hits_.clear();
    width_dip_ = widthDip;
    height_dip_ = heightDip;
}

void UiContext::BeginPartialFrame(const std::vector<RECT>& dirty,int movedPx,float scale) {
    if (!(scale>0)) { hits_.clear(); return; }
    for (auto& h : hits_) {
        h.t+=movedPx/scale;
        h.b+=movedPx/scale;
    }
    std::erase_if(hits_,[&](const HitRegion& h) {
        if (h.b<=0 || h.t>=height_dip_) return true;
        return std::any_of(dirty.begin(),dirty.end(),[&](const RECT& r) {
            return h.b*scale>r.top && h.t*scale<r.bottom && h.r*scale>r.left && h.l*scale<r.right;
        });
    });
}

void UiContext::AddHit(float l, float t, float r, float b, const std::string& id,
                       std::function<void()> onClick, const std::string& tooltip) {
    if (onClick) AddWidget(l,t,r,b,id,std::move(onClick),tooltip,id,BS_PUSHBUTTON,false);
}

void UiContext::AddWidget(float l,float t,float r,float b,const std::string& id,
                          std::function<void()> onClick,const std::string& tooltip,
                          const std::string& label,DWORD role,bool checked) {
    Canvas::ClipHit(l,t,r,b);
    l = std::max(l,0.f); r = std::min(r,width_dip_);
    t = std::max(t,0.f); b = std::min(b,height_dip_);
    if (r<=l || b<=t || id.empty()) return;
    hits_.push_back({l, t, r, b, id, tooltip, std::move(onClick),label,role,checked});
}

bool UiContext::HandleMouseMove(float xDip, float yDip) {
    mouse_x_ = xDip;
    mouse_y_ = yDip;
    std::string nextId;
    std::string nextTip;
    for (int i = (int)hits_.size() - 1; i >= 0; i--) {
        const auto& h = hits_[i];
        if (xDip >= h.l && xDip < h.r && yDip >= h.t && yDip < h.b) {
            if (!h.on_click) break;
            nextId = h.id;
            nextTip = h.tooltip;
            break;
        }
    }
    if (nextId != hovered_id_ || nextTip != hovered_tooltip_) {
        hovered_id_ = std::move(nextId);
        hovered_tooltip_ = std::move(nextTip);
        return true;
    }
    return false;
}

bool UiContext::HandleMouseLeave() {
    mouse_x_ = -1000.0f;
    mouse_y_ = -1000.0f;
    if (!hovered_id_.empty() || !hovered_tooltip_.empty()) {
        hovered_id_.clear();
        hovered_tooltip_.clear();
        return true;
    }
    return false;
}

bool UiContext::PointerDown(float x,float y) {
    HandleMouseMove(x,y);
    pressed_ = focus_ = hovered_id_;
    return !pressed_.empty();
}

bool UiContext::PointerUp(float x,float y) {
    HandleMouseMove(x,y);
    bool activate = !pressed_.empty() && pressed_==hovered_id_;
    CancelPress();
    return activate && HandleClick(x,y);
}

bool UiContext::HandleKey(UINT key,bool reverse) {
    if (key==VK_ESCAPE) { CancelPress(); focus_.clear(); return true; }
    if (hits_.empty()) return false;
    size_t i = 0;
    while (i<hits_.size() && hits_[i].id!=focus_) ++i;
    if (key==VK_TAB) {
        size_t n = hits_.size();
        for (size_t step=0; step<n; ++step) {
            i = reverse ? (i+n-1)%n : (i==n ? 0 : (i+1)%n);
            if (hits_[i].on_click) { focus_=hits_[i].id; return true; }
        }
        focus_.clear();
        return false;
    }
    if ((key!=VK_SPACE && key!=VK_RETURN) || i==hits_.size()) return false;
    if (!hits_[i].on_click) return false;
    auto invoke = hits_[i].on_click;
    invoke();
    return true;
}

void UiContext::DrawFocus(Canvas& c) const {
    for (auto& h : hits_) if (h.id==focus_) {
        if (h.id==pressed_) c.FillRect(h.l,h.t,h.r,h.b,theme_.text,0.12f);
        c.StrokeRoundRect(h.l,h.t,h.r,h.b,5,2,theme_.accent);
    }
}

bool UiContext::HandleClick(float xDip, float yDip) {
    for (int i = (int)hits_.size() - 1; i >= 0; i--) {
        const auto& h = hits_[i];
        if (xDip >= h.l && xDip < h.r && yDip >= h.t && yDip < h.b) {
            auto invoke = h.on_click;
            if (!invoke) return false;
            invoke();
            return true;
        }
    }
    return false;
}

void UiContext::Card(Canvas& c, float x, float y, float w, float h, float radius) const {
    c.FillRoundRect(x, y, x + w, y + h, radius, theme_.surface);
    c.StrokeRoundRect(x, y, x + w, y + h, radius, 1.0f, theme_.border);
}

void UiContext::Button(Canvas& c, const std::string& id, const std::string& label,
                       float x, float y, float w, float h, std::function<void()> onClick,
                       ButtonStyle style, const std::string& tooltip) {
    bool hov = IsHovered(id);
    uint32_t bg = theme_.surface2;
    uint32_t bd = theme_.border;
    uint32_t fg = theme_.text;

    switch (style) {
        case ButtonStyle::Primary:
            bg = theme_.accent;
            bd = theme_.accent;
            fg = theme_.accent_text;
            break;
        case ButtonStyle::Success:
            bg = hov ? theme_.success : theme_.success_bg;
            bd = theme_.success;
            fg = hov ? (theme_.is_dark ? 0x0b0e14 : 0xffffff) : theme_.success;
            break;
        case ButtonStyle::Danger:
            bg = hov ? theme_.danger : theme_.danger_bg;
            bd = theme_.danger;
            fg = hov ? 0xffffff : theme_.danger;
            break;
        case ButtonStyle::Ghost:
            bg = hov ? theme_.surface_hover : theme_.bg;
            bd = hov ? theme_.border : theme_.bg;
            fg = theme_.text2;
            break;
        case ButtonStyle::Secondary:
        default:
            bg = hov ? theme_.surface_hover : theme_.surface2;
            bd = hov ? theme_.accent : theme_.border;
            fg = theme_.text;
            break;
    }

    c.FillRoundRect(x, y, x + w, y + h, 7.0f, bg, (style == ButtonStyle::Primary && hov) ? 0.88f : 1.0f);
    if (style != ButtonStyle::Primary && style != ButtonStyle::Ghost) {
        c.StrokeRoundRect(x, y, x + w, y + h, 7.0f, 1.0f, bd);
    } else if (style == ButtonStyle::Ghost && hov) {
        c.StrokeRoundRect(x, y, x + w, y + h, 7.0f, 1.0f, bd);
    }

    float fontSize = h >= 34.0f ? 13.0f : 12.0f;
    float ty = y + (h - fontSize * 1.35f) * 0.5f;
    c.DrawTextUtf8(label, x + 8.0f, ty, w - 16.0f, h, fontSize, fg, style == ButtonStyle::Primary, Canvas::Align::Center);
    AddWidget(x,y,x+w,y+h,id,std::move(onClick),tooltip,label,BS_PUSHBUTTON,false);
}

void UiContext::TabButton(Canvas& c, const std::string& id, const std::string& label,
                          float x, float y, float w, float h, bool active, std::function<void()> onClick) {
    bool hov = IsHovered(id);
    if (active) {
        c.FillRoundRect(x, y, x + w, y + h, 8.0f, theme_.accent_bg);
        c.StrokeRoundRect(x, y, x + w, y + h, 8.0f, 1.0f, theme_.accent, 0.5f);
        c.FillRoundRect(x + 2.0f, y + 7.0f, x + 5.0f, y + h - 7.0f, 1.5f, theme_.accent);
    } else if (hov) {
        c.FillRoundRect(x, y, x + w, y + h, 8.0f, theme_.surface_hover);
    }
    uint32_t fg = active ? theme_.accent : (hov ? theme_.text : theme_.text2);
    float ty = y + (h - 17.5f) * 0.5f;
    c.DrawTextUtf8(label, x + 14.0f, ty, w - 20.0f, h, 13.0f, fg, active);
    AddWidget(x,y,x+w,y+h,id,std::move(onClick),{},label,BS_RADIOBUTTON,active);
}

void UiContext::Toggle(Canvas& c, const std::string& id, const std::string& label,
                       float x, float y, float w, bool value, std::function<void()> onToggle) {
    bool hov = IsHovered(id);
    float h = 28.0f;
    if (hov) {
        c.FillRoundRect(x - 6.0f, y - 2.0f, x + w + 6.0f, y + h + 2.0f, 6.0f, theme_.surface_hover, 0.5f);
    }
    c.DrawTextUtf8(label, x, y + 5.0f, w - 52.0f, 20.0f, 13.0f, theme_.text);

    float sw = 40.0f, sh = 22.0f;
    float sx = x + w - sw;
    float sy = y + (h - sh) * 0.5f;
    c.FillRoundRect(sx, sy, sx + sw, sy + sh, sh * 0.5f, value ? theme_.success : theme_.border);
    float knobX = value ? (sx + sw - 11.0f) : (sx + 11.0f);
    c.FillCircle(knobX, sy + sh * 0.5f, 8.0f, 0xffffff);

    AddWidget(x,y,x+w,y+h,id,std::move(onToggle),{},label,BS_CHECKBOX,value);
}

float UiContext::Pill(Canvas& c, const std::string& text, float x, float y,
                      uint32_t bgRgb, uint32_t fgRgb, uint32_t borderRgb) const {
    float tw = c.MeasureTextWidthUtf8(text, 11.5f, true);
    float pw = std::max(36.0f, tw + 18.0f);
    float ph = 22.0f;
    c.FillRoundRect(x, y, x + pw, y + ph, 11.0f, bgRgb);
    if (borderRgb != 0) {
        c.StrokeRoundRect(x, y, x + pw, y + ph, 11.0f, 1.0f, borderRgb, 0.7f);
    }
    c.DrawTextUtf8(text, x + 9.0f, y + 3.5f, pw - 18.0f, ph, 11.5f, fgRgb, true, Canvas::Align::Center);
    return pw;
}

void UiContext::ProgressBar(Canvas& c, float x, float y, float w, float h, float fraction, uint32_t fillRgb) const {
    fraction = std::clamp(fraction, 0.0f, 1.0f);
    float rad = h * 0.5f;
    c.FillRoundRect(x, y, x + w, y + h, rad, theme_.surface2);
    if (fraction > 0.005f) {
        c.FillRoundRect(x, y, x + std::max(h, w * fraction), y + h, rad, fillRgb);
    }
}

void UiContext::DrawToast(Canvas& c, const std::string& msg) const {
    if (msg.empty()) return;
    float tw = std::min(width_dip_ - 40.0f, std::max(180.0f, c.MeasureTextWidthUtf8(msg, 12.5f, false) + 32.0f));
    float th = 34.0f;
    float tx = (width_dip_ - tw) * 0.5f;
    float ty = height_dip_ - th - 16.0f;
    c.FillRoundRect(tx, ty, tx + tw, ty + th, 8.0f, theme_.surface2);
    c.StrokeRoundRect(tx, ty, tx + tw, ty + th, 8.0f, 1.0f, theme_.accent);
    c.DrawTextUtf8(msg, tx + 12.0f, ty + 8.5f, tw - 24.0f, 20.0f, 12.5f, theme_.text, false, Canvas::Align::Center);
}

void UiContext::DrawTooltip(Canvas& c) const {
    if (hovered_tooltip_.empty() || mouse_x_ < 0.0f) return;
    float maxW = std::min(300.0f, width_dip_ - 24.0f);
    float tw = std::min(maxW, c.MeasureTextWidthUtf8(hovered_tooltip_, 11.5f, false) + 18.0f);
    float th = c.MeasureTextHeightUtf8(hovered_tooltip_, tw - 16.0f, 11.5f, false) + 12.0f;
    float tx = std::clamp(mouse_x_ + 12.0f, 8.0f, std::max(8.0f, width_dip_ - tw - 8.0f));
    float ty = mouse_y_ + 18.0f;
    if (ty + th > height_dip_ - 8.0f) ty = std::max(8.0f, mouse_y_ - th - 8.0f);
    c.FillRoundRect(tx, ty, tx + tw, ty + th, 6.0f, theme_.surface2);
    c.StrokeRoundRect(tx, ty, tx + tw, ty + th, 6.0f, 1.0f, theme_.border);
    c.DrawTextUtf8(hovered_tooltip_, tx + 8.0f, ty + 6.0f, tw - 16.0f, th - 8.0f, 11.5f, theme_.text, false, Canvas::Align::Left, true);
}

// ==============================================================================
// NativeEditHost
// ==============================================================================

NativeEditHost::~NativeEditHost() {
    Destroy();
}

void NativeEditHost::Init(HWND parent, HINSTANCE hInst, float dpiScale, const Theme& theme) {
    parent_ = parent;
    hInst_ = hInst;
    UpdateDpiAndTheme(dpiScale, theme);
}

void NativeEditHost::UpdateDpiAndTheme(float dpiScale, const Theme& theme) {
    scale_ = std::max(0.5f, dpiScale);
    theme_ = theme;

    if (font_) DeleteObject(font_);
    int pxH = -(int)std::lround(13.0f * scale_);
    font_ = CreateFontW(pxH, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    if (bgBrush_) DeleteObject(bgBrush_);
    uint32_t bg = theme_.surface2;
    bgBrush_ = CreateSolidBrush(RGB((bg >> 16) & 0xff, (bg >> 8) & 0xff, bg & 0xff));

    for (HWND ed : edits_) {
        if (ed && IsWindow(ed)) {
            SendMessageW(ed, WM_SETFONT, (WPARAM)font_, TRUE);
            InvalidateRect(ed, nullptr, TRUE);
        }
    }
}

HWND NativeEditHost::CreateEdit(int controlId, bool password, bool readOnly, bool multiline, const std::wstring& placeholder) {
    if (!parent_) return nullptr;
    DWORD style = WS_CHILD | WS_TABSTOP | (multiline ? ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN : ES_AUTOHSCROLL);
    if (password) style |= ES_PASSWORD;
    if (readOnly) style |= ES_READONLY;
    HWND ed = CreateWindowExW(0, L"EDIT", L"", style, 0, 0, 100, 24,
                              parent_, (HMENU)(INT_PTR)controlId, hInst_, nullptr);
    if (ed) {
        if (font_) SendMessageW(ed, WM_SETFONT, (WPARAM)font_, FALSE);
        if (!placeholder.empty()) SendMessageW(ed,EM_SETCUEBANNER,TRUE,(LPARAM)placeholder.c_str());
        edits_.push_back(ed);
    }
    return ed;
}

void NativeEditHost::SetBoundsDip(HWND edit, float x, float y, float w, float h, bool visible) {
    if (!edit || !IsWindow(edit)) return;
    int px = (int)std::lround(x * scale_);
    int py = (int)std::lround(y * scale_);
    int pw = std::max(1, (int)std::lround(w * scale_));
    int ph = std::max(1, (int)std::lround(h * scale_));
    RECT old{};
    GetWindowRect(edit,&old);
    MapWindowPoints(nullptr,parent_,(POINT*)&old,2);
    if (old.left!=px || old.top!=py || old.right-old.left!=pw || old.bottom-old.top!=ph)
        MoveWindow(edit, px, py, pw, ph, TRUE);
    SetVisible(edit,visible);
}

void NativeEditHost::SetVisible(HWND edit, bool visible) {
    if (edit && IsWindow(edit) && ((GetWindowLongW(edit,GWL_STYLE) & WS_VISIBLE)!=0)!=visible) ShowWindow(edit, visible ? SW_SHOW : SW_HIDE);
}

void NativeEditHost::Destroy() {
    for (HWND ed : edits_) {
        if (ed && IsWindow(ed)) DestroyWindow(ed);
    }
    edits_.clear();
    if (font_) { DeleteObject(font_); font_ = nullptr; }
    if (bgBrush_) { DeleteObject(bgBrush_); bgBrush_ = nullptr; }
}

std::string NativeEditHost::GetUtf8(HWND edit) const {
    if (!edit || !IsWindow(edit)) return {};
    int len = GetWindowTextLengthW(edit);
    if (len <= 0) return {};
    std::wstring w(len, L'\0');
    GetWindowTextW(edit, w.data(), len + 1);
    return WideToUtf8(w);
}

void NativeEditHost::SetUtf8(HWND edit, const std::string& value) const {
    if (!edit || !IsWindow(edit)) return;
    SetWindowTextW(edit, Utf8ToWide(value).c_str());
}

LRESULT NativeEditHost::HandleCtlColorEdit(HDC hdc) const {
    uint32_t fg = theme_.text;
    uint32_t bg = theme_.surface2;
    SetTextColor(hdc, RGB((fg >> 16) & 0xff, (fg >> 8) & 0xff, fg & 0xff));
    SetBkColor(hdc, RGB((bg >> 16) & 0xff, (bg >> 8) & 0xff, bg & 0xff));
    return (LRESULT)bgBrush_;
}

}  // namespace wz
