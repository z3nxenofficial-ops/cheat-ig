#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define IMGUI_DEFINE_MATH_OPERATORS
#include <Windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_dx11.h>
#include "menu_ui.h"
#include "rr_capture.h"
#include "ui/menu_backdrop.h"
#include "ui/theme.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND,UINT,WPARAM,LPARAM);
namespace {
using Microsoft::WRL::ComPtr;
constexpr wchar_t WindowClass[]=L"RobRunMenu";
HANDLE threadHandle=nullptr;
DWORD threadId=0;
std::atomic<HWND> menuWindow{nullptr};
volatile LONG quit=0,visible=1;
float scale=.8f;
UINT pendingWidth=0,pendingHeight=0;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;
ComPtr<IDXGISwapChain1> swap;
ComPtr<ID3D11RenderTargetView> target;
ComPtr<IDCompositionDevice> composition;
ComPtr<IDCompositionTarget> compositionTarget;
ComPtr<IDCompositionVisual> visual;
bool win32Ready=false,dx11Ready=false;

struct FrameClock {
    LARGE_INTEGER frequency{};
    FrameClock(){QueryPerformanceFrequency(&frequency);}
    static LONGLONG Now(){LARGE_INTEGER value{};QueryPerformanceCounter(&value);return value.QuadPart;}
};
struct FramePacer {
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    ~FramePacer(){if(timer)CloseHandle(timer);}
    void Wait(LONGLONG remaining,LONGLONG frequency){
        if(timer){
            LARGE_INTEGER due{};due.QuadPart=-std::max<LONGLONG>(1,(remaining*10000000+frequency-1)/frequency);
            if(SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)){
                MsgWaitForMultipleObjectsEx(1,&timer,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);return;
            }
        }
        MsgWaitForMultipleObjectsEx(0,nullptr,DWORD(std::max<LONGLONG>(1,(remaining*1000+frequency-1)/frequency)),QS_ALLINPUT,MWMO_INPUTAVAILABLE);
    }
};


