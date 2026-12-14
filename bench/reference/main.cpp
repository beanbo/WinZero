// Frozen comparison: the published 1.0 SDK, one read and a complete line index before display.
#include "probe.h"
#include "winzero/version.h"
#include <algorithm>
#include <string_view>

static_assert(std::string_view(WINZERO_VERSION_STR)=="1.0.0");

class Reference final : public wz::AppWindow {
    std::shared_ptr<std::string> data_;
    std::vector<std::string_view> lines_;
    size_t top_=0;
    std::string shown_;
    void PaintPage() {
        Invalidate();
        UpdateWindow(Handle());
        if (!probe.Painted(top_,shown_)) RequestQuit();
    }
public:
    viewer::Probe probe{*this};
    void OnAfterFirstFrame() override {
        if (!probe.Configure()) { RequestQuit(); return; }
        probe.Controls();
        auto path=std::filesystem::path(wz::Utf8ToWide(CliArgs()[2]));
        StartWorker([this,path](std::stop_token cancel) {
            auto data=std::make_shared<std::string>();
            if (!wz::ReadFileString(path,*data)) { PostToUi([this]{RequestQuit();}); return; }
            if (probe.delay) Sleep(probe.delay);
            std::vector<std::string_view> lines;
            std::string_view rest(*data);
            while (!rest.empty()) {
                if (cancel.stop_requested()) return;
                auto newline=rest.find('\n');
                auto line=rest.substr(0,newline);
                if (line.ends_with('\r')) line.remove_suffix(1);
                lines.push_back(line);
                if (newline==rest.npos) break;
                rest.remove_prefix(newline+1);
            }
            PostToUi([this,data,lines=std::move(lines)]() mutable {
                if (lines.size()<3) { RequestQuit(); return; }
                data_=data;
                lines_=std::move(lines);
                probe.Indexed(lines_.size(),std::string(lines_.back()));
                PaintPage();
                SendMessageW(Handle(),WM_KEYDOWN,VK_DOWN,0);
                SendMessageW(Handle(),WM_KEYDOWN,VK_DOWN,0);
                PaintPage();
                double stamp=0;
                uint64_t first=0;
                size_t matches=0;
                for (size_t i=0;i<lines_.size();++i) if (lines_[i].find("needle")!=std::string_view::npos) {
                    if (!matches) { stamp=wz::MonotonicSec();first=i+1; }
                    ++matches;
                }
                probe.Finish(first,stamp,matches);
            });
        });
    }
    void OnKeyDown(UINT vk) override { if (vk==VK_DOWN && top_+1<lines_.size()) ++top_; }
    void OnPaint(wz::Canvas& c,wz::UiContext&) override {
        viewer::Shell(c);
        float y=104;
        for (auto i=top_;i<lines_.size() && y<c.HeightDip();++i,y+=28) {
            std::string value(lines_[i]);
            if (i==top_) shown_=value;
            c.DrawTextUtf8(std::to_string(i+1),24,y,78,25,14,0x9caec3,false,wz::Canvas::Align::Left,false,true);
            c.DrawTextUtf8(value,130,y,c.WidthDip()-155,25,14,0xe6eaf0,false,wz::Canvas::Align::Left,false,true);
        }
    }
};

int WINAPI wWinMain(HINSTANCE h,HINSTANCE,LPWSTR,int) {
    Reference app;
    return app.Run(h,viewer::Options()) || !app.probe.passed;
}
