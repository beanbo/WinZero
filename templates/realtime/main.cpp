#include "simulation.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include "renderer.h"
#include <cstdio>
#include <windows.h>

int main(int argc, char** argv) {
    const bool check = argc > 1 && std::string_view(argv[1])=="--replay";
    const bool load = argc > 1 && std::string_view(argv[1])=="--load";
    const bool background = load && argc>3 && std::string_view(argv[3])=="--background";
    const unsigned count = argc>2 ? (unsigned)std::strtoul(argv[2],nullptr,10) : 5000;
    if (count!=1000 && count!=5000 && count!=20000) return 1;
    auto start = SDL_GetTicksNS();
    if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
    int w = load ? (count==20000 ? 3440 : 2560) : 1280;
    int h = load ? 1440 : 720;
    if (background) SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN,"0");
    auto flags=background ? SDL_WINDOW_BORDERLESS|SDL_WINDOW_NOT_FOCUSABLE|SDL_WINDOW_HIDDEN :
                            SDL_WINDOW_RESIZABLE;
    auto* window = SDL_CreateWindow("WinZero Realtime Preview",w,h,flags);
    if (!window) { SDL_Quit(); return 2; }
    if (background) {
        auto props=SDL_GetWindowProperties(window);
        auto hwnd=static_cast<HWND>(SDL_GetPointerProperty(props,SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr));
        if (!hwnd || !SDL_ShowWindow(window) ||
            !SetWindowPos(hwnd,HWND_BOTTOM,0,0,w,h,SWP_NOACTIVATE | SWP_NOMOVE)) {
            SDL_DestroyWindow(window);
            SDL_Quit();
            return 9;
        }
    }
    auto menu = SDL_GetTicksNS();
    auto* gpu = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_DXIL,false,"direct3d12");
    bool attached = gpu && SDL_ClaimWindowForGPUDevice(gpu,window);
    if (attached && load) {
        const auto display=SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
        const char* adapter="unavailable";
#if SDL_VERSION_ATLEAST(3,4,0)
        adapter=SDL_GetStringProperty(SDL_GetGPUDeviceProperties(gpu),SDL_PROP_GPU_DEVICE_NAME_STRING,"unavailable");
#endif
        fprintf(stderr,"backend=%s adapter=%s display_hz=%.3f background=%d\n",
            SDL_GetGPUDeviceDriver(gpu),adapter,display ? display->refresh_rate : 0.0,background);
        fflush(stderr);
    }
    Renderer renderer;
    bool ok = attached && renderer.Init(gpu,window);
    auto device = SDL_GetTicksNS();
    demo::Simulation scene;
    wz::WindowsExecutor executor(2);
    wz::FixedStep step(std::chrono::milliseconds(50));
    uint64_t last = device, hash = 0, frames=0, first=0, input=0, lastPresent=0;
    float pan=0;
    bool running = ok;
    int result = ok ? 0 : 3;
    if (load) puts("elapsed_ms,frame_ms,simulation_ms,prepare_ms,acquire_ms,submit_ms,input_ms,objects,visible,width,height,debt");
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type==SDL_EVENT_QUIT || (e.type==SDL_EVENT_KEY_DOWN && e.key.key==SDLK_ESCAPE))
                running = false;
            if (e.type==SDL_EVENT_KEY_DOWN) {
                if (e.key.key==SDLK_LEFT) pan=std::max(-.8f,pan-.05f);
                if (e.key.key==SDLK_RIGHT) pan=std::min(.8f,pan+.05f);
                input = e.common.timestamp;
            }
        }
        auto now = SDL_GetTicksNS();
        if (load && now-device>=150000000000ull) break;
        auto ticks = check ? 1ull : step.Advance(std::chrono::nanoseconds(now-last),4);
        last = now;
        for (uint64_t i=0; i<ticks; ++i) hash = scene.Step(executor,demo::replay);
        if (check && scene.tick%500) continue;
        auto simulated=SDL_GetTicksNS();
        SDL_GetWindowSizeInPixels(window,&w,&h);
        float aspect = w/(float)std::max(h,1);
        renderer.Prepare(scene,count,aspect,pan);
        auto prepared=SDL_GetTicksNS();
        auto* cmd = SDL_AcquireGPUCommandBuffer(gpu);
        SDL_GPUTexture* target = nullptr;
        if (!cmd || !SDL_WaitAndAcquireGPUSwapchainTexture(cmd,window,&target,nullptr,nullptr)) {
            if (cmd) SDL_CancelGPUCommandBuffer(cmd);
            result = 4;
            break;
        }
        auto acquired=SDL_GetTicksNS();
        if (target && !renderer.Draw(cmd,target,scene.tick*.05f,aspect,count,h)) {
            SDL_SubmitGPUCommandBuffer(cmd);
            result = 5;
            break;
        }
        if (!SDL_SubmitGPUCommandBuffer(cmd)) { result = 6; break; }
        if (!target) { SDL_Delay(16); continue; }
        auto present = SDL_GetTicksNS();
        if (!first) first=present;
        if (load && now-device>=30000000000ull && lastPresent)
            printf("%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%u,%u,%d,%d,%llu\n",
                (now-device)/1e6,(present-lastPresent)/1e6,(simulated-now)/1e6,(prepared-simulated)/1e6,
                (acquired-prepared)/1e6,(present-acquired)/1e6,input ? (present-input)/1e6 : -1,
                count,renderer.Visible(),w,h,step.Debt());
        ++frames;
        input=0;
        lastPresent=present;
        if (check && scene.tick>=10000) break;
    }
    if (result) fprintf(stderr,"GPU unavailable: %s\n",SDL_GetError());
    if (gpu && !SDL_WaitForGPUIdle(gpu) && !result) result=7;
    renderer.Destroy();
    if (attached) SDL_ReleaseWindowFromGPUDevice(gpu,window);
    if (gpu) SDL_DestroyGPUDevice(gpu);
    SDL_DestroyWindow(window);
    SDL_Quit();
    if (!load) printf("{\"gpu\":%s,\"ticks\":%llu,\"hash\":\"%016llx\",\"objects\":%u,"
        "\"visible\":%u,\"labels\":%u,\"frames\":%llu,\"window_ms\":%.3f,\"device_ms\":%.3f,\"scene_ms\":%.3f}\n",
        ok?"true":"false",scene.tick,hash,count,renderer.Visible(),renderer.Labels(),frames,
        (menu-start)/1e6,(device-start)/1e6,first ? (first-start)/1e6 : -1);
    if (load) {
        fprintf(stderr,"ticks=%llu frames=%llu debt=%llu hash=%016llx labels=%u\n",
                scene.tick,frames,step.Debt(),hash,renderer.Labels());
        if (!frames || last-device<149000000000ull) return 8;
    }
    if (check && (!frames || scene.tick!=10000)) return 8;
    return result;
}