void ReportError(const char* operation,HRESULT hr){
    char message[256];
    std::snprintf(message,sizeof(message),"%s failed (0x%08lX).",operation,(unsigned long)hr);
    MessageBoxA(nullptr,message,"RobRun",MB_OK|MB_ICONERROR|MB_TOPMOST);
}
bool CreateTarget(){
    ComPtr<ID3D11Texture2D> buffer;HRESULT hr=swap->GetBuffer(0,IID_PPV_ARGS(&buffer));
    if(SUCCEEDED(hr))hr=device->CreateRenderTargetView(buffer.Get(),nullptr,&target);
    if(FAILED(hr))ReportError("create back buffer",hr);return SUCCEEDED(hr);
}
void ReleaseDevice(){
    MenuBackdrop::current.Reset();target.Reset();
    if(context){context->ClearState();context->Flush();}
    if(visual)visual->SetContent(nullptr);
    if(compositionTarget)compositionTarget->SetRoot(nullptr);
    if(composition)composition->Commit();
    visual.Reset();compositionTarget.Reset();composition.Reset();swap.Reset();context.Reset();device.Reset();
}
bool CreateDevice(HWND hwnd,UINT width,UINT height){
    HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context);
    if(FAILED(hr))hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context);
    if(FAILED(hr)){ReportError("create DirectX 11 device",hr);return false;}
    ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;ComPtr<IDXGIFactory2> factory;
    hr=device.As(&dxgi);if(SUCCEEDED(hr))hr=dxgi->GetAdapter(&adapter);if(SUCCEEDED(hr))hr=adapter->GetParent(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 desc{};desc.Width=width;desc.Height=height;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=2;
    desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;desc.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
    if(SUCCEEDED(hr))hr=factory->CreateSwapChainForComposition(device.Get(),&desc,nullptr,&swap);
    if(SUCCEEDED(hr))hr=DCompositionCreateDevice(dxgi.Get(),IID_PPV_ARGS(&composition));
    if(SUCCEEDED(hr))hr=composition->CreateTargetForHwnd(hwnd,TRUE,&compositionTarget);
    if(SUCCEEDED(hr))hr=composition->CreateVisual(&visual);
    if(SUCCEEDED(hr))hr=visual->SetContent(swap.Get());
    if(SUCCEEDED(hr))hr=compositionTarget->SetRoot(visual.Get());
    if(SUCCEEDED(hr))hr=composition->Commit();
    if(FAILED(hr)){ReportError("create transparent menu surface",hr);return false;}
    ComPtr<IDXGIDevice1> latency;if(SUCCEEDED(device.As(&latency)))latency->SetMaximumFrameLatency(1);
    return CreateTarget();
}
float WindowScale(HWND hwnd){
    MONITORINFO monitor{sizeof(monitor)};GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTOPRIMARY),&monitor);
    const float preferred=.8f*float(GetDpiForWindow(hwnd))/96;
    return std::max(.45f,std::min({preferred,float(monitor.rcWork.right-monitor.rcWork.left-32)/RobRunUI::Theme::Width,float(monitor.rcWork.bottom-monitor.rcWork.top-32)/RobRunUI::Theme::Height}));
}
void WindowRegion(HWND hwnd,UINT width,UINT height){
    const int radius=int(std::round(20*scale));auto region=CreateRoundRectRgn(0,0,int(width)+1,int(height)+1,radius,radius);
    if(region&&!SetWindowRgn(hwnd,region,TRUE))DeleteObject(region);
}
LRESULT CALLBACK WindowProc(HWND hwnd,UINT message,WPARAM wp,LPARAM lp){
    int capturedKey=0;
    if(message==WM_KEYDOWN||message==WM_SYSKEYDOWN)capturedKey=int(wp);
    else if(message==WM_LBUTTONDOWN)capturedKey=VK_LBUTTON;
    else if(message==WM_RBUTTONDOWN)capturedKey=VK_RBUTTON;
    else if(message==WM_MBUTTONDOWN)capturedKey=VK_MBUTTON;
    else if(message==WM_XBUTTONDOWN)capturedKey=GET_XBUTTON_WPARAM(wp)==XBUTTON1?VK_XBUTTON1:VK_XBUTTON2;
    if(capturedKey&&RRMenu::CaptureVirtualKey(capturedKey))return message==WM_XBUTTONDOWN?TRUE:0;
    switch(message){
    case WM_NCHITTEST:{
        POINT cursor{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};ScreenToClient(hwnd,&cursor);
        RECT bounds{};GetClientRect(hwnd,&bounds);const float sx=float(bounds.right)/RobRunUI::Theme::Width,sy=float(bounds.bottom)/RobRunUI::Theme::Height;
        if(cursor.y>=0&&(cursor.y<24*sy||(cursor.x<RobRunUI::Theme::Sidebar*sx&&cursor.y<96*sy)))return HTCAPTION;
        return HTCLIENT;}
    case WM_ERASEBKGND:return 1;
    case WM_CLOSE:br_set_menu_visible(0);return 0;
    case WM_SIZE:
        if(wp!=SIZE_MINIMIZED){pendingWidth=LOWORD(lp);pendingHeight=HIWORD(lp);WindowRegion(hwnd,pendingWidth,pendingHeight);}return 0;
    case WM_DPICHANGED:{
        scale=WindowScale(hwnd);auto* rect=reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd,nullptr,rect->left,rect->top,int(std::round(RobRunUI::Theme::Width*scale)),int(std::round(RobRunUI::Theme::Height*scale)),SWP_NOACTIVATE|SWP_NOZORDER);return 0;}
    case WM_KEYDOWN:
        if(wp==VK_ESCAPE&&!RRMenu::CapturingKey()&&!RRMenu::BrowsingSkins()&&ImGui::GetCurrentContext()&&ImGui::GetCurrentContext()->OpenPopupStack.empty()){
            br_set_menu_visible(0);return 0;
        }break;
    case WM_SYSCOMMAND:if((wp&0xFFF0)==SC_KEYMENU)return 0;break;
    case WM_DESTROY:PostQuitMessage(0);return 0;
    }
    // The UI uses the reference's logical coordinates; the swap chain uses pixels.
    if(win32Ready){
        LPARAM input=lp;
        // Button messages contain their own coordinates. Preserve them even if
        // a leave/focus transition arrived between the last move and the click.
        if(message>=WM_LBUTTONDOWN&&message<=WM_XBUTTONDBLCLK&&message!=WM_MOUSEWHEEL&&message!=WM_MOUSEHWHEEL){
            RECT bounds{};GetClientRect(hwnd,&bounds);
            if(bounds.right&&bounds.bottom)ImGui::GetIO().AddMousePosEvent(GET_X_LPARAM(lp)*RobRunUI::Theme::Width/bounds.right,GET_Y_LPARAM(lp)*RobRunUI::Theme::Height/bounds.bottom);
        }
        if(message==WM_MOUSEMOVE){
            RECT bounds{};GetClientRect(hwnd,&bounds);
            if(bounds.right&&bounds.bottom)input=MAKELPARAM(short(std::round(GET_X_LPARAM(lp)*RobRunUI::Theme::Width/bounds.right)),short(std::round(GET_Y_LPARAM(lp)*RobRunUI::Theme::Height/bounds.bottom)));
        }
        if(ImGui_ImplWin32_WndProcHandler(hwnd,message,wp,input))return 1;
    }
    return DefWindowProcW(hwnd,message,wp,lp);
}
DWORD WINAPI MenuThread(void*){
    const auto instance=GetModuleHandleW(nullptr);WNDCLASSEXW wc{sizeof(wc)};wc.lpfnWndProc=WindowProc;wc.hInstance=instance;
    wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));wc.lpszClassName=WindowClass;
    if(!RegisterClassExW(&wc)){ReportError("register menu window",HRESULT_FROM_WIN32(GetLastError()));br_request_unload();return 1;}
    HWND hwnd=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,WindowClass,L"RobRun",WS_POPUP,100,80,902,523,nullptr,nullptr,instance,nullptr);
    if(!hwnd){UnregisterClassW(WindowClass,instance);ReportError("create menu window",HRESULT_FROM_WIN32(GetLastError()));br_request_unload();return 1;}
    RR_CAPTURE_STATE captureState{};
    br_get()->telem_menu_capture_error=(int)rr_capture_update(hwnd,&captureState,br_get()->streamproof);
    menuWindow.store(hwnd);scale=WindowScale(hwnd);
    const UINT width=UINT(std::round(RobRunUI::Theme::Width*scale)),height=UINT(std::round(RobRunUI::Theme::Height*scale));
    MONITORINFO monitor{sizeof(monitor)};GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTOPRIMARY),&monitor);
    SetWindowPos(hwnd,HWND_TOPMOST,monitor.rcWork.left+(monitor.rcWork.right-monitor.rcWork.left-int(width))/2,monitor.rcWork.top+(monitor.rcWork.bottom-monitor.rcWork.top-int(height))/2,width,height,SWP_NOACTIVATE);
    WindowRegion(hwnd,width,height);
    IMGUI_CHECKVERSION();ImGui::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.ConfigNavCaptureKeyboard=false;
    bool ready=CreateDevice(hwnd,width,height)&&RRMenu::Initialize(device.Get());
    if(ready){win32Ready=ImGui_ImplWin32_Init(hwnd);dx11Ready=ImGui_ImplDX11_Init(device.Get(),context.Get());ready=win32Ready&&dx11Ready;}
    if(!ready){ReportError("initialize native menu",E_FAIL);br_request_unload();}
    HWND previousForeground=nullptr;bool wasVisible=false;LONGLONG nextFrame=0;
    FrameClock clock;FramePacer pacer;

    MSG msg{};
    while(ready&&!InterlockedCompareExchange(&quit,0,0)){
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){if(msg.message==WM_QUIT){InterlockedExchange(&quit,1);break;}TranslateMessage(&msg);DispatchMessageW(&msg);}
        if(InterlockedCompareExchange(&quit,0,0))break;
        br_get()->telem_menu_capture_error=(int)rr_capture_update(hwnd,&captureState,br_get()->streamproof);
        if(InterlockedCompareExchange(&visible,0,0)&&!br_menu_context_allowed())br_set_menu_visible(0);
        if(!InterlockedCompareExchange(&visible,0,0)){
            if(wasVisible){const bool ownedFocus=GetForegroundWindow()==hwnd;RRMenu::CancelCapture();io.AddFocusEvent(false);ShowWindow(hwnd,SW_HIDE);if(ownedFocus&&IsWindow(previousForeground)&&!IsIconic(previousForeground))SetForegroundWindow(previousForeground);wasVisible=false;}
            MsgWaitForMultipleObjectsEx(0,nullptr,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);continue;
        }
        if(!wasVisible){
            previousForeground=GetForegroundWindow();io.AddFocusEvent(true);
            SetWindowPos(hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);SetForegroundWindow(hwnd);
            wasVisible=true;nextFrame=0;
        }

        const auto preciseNow=FrameClock::Now();
        if(preciseNow<nextFrame){pacer.Wait(nextFrame-preciseNow,clock.frequency.QuadPart);continue;}
        // High-resolution deadlines avoid rounding a 17 ms wait up to ~31 ms.
        nextFrame=preciseNow+clock.frequency.QuadPart/60;
        
        if(pendingWidth&&pendingHeight){
            context->OMSetRenderTargets(0,nullptr,nullptr);target.Reset();
            const HRESULT resized=swap->ResizeBuffers(0,pendingWidth,pendingHeight,DXGI_FORMAT_UNKNOWN,0);
            pendingWidth=pendingHeight=0;
            if(FAILED(resized)||!CreateTarget()){ReportError("resize menu",resized);ready=false;break;}
        }
        MenuBackdrop::current.Begin(device.Get(),RRMenu::EffectsEnabled());
        ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();
        io.DisplaySize={RobRunUI::Theme::Width,RobRunUI::Theme::Height};
        RECT client{};GetClientRect(hwnd,&client);io.DisplayFramebufferScale={float(client.right)/RobRunUI::Theme::Width,float(client.bottom)/RobRunUI::Theme::Height};
        POINT cursor{};GetCursorPos(&cursor);ScreenToClient(hwnd,&cursor);
        if(GetForegroundWindow()==hwnd&&cursor.x>=0&&cursor.x<client.right&&cursor.y>=0&&cursor.y<client.bottom)
            io.AddMousePosEvent(float(cursor.x)/io.DisplayFramebufferScale.x,float(cursor.y)/io.DisplayFramebufferScale.y);
        io.DeltaTime=std::min(io.DeltaTime,.05f);

        ImGui::NewFrame();RRMenu::Render(*br_get());ImGui::Render();

        MenuBackdrop::current.Flush(context.Get());
        auto* output=target.Get();context->OMSetRenderTargets(1,&output,nullptr);const float transparent[4]{};context->ClearRenderTargetView(output,transparent);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());


        const HRESULT presented=swap->Present(1,0);

        if(presented==DXGI_ERROR_DEVICE_REMOVED||presented==DXGI_ERROR_DEVICE_RESET){
            ImGui_ImplDX11_Shutdown();dx11Ready=false;ReleaseDevice();
            ready=CreateDevice(hwnd,client.right,client.bottom)&&RRMenu::Initialize(device.Get());
            if(ready){dx11Ready=ImGui_ImplDX11_Init(device.Get(),context.Get());ready=dx11Ready;}
            if(!ready)ReportError("recreate menu device",presented);
        }else if(FAILED(presented)){ReportError("present menu",presented);ready=false;}
    }
    if(!ready)br_request_unload();
    RRMenu::CancelCapture();if(dx11Ready)ImGui_ImplDX11_Shutdown();if(win32Ready)ImGui_ImplWin32_Shutdown();dx11Ready=win32Ready=false;
    RRMenu::Shutdown();ImGui::DestroyContext();ReleaseDevice();
    menuWindow.store(nullptr);DestroyWindow(hwnd);UnregisterClassW(WindowClass,instance);return ready?0:1;
}
BR_Config config;
INIT_ONCE configInit=INIT_ONCE_STATIC_INIT;
BOOL CALLBACK InitializeConfig(PINIT_ONCE,PVOID,PVOID*){
    config.magic=BR_MAGIC;config.version=BR_VERSION;
#define BR_DEFAULT(field, initial, minimum, maximum) config.field=initial;
    BR_SETTINGS(BR_DEFAULT)
#undef BR_DEFAULT
    config.menu_open=1;
    br_color_defaults(&config);return TRUE;
}
} // namespace

