// Interactive driver test for the optional SDL3 example. All windows belong to the test.
#include "simulation.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include "renderer.h"
#include <cstdio>
#include <string>
#include <string_view>
#include <windows.h>

namespace {
struct Session {
    SDL_Window *window{}, *other{};
    SDL_GPUDevice* gpu{};
    bool claimed{};
    std::unique_ptr<Renderer> renderer;
    demo::Simulation scene;
    wz::WindowsExecutor executor;
    int submitted{}, focus_losses{}, minimizes{}, restores{}, inputs{};
    float pan{};
    Uint64 last_event{};
    std::string composing,committed;

    void DropDevice() {
        if (!gpu) return;
        SDL_WaitForGPUIdle(gpu);
        if (renderer) renderer->Destroy();
        renderer.reset();
        if (claimed) SDL_ReleaseWindowFromGPUDevice(gpu,window);
        SDL_DestroyGPUDevice(gpu);
        claimed=false;
        gpu=nullptr;
    }
    ~Session() {
        DropDevice();
        if (other) SDL_DestroyWindow(other);
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
    }
    bool Attach() {
        gpu=SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_DXIL,false,"direct3d12");
        if (!gpu) return false;
        claimed=SDL_ClaimWindowForGPUDevice(gpu,window);
        renderer=std::make_unique<Renderer>();
        return claimed && renderer->Init(gpu,window);
    }
    void Poll() {
        SDL_Event e;
        auto id=SDL_GetWindowID(window);
        while (SDL_PollEvent(&e)) {
            if (e.type==SDL_EVENT_TEXT_EDITING && e.edit.windowID==id) composing=e.edit.text;
            if (e.type==SDL_EVENT_TEXT_INPUT && e.text.windowID==id) {
                composing.clear();
                committed+=e.text.text;
            }
            if (e.type==SDL_EVENT_KEY_DOWN && e.key.windowID==id && e.key.key==SDLK_RIGHT) {
                ++inputs;
                last_event=e.key.timestamp;
                pan+=.001f;
            }
            if (e.type<SDL_EVENT_WINDOW_FIRST || e.type>SDL_EVENT_WINDOW_LAST || e.window.windowID!=id) continue;
            if (e.type==SDL_EVENT_WINDOW_FOCUS_LOST) { SDL_CaptureMouse(false); ++focus_losses; }
            if (e.type==SDL_EVENT_WINDOW_MINIMIZED) ++minimizes;
            if (e.type==SDL_EVENT_WINDOW_RESTORED) ++restores;
        }
    }
    bool Activate(SDL_Window* target) {
        auto props=SDL_GetWindowProperties(target);
        auto hwnd=static_cast<HWND>(SDL_GetPointerProperty(props,SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr));
        if (!hwnd || !SDL_RaiseWindow(target)) return false;
        if (!IsWindowVisible(hwnd)) SDL_ShowWindow(target);
        bool raised=SetForegroundWindow(hwnd)!=FALSE;
        Poll();
        if (!raised && GetForegroundWindow()!=hwnd) {
            // Foreground activation is best effort. If denied, exercise an ordinary click
            // only on an unobstructed client point of this exact test window.
            if (GetCapture() || GetAsyncKeyState(VK_LBUTTON)<0) return false;
            SetWindowPos(hwnd,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
            SDL_Delay(80);
            Poll();
            POINT saved{},point{64,64};
            if (!GetCursorPos(&saved) || !ClientToScreen(hwnd,&point) || WindowFromPoint(point)!=hwnd)
                return false;
            if (!SetCursorPos(point.x,point.y)) return false;
            INPUT click[2]{};
            click[0].type=click[1].type=INPUT_MOUSE;
            click[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN;
            click[1].mi.dwFlags=MOUSEEVENTF_LEFTUP;
            POINT p{};
            bool sent=GetCursorPos(&p) && p.x==point.x && p.y==point.y &&
                      WindowFromPoint(p)==hwnd && SendInput(2,click,sizeof(INPUT))==2;
            SDL_Delay(60);
            Poll();
            if (GetCursorPos(&p) && p.x==point.x && p.y==point.y) SetCursorPos(saved.x,saved.y);
            if (!sent) return false;
        }
        printf("activation requested=%d visible=%d foreground=%d keyboard=%d flags=%llx\n",
               (int)raised,(int)IsWindowVisible(hwnd),(int)(GetForegroundWindow()==hwnd),
               (int)(SDL_GetKeyboardFocus()==target),SDL_GetWindowFlags(target));
        return true;
    }
    bool WaitFlag(SDL_WindowFlags flag,bool on) {
        const auto limit=SDL_GetTicks()+3000;
        do {
            Poll();
            if (((SDL_GetWindowFlags(window)&flag)!=0)==on) return true;
            SDL_Delay(10);
        } while (SDL_GetTicks()<limit);
        return false;
    }
    // Read the actual D3D12 render target. Test every marker without sampling the desktop.
    bool CheckLabels(unsigned count, int width) {
        constexpr int height=1440;
        const float aspect=width/(float)height;
        renderer->Prepare(scene,count,aspect,0);
        SDL_GPUTextureCreateInfo desc{};
        desc.type=SDL_GPU_TEXTURETYPE_2D;
        desc.format=SDL_GetGPUSwapchainTextureFormat(gpu,window);
        if (desc.format!=SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM &&
            desc.format!=SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM) return false;
        desc.usage=SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        desc.width=width;
        desc.height=height;
        desc.layer_count_or_depth=desc.num_levels=1;
        desc.sample_count=SDL_GPU_SAMPLECOUNT_1;
        SDL_GPUTransferBufferCreateInfo read{};
        read.usage=SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        const int stride=(width+63)&~63; // D3D12 aligns each row to 256 bytes.
        read.size=stride*height*4;
        auto target=SDL_CreateGPUTexture(gpu,&desc);
        auto transfer=SDL_CreateGPUTransferBuffer(gpu,&read);
        auto release=[&] {
            if (target) SDL_ReleaseGPUTexture(gpu,target);
            if (transfer) SDL_ReleaseGPUTransferBuffer(gpu,transfer);
        };
        auto cmd=target && transfer ? SDL_AcquireGPUCommandBuffer(gpu) : nullptr;
        bool rendered=cmd && renderer->Draw(cmd,target,0,aspect,count,height);
        auto copy=rendered ? SDL_BeginGPUCopyPass(cmd) : nullptr;
        if (!copy) {
            if (cmd) SDL_CancelGPUCommandBuffer(cmd);
            release();
            return false;
        }
        SDL_GPUTextureRegion region{};
        region.texture=target;
        region.w=width;
        region.h=height;
        region.d=1;
        SDL_GPUTextureTransferInfo download{transfer,0,(Uint32)stride,height};
        SDL_DownloadFromGPUTexture(copy,&region,&download);
        SDL_EndGPUCopyPass(copy);
        auto fence=SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        bool ready=fence && SDL_WaitForGPUFences(gpu,true,&fence,1);
        if (fence) SDL_ReleaseGPUFence(gpu,fence);
        auto pixels=ready ? static_cast<const Uint8*>(SDL_MapGPUTransferBuffer(gpu,transfer,false)) : nullptr;
        bool ok=pixels && VerifyLabels(pixels,count,width,height,stride);
        if (pixels) SDL_UnmapGPUTransferBuffer(gpu,transfer);
        release();
        return ok;
    }
    bool VerifyLabels(const Uint8* pixels, unsigned count, int width, int height, int stride) const {
        // Independent expected 3 x 5 bitmaps, one octal digit per row.
        static constexpr const char* rows[]={
            "75557","26227","71747","71717","55711","74717","74757","71111","75757","75717"};
        const unsigned columns=count==20000 ? 400 : count==5000 ? 200 : 100;
        const double radius=count==20000 ? .019 : count==5000 ? .038 : .077;
        unsigned checked=0;
        for (unsigned id=0;id<count;id+=113) {
            unsigned column=id%columns;
            if (column<3*columns/10 || column>=7*columns/10) continue;
            const double x=((column+.5)/columns-.5)*5;
            const double y=1.9*((id/columns+.5)/(count/columns)-.5);
            const int left=std::clamp((int)std::round((1+x)*width*.5)-23,0,width-46);
            const int top=std::clamp((int)std::round((1-y)*height*.5-17-.9*radius*height/(1.65+.55*y)),0,height-14);
            char text[6]{};
            if (std::snprintf(text,sizeof(text),"%05u",id)!=5) return false;
            auto match=[&](int px,int py) {
                if (px<0 || py<0 || px+46>width || py+14>height) return false;
                for (int j=0;j<14;++j) for (int i=0;i<46;++i) {
                    const int col=i/2-2,row=j/2-1;
                    bool lit=col>=0 && col<19 && col%4!=3 && row>=0 && row<5 &&
                        ((rows[text[col/4]-'0'][row]-'0') & (4>>(col%4)));
                    const int green=pixels[4*((py+j)*stride+px+i)+1];
                    if (lit ? green!=255 : std::abs(green-22)>1) return false;
                }
                return true;
            };
            // HLSL round-to-even and host rounding can differ at half a pixel.
            bool found=false;
            for (int dy=-1;dy<=1 && !found;++dy)
                for (int dx=-1;dx<=1 && !found;++dx) found=match(left+dx,top+dy);
            if (!found) {
                fprintf(stderr,"Missing or incorrect GPU label %s at (%d,%d)\n",text,left,top);
                return false;
            }
            ++checked;
        }
        printf("objects=%u visible=%u readback_labels=%u\n",count,renderer->Visible(),checked);
        return checked && checked==renderer->Labels() && renderer->Visible()==count*2/5;
    }
    bool Paint(int width,int height) {
        if (SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED) return false;
        auto aspect=width/(float)height;
        renderer->Prepare(scene,5000,aspect,pan);
        auto cmd=SDL_AcquireGPUCommandBuffer(gpu);
        if (!cmd) return false;
        SDL_GPUTexture* target=nullptr;
        Uint32 w{},h{};
        if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd,window,&target,&w,&h)) {
            SDL_CancelGPUCommandBuffer(cmd);
            return false;
        }
        bool ok=target && w==(Uint32)width && h==(Uint32)height &&
            renderer->Draw(cmd,target,scene.tick*.05f,aspect,5000,height);
        if (!SDL_SubmitGPUCommandBuffer(cmd) || !ok) return false;
        ++submitted;
        return true;
    }
};
}
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s (%s)\n",__LINE__,#x,SDL_GetError()); return 1; } } while (false)

