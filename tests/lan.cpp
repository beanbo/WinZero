#include "winzero/net_lan.h"
#include <cstdio>
#include <string>

int main() {
    wz::HttpServer app;
    app.ServeStatic("/static",std::filesystem::current_path() / "public");
    app.Get("/health",[](const auto&) { return wz::HttpResponse::Text("ready"); });
    app.Post("/echo",[](const auto& req) { return wz::HttpResponse::Text(req.body); });
    app.SetAccess([](const wz::HttpRequest& req) {
        auto auth = req.headers.find("authorization");
        return auth != req.headers.end() && auth->second == "fixture";
    });
    app.OnWsMessage([&](const std::string& msg) {
        if (msg=="stop") app.Stop();
        else app.BroadcastWs(msg);
    });
    char mode[32]{};
    for (;;) {
        if (!app.Start() || app.BoundPort() == 0) return 2;
        wz::HttpServer other;
        if (other.Start("127.0.0.1",app.BoundPort())) return 3;
        printf("%d\n",app.BoundPort());
        fflush(stdout);
        if (!fgets(mode,sizeof(mode),stdin)) return 4;
        if (*mode=='w') {
            for (int i=0; i<200 && app.IsRunning(); ++i) Sleep(10);
            if (app.IsRunning()) return 5;
        }
        std::jthread sender([&] { for (int i=0; i<50; ++i) app.BroadcastWs("end"); });
        app.Stop();
        if (app.BoundPort() || app.WsClientCount()) return 6;
        if (*mode=='q') return 0;
    }
}