extern "C" BR_Config* br_get(void){InitOnceExecuteOnce(&configInit,InitializeConfig,nullptr,nullptr);return &config;}
extern "C" void* br_menu_window(void){return menuWindow.load();}
extern "C" void br_config_reset(void){
    auto* current=br_get();const auto runtime=*current;InitializeConfig(nullptr,nullptr,nullptr);
    current->menu_open=runtime.menu_open;current->telem_targets=runtime.telem_targets;
    current->telem_game_pid=runtime.telem_game_pid;current->telem_cham_n=runtime.telem_cham_n;current->telem_los_state=runtime.telem_los_state;
    current->telem_mb_state=runtime.telem_mb_state;
    current->telem_overlay_capture_error=runtime.telem_overlay_capture_error;current->telem_menu_capture_error=runtime.telem_menu_capture_error;
}
extern "C" int br_start_menu(void){
    if(threadHandle)return 0;InterlockedExchange(&quit,0);threadHandle=CreateThread(nullptr,0,MenuThread,nullptr,0,&threadId);return threadHandle?0:1;
}
extern "C" void br_stop_menu(void){
    if(!threadHandle)return;InterlockedExchange(&quit,1);PostThreadMessageW(threadId,WM_NULL,0,0);
    WaitForSingleObject(threadHandle,INFINITE);CloseHandle(threadHandle);threadHandle=nullptr;threadId=0;
}
extern "C" void br_set_menu_visible(int show){
    br_get()->menu_open=show!=0;InterlockedExchange(&visible,show!=0);
    if(auto hwnd=menuWindow.load())PostMessageW(hwnd,WM_NULL,0,0);
    else if(threadId)PostThreadMessageW(threadId,WM_NULL,0,0);
}
extern "C" void br_request_toggle(void){br_set_menu_visible(!InterlockedCompareExchange(&visible,0,0));}