int main(int,char**) {
    Session s;
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    s.window=SDL_CreateWindow("WinZero GPU interaction test",800,480,SDL_WINDOW_RESIZABLE);
    CHECK(s.window);
    // Exercise an unavailable driver without touching the actual Windows display adapter.
    auto absent=SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_DXIL,false,"no-such-winzero-driver");
    if (absent) SDL_DestroyGPUDevice(absent);
    CHECK(!absent);
    SDL_ClearError();
    CHECK(s.Attach());
    SDL_ClearError();
    CHECK(s.Activate(s.window));
    CHECK(s.WaitFlag(SDL_WINDOW_INPUT_FOCUS,true));
    CHECK(s.Paint(800,480));
    // Inject pre-edit at the SDL boundary and commit through the test HWND only.
    // The native Japanese IME is tested separately in ime_scenario.cpp.
    SDL_Rect caret{12,12,100,24};
    CHECK(SDL_SetTextInputArea(s.window,&caret,0));
    CHECK(SDL_StartTextInput(s.window) && SDL_TextInputActive(s.window));
    SDL_Event composition{};
    composition.type=SDL_EVENT_TEXT_EDITING;
    composition.edit.windowID=SDL_GetWindowID(s.window);
    composition.edit.text="あ";
    composition.edit.length=1;
    CHECK(SDL_PushEvent(&composition));
    s.Poll();
    CHECK(s.composing=="あ" && s.committed.empty());
    auto props=SDL_GetWindowProperties(s.window);
    auto hwnd=static_cast<HWND>(SDL_GetPointerProperty(props,SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr));
    CHECK(hwnd && SDL_GetKeyboardFocus()==s.window);
    for (wchar_t ch : std::wstring_view(L"あЯ😀")) SendMessageW(hwnd,WM_CHAR,ch,1);
    s.Poll();
    CHECK(s.composing.empty() && s.committed=="あЯ😀");
    CHECK(SDL_StopTextInput(s.window) && !SDL_TextInputActive(s.window));
    SendMessageW(hwnd,WM_CHAR,'x',1);
    s.Poll();
    CHECK(s.committed=="あЯ😀");
    puts("preedit=SDL_injected commit=WM_CHAR utf8=ok stopped=1");
    CHECK(s.CheckLabels(1000,2560));
    CHECK(s.CheckLabels(5000,2560));
    CHECK(s.CheckLabels(20000,3440));
    CHECK(SDL_CaptureMouse(true));
    s.other=SDL_CreateWindow("WinZero focus target",320,200,0);
    CHECK(s.other && s.Activate(s.other));
    CHECK(s.WaitFlag(SDL_WINDOW_INPUT_FOCUS,false));
    CHECK(s.focus_losses && !(SDL_GetWindowFlags(s.window)&SDL_WINDOW_MOUSE_CAPTURE));
    SDL_DestroyWindow(s.other);
    s.other=nullptr;
    CHECK(s.Activate(s.window) && s.WaitFlag(SDL_WINDOW_INPUT_FOCUS,true));
    CHECK(SDL_MinimizeWindow(s.window) && s.WaitFlag(SDL_WINDOW_MINIMIZED,true));
    CHECK(!s.Paint(800,480));
    CHECK(SDL_RestoreWindow(s.window) && s.WaitFlag(SDL_WINDOW_MINIMIZED,false));
    CHECK(s.minimizes && s.restores);
    int w{},h{};
    std::array<double,100> latency{};
    for (int i=0;i<100;++i) {
        int requestedWidth=640+4*i,requestedHeight=370+i;
        CHECK(SDL_SetWindowSize(s.window,requestedWidth,requestedHeight));
        CHECK(SDL_SyncWindow(s.window));
        s.Poll();
        CHECK(SDL_GetWindowSizeInPixels(s.window,&w,&h));
        CHECK(w==requestedWidth && h==requestedHeight);
        CHECK(s.scene.Step(s.executor,demo::replay));
        SDL_Event input{};
        input.type=SDL_EVENT_KEY_DOWN;
        input.key.windowID=SDL_GetWindowID(s.window);
        input.key.key=SDLK_RIGHT;
        input.key.timestamp=SDL_GetTicksNS();
        CHECK(SDL_PushEvent(&input));
        s.Poll();
        CHECK(s.inputs==i+1 && s.last_event==input.key.timestamp);
        CHECK(s.Paint(w,h));
        latency[i]=(SDL_GetTicksNS()-s.last_event)/1e6;
    }
    auto before=s.scene.positions;
    s.DropDevice();
    CHECK(s.Attach() && s.Paint(w,h) && before==s.scene.positions);
    CHECK(s.submitted==102 && s.inputs==100 && s.scene.tick==100);
    std::sort(latency.begin(),latency.end());
    printf("backend=%s resize=100 focus_losses=%d minimized=%d restored=%d recreated=1 "
           "submissions=%d commands=%d injected_to_submit_p95_ms=%.4f\n",
           SDL_GetGPUDeviceDriver(s.gpu),s.focus_losses,s.minimizes,s.restores,s.submitted,s.inputs,latency[94]);
    return 0;
}
