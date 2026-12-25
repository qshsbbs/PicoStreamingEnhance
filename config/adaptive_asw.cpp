#define NOMINMAX
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <wrl/client.h>
#include <sddl.h>
#include <shlobj.h>
#include <taskschd.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")
#include <oleauto.h>
#pragma comment(lib, "taskschd.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "wintrust.lib")
#include <tlhelp32.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Security.Cryptography.h>
#include "sdk/openvr.h"
#include "adaptive_asw.h"
#include "../service_paths.h"
#include "../diagnostics.h"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>
#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "crypt32.lib")

namespace {
using namespace winrt::Windows;
const wchar_t* const IniPath = StreamingPaths::Config();
// 以下内部标识与旧版共用，避免升级后 SteamVR 创建第二个插帧控制会话。
constexpr wchar_t StatusKey[] = L"Software\\PicoStreamingSet\\AdaptiveASW";
constexpr wchar_t StopEvent[] = L"Local\\PicoStreamingSet.AdaptiveASW.Stop";
constexpr char AppKey[] = "pico.streaming.set.adaptive_asw";

struct Status {
    ULONGLONG updated;
    char text[200];
};

void Report(const char* text, bool frameSample=false, bool counting=false) {
    Status state{};
    state.updated=GetTickCount64();
    strncpy_s(state.text,text,_TRUNCATE);
    LONG result=RegSetKeyValueW(HKEY_CURRENT_USER,StatusKey,L"Status",REG_BINARY,&state,sizeof(state));
    // 保持原有的逐秒面板刷新。日志在计时时逐秒采样，平稳时每 5 秒一次，静态提示每 30 秒一次。
    // 仅记录本进程构造的状态，不读取外部消息或 OCR 文字。
    if (!pse::Enabled()) return;
    static Status previous{};
    static bool wasSample=false,wasCounting=false;
    static LONG lastResult=ERROR_SUCCESS;
    bool transition=frameSample!=wasSample || counting!=wasCounting || result!=lastResult ||
                    (!frameSample && strcmp(previous.text,state.text)!=0);
    if (!transition && state.updated-previous.updated < (frameSample ? (counting?1000:5000) : 30000)) return;
    wchar_t message[256]{};
    if (MultiByteToWideChar(CP_UTF8,0,state.text,-1,message,_countof(message)))
        pse::Log(L"asw",L"status write_error=%ld %s",result,message);
    previous=state;
    wasSample=frameSample;
    wasCounting=counting;
    lastResult=result;
}

std::wstring ImagePath(DWORD pid) {
    wchar_t path[32768]; DWORD count = _countof(path);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    bool ok = QueryFullProcessImageNameW(process, 0, path, &count);
    CloseHandle(process);
    return ok ? std::wstring(path,count) : L"";
}

std::filesystem::path OpenVrPath() {
    wchar_t local[MAX_PATH];
    DWORD size=GetEnvironmentVariableW(L"LOCALAPPDATA",local,MAX_PATH);
    if (!size || size>=MAX_PATH) return {};
    std::ifstream file(std::filesystem::path(local) / L"openvr/openvrpaths.vrpath",std::ios::binary);
    if (!file) return {};
    std::string bytes((std::istreambuf_iterator<char>(file)), {});
    Data::Json::JsonObject doc;
    if (!Data::Json::JsonObject::TryParse(winrt::to_hstring(bytes),doc)) return {};
    auto paths=doc.GetNamedArray(L"runtime",nullptr);
    if (!paths || !paths.Size()) return {};
    return std::filesystem::path(paths.GetStringAt(0).c_str()) / L"bin/win64/openvr_api.dll";
}

int GameAsw() {
    wchar_t appData[MAX_PATH];
    if (!GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH)) return -1;
    std::ifstream file(std::filesystem::path(appData) / L"PICO Connect/settings.json",std::ios::binary);
    if (!file) return -1;
    std::string bytes((std::istreambuf_iterator<char>(file)), {});
    Data::Json::JsonObject doc;
    if (!Data::Json::JsonObject::TryParse(winrt::to_hstring(bytes), doc)) return -1;
    auto game=doc.GetNamedObject(L"game",nullptr);
    auto state=game ? game.TryLookup(L"asw") : nullptr;
    return state && state.ValueType()==Data::Json::JsonValueType::Boolean ? int(state.GetBoolean()) : -1;
}

bool ValveSigned(const std::filesystem::path& path,HANDLE file) {
    WINTRUST_FILE_INFO fi{sizeof(fi),path.c_str(),file};
    WINTRUST_DATA wd{sizeof(wd)};
    wd.dwUIChoice=WTD_UI_NONE; wd.fdwRevocationChecks=WTD_REVOKE_NONE;
    wd.dwUnionChoice=WTD_CHOICE_FILE; wd.pFile=&fi; wd.dwStateAction=WTD_STATEACTION_VERIFY;
    wd.dwProvFlags=WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID policy=WINTRUST_ACTION_GENERIC_VERIFY_V2;
    bool valid=WinVerifyTrust(NULL,&policy,&wd)==ERROR_SUCCESS;
    if(valid){
        auto data=WTHelperProvDataFromStateData(wd.hWVTStateData);
        auto signer=data?WTHelperGetProvSignerFromChain(data,0,FALSE,0):nullptr;
        auto leaf=signer?WTHelperGetProvCertFromChain(signer,0):nullptr;
        wchar_t name[128]{};
        if(leaf)CertGetNameStringW(leaf->pCert,CERT_NAME_SIMPLE_DISPLAY_TYPE,0,NULL,name,_countof(name));
        valid=!wcscmp(name,L"Valve Corp.") || !wcscmp(name,L"Valve Corporation");
    }
    wd.dwStateAction=WTD_STATEACTION_CLOSE; WinVerifyTrust(NULL,&policy,&wd);
    return valid;
}
struct Timing {
    HMODULE lib{};
    vr::IVRCompositor* compositor{};
    vr::IVRApplications* applications{};
    vr::IVRSystem* system{};
    DWORD serverPid{};
    decltype(&vr::VR_ShutdownInternal) shutdown{};
    ~Timing() { if (shutdown) shutdown(); if (lib) FreeLibrary(lib); }
    bool connect(vr::EVRApplicationType type) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
        if (snap == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W e{sizeof(e)};
        std::wstring server;
        if (Process32FirstW(snap,&e)) do {
            if (!_wcsicmp(e.szExeFile,L"vrserver.exe")) { serverPid=e.th32ProcessID; server=ImagePath(serverPid); break; }
        } while (Process32NextW(snap,&e));
        CloseHandle(snap);
        if (server.empty() && type!=vr::VRApplication_Utility) return false;
        auto path = server.empty() ? OpenVrPath() : std::filesystem::path(server).parent_path() / L"openvr_api.dll";
        // Only load the Valve loader validated with this interface version.
        HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
        if (file==INVALID_HANDLE_VALUE) return false;
        if (ValveSigned(path,file))
            lib=LoadLibraryExW(path.c_str(),NULL,LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
        CloseHandle(file);
        if (!lib) return false;
        auto init=(decltype(&vr::VR_InitInternal2))GetProcAddress(lib,"VR_InitInternal2");
        auto get=(decltype(&vr::VR_GetGenericInterface))GetProcAddress(lib,"VR_GetGenericInterface");
        auto end=(decltype(shutdown))GetProcAddress(lib,"VR_ShutdownInternal");
        if (!init || !get || !end) return false;
        vr::EVRInitError err;
        init(&err,type,nullptr);
        if(err!=vr::VRInitError_None) return false;
        shutdown=end;
        applications=(vr::IVRApplications*)get(vr::IVRApplications_Version,&err);
        if(type==vr::VRApplication_Utility) return applications!=nullptr;
        system=(vr::IVRSystem*)get(vr::IVRSystem_Version,&err);
        compositor=(vr::IVRCompositor*)get(vr::IVRCompositor_Version,&err);
        return system && compositor && !err;
    }
};

bool ClickPico(HWND window,POINT point) {
    HWND child=FindWindowExW(window,NULL,L"Chrome_RenderWidgetHostHWND",NULL);
    if(!child) child=window;
    MapWindowPoints(window,child,&point,1);
    LPARAM position=MAKELPARAM(point.x,point.y);
    return PostMessageW(child,WM_LBUTTONDOWN,MK_LBUTTON,position) &&
           PostMessageW(child,WM_LBUTTONUP,0,position);
}

bool CapturePicoWindow(HWND window,int width,int height,std::vector<uint32_t>& pixels) {
    using namespace Graphics::Capture;
    using namespace Graphics::DirectX;
    try {
        if(!GraphicsCaptureSession::IsSupported()) return false;
        winrt::com_ptr<ID3D11Device> device;
        winrt::com_ptr<ID3D11DeviceContext> context;
        winrt::check_hresult(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                             NULL,0,D3D11_SDK_VERSION,device.put(),NULL,context.put()));
        winrt::com_ptr<IInspectable> inspectable;
        winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(device.as<IDXGIDevice>().get(),inspectable.put()));
        auto captureDevice=inspectable.as<Direct3D11::IDirect3DDevice>();
        auto factory=winrt::get_activation_factory<GraphicsCaptureItem,IGraphicsCaptureItemInterop>();
        GraphicsCaptureItem item{nullptr};
        winrt::check_hresult(factory->CreateForWindow(window,winrt::guid_of<GraphicsCaptureItem>(),winrt::put_abi(item)));
        auto pool=Direct3D11CaptureFramePool::CreateFreeThreaded(captureDevice,DirectXPixelFormat::B8G8R8A8UIntNormalized,2,item.Size());
        auto session=pool.CreateCaptureSession(item);
        session.StartCapture();
        Direct3D11CaptureFrame frame{nullptr};
        for(int attempt=0;attempt<16 && !frame;attempt++){Sleep(50);frame=pool.TryGetNextFrame();}
        if(!frame) {session.Close();pool.Close();return false;}
        auto access=frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        winrt::com_ptr<ID3D11Texture2D> surface;
        winrt::check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D),surface.put_void()));
        RECT bounds{};
        if(FAILED(DwmGetWindowAttribute(window,DWMWA_EXTENDED_FRAME_BOUNDS,&bounds,sizeof(bounds)))) GetWindowRect(window,&bounds);
        POINT origin{};
        ClientToScreen(window,&origin);
        uint32_t x=std::max(0L,origin.x-bounds.left), y=std::max(0L,origin.y-bounds.top);
        D3D11_TEXTURE2D_DESC desc{};
        surface->GetDesc(&desc);
        if(x+width>desc.Width || y+height>desc.Height){session.Close();pool.Close();return false;}
        desc.Width=width;desc.Height=height;desc.Usage=D3D11_USAGE_STAGING;
        desc.BindFlags=0;desc.MiscFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        winrt::com_ptr<ID3D11Texture2D> output;
        winrt::check_hresult(device->CreateTexture2D(&desc,NULL,output.put()));
        D3D11_BOX area{x,y,0,x+width,y+height,1};
        context->CopySubresourceRegion(output.get(),0,0,0,0,surface.get(),0,&area);
        D3D11_MAPPED_SUBRESOURCE map{};
        winrt::check_hresult(context->Map(output.get(),0,D3D11_MAP_READ,0,&map));
        for(int row=0;row<height;row++) memcpy(pixels.data()+row*width,
            static_cast<const BYTE*>(map.pData)+row*map.RowPitch,width*sizeof(uint32_t));
        context->Unmap(output.get(),0);
        frame.Close();session.Close();pool.Close();
        return true;
    } catch(...) {return false;}
}
bool FindAndClickSetting(HWND window,Media::Ocr::OcrEngine const& ocr,bool expectedState,int& navigation,bool nativeMode) {
    RECT r; GetClientRect(window,&r);
    int w=r.right,h=r.bottom;
    if (w<400 || h<200 || w>4096 || h>4096) return false;
    BITMAPINFO info{}; info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
    void* bits=nullptr;
    HDC dc=CreateCompatibleDC(NULL);
    HBITMAP bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,NULL,0);
    if (!bitmap) { DeleteDC(dc); return false; }
    auto old=SelectObject(dc,bitmap);
    bool ok=PrintWindow(window,dc,PW_CLIENTONLY|2);
    GdiFlush();
    std::vector<uint32_t> pixels((uint32_t*)bits,(uint32_t*)bits+w*h);
    SelectObject(dc,old); DeleteObject(bitmap); DeleteDC(dc);
    bool blank=std::none_of(pixels.begin(),pixels.end(),[](uint32_t value){return (value&0xffffff)!=0;});
    if((!ok || blank) && !CapturePicoWindow(window,w,h,pixels)) {
        pse::Log(L"asw",L"switch.capture failed print=%d blank=%d",ok,blank);
        return false;
    }
    auto first=(uint8_t*)pixels.data();
    auto buffer=Security::Cryptography::CryptographicBuffer::CreateFromByteArray({first,first+pixels.size()*4});
    auto image=Graphics::Imaging::SoftwareBitmap::CreateCopyFromBuffer(buffer,Graphics::Imaging::BitmapPixelFormat::Bgra8,w,h);
    auto result=ocr.RecognizeAsync(image).get();
    POINT button{-1,-1},settingsTab{-1,-1},gameTab{-1,-1};
    for (auto const& line:result.Lines()) {
        std::wstring text(line.Text());
        text.erase(std::remove(text.begin(),text.end(),L' '),text.end());
        if(!line.Words().Size()) continue;
        auto firstWord=line.Words().GetAt(0).BoundingRect();
        auto lastWord=line.Words().GetAt(line.Words().Size()-1).BoundingRect();
        POINT center{LONG((firstWord.X+lastWord.X+lastWord.Width)/2),LONG(firstWord.Y+firstWord.Height/2)};
        if(center.x<w/4 && (text==L"设置" || text==L"0设置" || text==L"設定" || text==L"Settings")) settingsTab=center;
        if(center.y<h/4 && (text==L"游戏显示" || text==L"遊戲顯示" || text==L"GameDisplay")) gameTab=center;
        bool description=text.find(L"提高帧率表现")!=std::wstring::npos && text.find(L"降低渲染")!=std::wstring::npos;
        if(!description && text!=L"插帧" && text!=L"插幀" && text!=L"Frameinterpolation" && text!=L"FrameInterpolation") continue;
        auto box=line.Words().GetAt(0).BoundingRect();
        // The switch has a circular white thumb against a dark or blue track.
        for(int y=std::max(1,int(description ? box.Y-1.5*box.Height : box.Y)); y<std::min(h-1,int(box.Y+box.Height*(description?0.5:2.0))); ++y) {
            for(int x=w*2/3;x<w-1;) {
                auto white=[&](int col,int row){return (pixels[row*w+col]&0xffffff)==0xffffff;};
                if(!white(x,y)){++x;continue;}
                int left=x;
                while(x<w-1 && white(x,y)) ++x;
                int diameter=x-left, mid=(x+left)/2;
                if(diameter<10 || diameter>48 || y-diameter/3<0 || y+diameter/3>=h ||
                   !white(mid,y-diameter/3) || !white(mid,y+diameter/3)) continue;
                // Electron can retain the previous compositor surface behind another window.
                // Verify the shape in either orientation; read the live game setting for state.
                if(mid-diameter<0 || mid+diameter>=w) continue;
                auto leftColor=pixels[y*w+mid-diameter]&0xffffff;
                auto rightColor=pixels[y*w+mid+diameter]&0xffffff;
                bool blue=(leftColor&255)>180 && (leftColor>>16)<130;
                bool grey=(rightColor&255)>=50 && (rightColor&255)<200 && abs(int(rightColor&255)-int(rightColor>>16))<14;
                if(!blue && !grey) continue;
                button={mid,y};break;
            }
            if(button.x>=0)break;
        }
        break;
    }
    if((!nativeMode && !DriverUnlockEnabled()) || GameAsw()!=int(expectedState)) return false;
    pse::Log(L"asw",L"switch.scan width=%d height=%d settings=%d game=%d toggle=%d",
             w,h,settingsTab.x>=0,gameTab.x>=0,button.x>=0);
    if(button.x>=0) return ClickPico(window,button);
    if(!(navigation&1) && settingsTab.x>=0 && gameTab.x<0) {
        if(ClickPico(window,settingsTab)) navigation|=1;
    } else if(!(navigation&2) && gameTab.x>=0) {
        if(ClickPico(window,gameTab)) navigation|=2;
    }
    return false;
}

// 10.6.7 简体中文客户端标题为 PICO互联LE。保留进程名、窗口类和开关状态校验。
static bool IsPicoTitle(const wchar_t* title) {
    std::wstring text(title);
    text.erase(std::remove(text.begin(),text.end(),L' '),text.end());
    for(auto known:{L"PICOConnect",L"PICOConnectLE",L"PICO互联",L"PICO互联LE",L"PICO互聯",L"PICO互聯LE"})
        if(!_wcsicmp(text.c_str(),known)) return true;
    return false;
}

bool ClickSetting(Media::Ocr::OcrEngine const& ocr,bool expectedState,bool nativeMode=false) {
    struct PicoWindow { HWND handle; LONG area; } choice{};
    EnumWindows([](HWND hwnd,LPARAM data)->BOOL {
        wchar_t title[40]{}, cls[40]{};
        GetWindowTextW(hwnd,title,_countof(title));
        GetClassNameW(hwnd,cls,_countof(cls));
        if(wcscmp(cls,L"Chrome_WidgetWin_1") || !IsPicoTitle(title)) return TRUE;
        DWORD pid=0;GetWindowThreadProcessId(hwnd,&pid);
        if(_wcsicmp(std::filesystem::path(ImagePath(pid)).filename().c_str(),L"PICO Connect.exe")) return TRUE;
        RECT size{};GetClientRect(hwnd,&size);
        LONG score=IsWindowVisible(hwnd) && !IsIconic(hwnd)?size.right*size.bottom:1;
        auto& best=*reinterpret_cast<PicoWindow*>(data);
        if(score>best.area) best={hwnd,score};
        return TRUE;
    },reinterpret_cast<LPARAM>(&choice));
    HWND window=choice.handle;
    if(!window || !ocr) {
        pse::Log(L"asw",L"switch.unavailable window=%d ocr=%d",window!=nullptr,ocr!=nullptr);
        return false;
    }
    DWORD pid=0;
    GetWindowThreadProcessId(window,&pid);
    if(_wcsicmp(std::filesystem::path(ImagePath(pid)).filename().c_str(),L"PICO Connect.exe")) return false;
    struct WindowState {
        HWND window;
        int restore;
        HWND previous;
        ~WindowState(){
            if(restore<0) return;
            if(GetForegroundWindow()==window && previous && previous!=window) SetForegroundWindow(previous);
            ShowWindowAsync(window,restore);
        }
    } state{window,IsIconic(window)?SW_SHOWMINNOACTIVE:!IsWindowVisible(window)?SW_HIDE:-1,GetForegroundWindow()};
    if(state.restore>=0) {
        if(!ShowWindowAsync(window,SW_RESTORE)) return false;
        SetForegroundWindow(window);
        Sleep(1000);
    }
    int navigation=0;
    for(int attempt=0;attempt<3;++attempt) {
        int before=navigation;
        if(FindAndClickSetting(window,ocr,expectedState,navigation,nativeMode)) {
            if(state.restore>=0) {
                for(int wait=0;wait<10 && GameAsw()==int(expectedState);++wait) Sleep(80);
            }
            return true;
        }
        if(before==navigation) return false;
        Sleep(450);
    }
    return false;
}
using Microsoft::WRL::ComPtr;
struct Bstr {
    BSTR value;
    explicit Bstr(const wchar_t* text):value(SysAllocString(text)){}
    ~Bstr(){SysFreeString(value);}
    operator BSTR() const {return value;}
    VARIANT variant() const { VARIANT v{};v.vt=VT_BSTR;v.bstrVal=value;return v; }
};

std::wstring CurrentSid() {
    HANDLE token=NULL;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)) return {};
    DWORD size=0;
    GetTokenInformation(token,TokenUser,NULL,0,&size);
    std::vector<BYTE> data(size);
    bool read=size && GetTokenInformation(token,TokenUser,data.data(),size,&size);
    CloseHandle(token);
    LPWSTR sid=nullptr;
    if(!read || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid,&sid)) return {};
    std::wstring result(sid);
    LocalFree(sid);
    return result;
}

bool TaskFolder(ComPtr<ITaskService>& service, ComPtr<ITaskFolder>& folder) {
    VARIANT empty{};
    return SUCCEEDED(CoCreateInstance(CLSID_TaskScheduler,NULL,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&service))) &&
           SUCCEEDED(service->Connect(empty,empty,empty,empty)) && SUCCEEDED(service->GetFolder(Bstr(L"\\"),&folder));
}

bool RequestPicoSwitch(bool current) {
    auto sid=CurrentSid();
    if(sid.empty()) return false;
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> folder;
    ComPtr<IRegisteredTask> task;
    ComPtr<IRunningTask> instance;
    Bstr name((L"PicoStreamingEnhance Adaptive ASW "+sid).c_str()), argument(current?L"1":L"0");
    return TaskFolder(service,folder) && SUCCEEDED(folder->GetTask(name,&task)) &&
           SUCCEEDED(task->Run(argument.variant(),&instance));
}

std::filesystem::path RelayDirectory() {
    PWSTR programFiles=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles,0,NULL,&programFiles))) return {};
    // 已注册时沿用清单位置，SteamVR 会按相同 app_key 更新面板路径和显示名称。
    auto base=std::filesystem::path(programFiles);
    auto path=base/L"PicoStreamingEnhance";
    if(!std::filesystem::exists(path/L"AdaptiveASW.vrmanifest") &&
        std::filesystem::exists(base/L"PicoStreamingSet"/L"AdaptiveASW.vrmanifest"))
        path=base/L"PicoStreamingSet";
    CoTaskMemFree(programFiles);
    return path;
}
bool ConfigurePicoRelay(bool enabled,const std::filesystem::path& source) {
    auto sid=CurrentSid();
    if(sid.empty()) return false;
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> folder;
    if(!TaskFolder(service,folder)) return false;
    Bstr name((L"PicoStreamingEnhance Adaptive ASW "+sid).c_str());
    if(!enabled) {
        HRESULT removed=folder->DeleteTask(name,0);
        return SUCCEEDED(removed) || removed==HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    auto directory=RelayDirectory();
    if(directory.empty()) return false;
    std::filesystem::create_directories(directory);
    auto target=directory/L"AswRelay.exe";
    auto temporary=directory/(L"AswRelay-"+std::to_wstring(GetCurrentProcessId())+L".tmp");
    if(!CopyFileW(source.c_str(),temporary.c_str(),FALSE)) return false;
    if(!MoveFileExW(temporary.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
        DeleteFileW(temporary.c_str());
        return false;
    }

    ComPtr<ITaskDefinition> definition;
    ComPtr<IPrincipal> principal;
    ComPtr<ITaskSettings> settings;
    ComPtr<IActionCollection> actions;
    ComPtr<IAction> action;
    ComPtr<IExecAction> exec;
    ComPtr<IRegisteredTask> registered;
    Bstr user(sid.c_str());
    VARIANT empty{};
    std::wstring acl=L"O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;GRGX;;;"+sid+L")";
    Bstr permissions(acl.c_str());
    return SUCCEEDED(service->NewTask(0,&definition)) &&
           SUCCEEDED(definition->get_Principal(&principal)) &&
           SUCCEEDED(principal->put_UserId(user)) &&
           SUCCEEDED(principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN)) &&
           SUCCEEDED(principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST)) &&
           SUCCEEDED(definition->get_Settings(&settings)) &&
           SUCCEEDED(settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE)) &&
           SUCCEEDED(settings->put_StopIfGoingOnBatteries(VARIANT_FALSE)) &&
           SUCCEEDED(settings->put_ExecutionTimeLimit(Bstr(L"PT15S"))) &&
           SUCCEEDED(settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW)) &&
           SUCCEEDED(definition->get_Actions(&actions)) &&
           SUCCEEDED(actions->Create(TASK_ACTION_EXEC,&action)) && SUCCEEDED(action.As(&exec)) &&
           SUCCEEDED(exec->put_Path(Bstr(target.c_str()))) &&
           SUCCEEDED(exec->put_WorkingDirectory(Bstr(directory.c_str()))) &&
           SUCCEEDED(exec->put_Arguments(Bstr(L"--toggle-adaptive-asw $(Arg0)"))) &&
           SUCCEEDED(folder->RegisterTaskDefinition(name,definition.Get(),TASK_CREATE_OR_UPDATE|TASK_DONT_ADD_PRINCIPAL_ACE,
                                                     user.variant(),empty,TASK_LOGON_INTERACTIVE_TOKEN,
                                                     permissions.variant(),&registered));
}
double GameFrameRate(uint32_t pid,const vr::Compositor_CumulativeStats& last,
                     const vr::Compositor_CumulativeStats& current,ULONGLONG elapsed) {
    if(!pid || current.m_nPid!=pid || last.m_nPid!=pid || !elapsed || elapsed>=2500 ||
       current.m_nNumFrameSubmits<=last.m_nNumFrameSubmits) return 0;
    return 1000.0*(current.m_nNumFrameSubmits-last.m_nNumFrameSubmits)/elapsed;
}

bool ShouldSwitchAsw(bool on,double fps,const AswSettings& settings) {
    return fps>0 && (on ? fps>settings.exitFps : fps<settings.enterFps);
}

int RunSession(HANDLE stop) {
    Timing vr;
    if(!vr.connect(vr::VRApplication_Background)) {
        Report("无法连接 SteamVR"); return 1;
    }
    HANDLE server=OpenProcess(SYNCHRONIZE,FALSE,vr.serverPid);
    if(!server) { Report("无法监控 SteamVR 会话"); return 1; }
    struct CloseServer { HANDLE handle; ~CloseServer(){ CloseHandle(handle); } } close{server};
    auto ocr=Media::Ocr::OcrEngine::TryCreateFromLanguage(Globalization::Language(L"zh-CN"));
    if(!ocr) ocr=Media::Ocr::OcrEngine::TryCreateFromUserProfileLanguages();
    auto changeAsw=[&](int expected) {
        int actual=GameAsw();
        pse::Log(L"asw",L"switch.request current=%d expected=%d target=%d",actual,expected,1-expected);
        if(actual!=expected) return actual==1-expected;
        auto awaitChange=[&] {
            for(int n=0;GameAsw()==expected && n<55;n++) Sleep(100);
            return GameAsw()==1-expected;
        };
        bool clicked=ClickSetting(ocr,expected);
        bool confirmed=clicked && awaitChange();
        pse::Log(L"asw",L"switch.direct clicked=%d confirmed=%d",clicked,confirmed);
        if(confirmed) return true;
        actual=GameAsw();
        if(actual!=expected) return actual==1-expected;
        bool dispatched=RequestPicoSwitch(expected);
        confirmed=dispatched && awaitChange();
        pse::Log(L"asw",L"switch.relay dispatched=%d confirmed=%d",dispatched,confirmed);
        return confirmed;
    };

    ULONGLONG since=0,cooldown=0,lastSample=0,retryPreparation=0;
    uint32_t scene=0,preparedScene=0;
    bool restoreAsw=false;
    AswSettings previous{};
    int prior=-1;
    vr::Compositor_CumulativeStats lastStats{};
    HANDLE events[]={server,stop};
    while(WaitForMultipleObjects(_countof(events),events,FALSE,1000)==WAIT_TIMEOUT) {
        auto settings=LoadAsw();
        if(!DriverUnlockEnabled()) break;
        auto now=GetTickCount64();
        auto pid=vr.compositor->GetCurrentSceneFocusProcess();
        char driver[64]{};
        vr.system->GetStringTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd,
                                                  vr::Prop_TrackingSystemName_String,driver,sizeof(driver));
        if(!vr.system->IsTrackedDeviceConnected(vr::k_unTrackedDeviceIndex_Hmd) || !strstr(driver,"pico")) {
            preparedScene=0;
            since=cooldown=lastSample=retryPreparation=0;
            Report("等待 PICO 头显");
            continue;
        }
        vr::Compositor_CumulativeStats stats{};
        vr.compositor->GetCumulativeStats(&stats,sizeof(stats));
        auto sampleStart=lastSample;
        double fps=sampleStart ? GameFrameRate(pid,lastStats,stats,now-sampleStart) : 0;
        lastStats=stats;
        lastSample=now;
        if(!restoreAsw && !fps) {
            since=0;
            Report("等待新的游戏帧");
            continue;
        }
        int on=GameAsw();
        if(on<0) { since=0;Report("等待读取 PICO 游戏设置");continue; }
        if(preparedScene!=pid || restoreAsw) {
            since=0;
            if(now<retryPreparation) continue;
            if(!restoreAsw && on==1) {
                Report("正在为本次串流解除插帧半速限制");
                if(!changeAsw(1)) {
                    Report("未能刷新插帧设置，请恢复 PICO 互联窗口");
                    retryPreparation=GetTickCount64()+12000;
                    continue;
                }
                restoreAsw=true;
            }
            if(restoreAsw) {
                if(!changeAsw(0)) {
                    Report("等待重新开启 PICO 插帧");
                    retryPreparation=GetTickCount64()+3000;
                    continue;
                }
                restoreAsw=false;
                on=1;
            }
            preparedScene=pid;
            lastSample=0;
            Report(on?"本次串流的插帧设置已刷新":"PICO 插帧当前关闭");
            continue;
        }
        if(!settings.enabled || !ValidAsw(settings)) {
            since=0;
            previous.enabled=false;
            Report(on?"帧率解锁已启用 · PICO 插帧已开启":"帧率解锁已启用 · PICO 插帧未开启");
            continue;
        }
        bool sameRule=pid==scene && on==prior && previous.enabled && settings.enterFps==previous.enterFps &&
                      settings.exitFps==previous.exitFps && settings.holdSeconds==previous.holdSeconds;
        if(!sameRule) {
            pse::Log(L"asw",L"rule.reset on=%d enter=%d exit=%d hold_s=%d scene_changed=%d",
                on,settings.enterFps,settings.exitFps,settings.holdSeconds,pid!=scene);
            since=0;
        }
        scene=pid;prior=on;previous=settings;
        bool change=ShouldSwitchAsw(on!=0,fps,settings);
        if(!change) since=0;
        else if(!since) since=sameRule ? sampleStart : now;

        char message[200];
        if(since) {
            sprintf_s(message,"PICO 插帧%s · 游戏 %.1f FPS · %s %d FPS 已 %.1f / %d 秒",
                      on?"开启":"关闭",fps,on?"高于":"低于",on?settings.exitFps:settings.enterFps,
                      (now-since)/1000.0,settings.holdSeconds);
        } else {
            sprintf_s(message,"PICO 插帧%s · 游戏 %.1f FPS · %s %d FPS 时%s",
                      on?"开启":"关闭",fps,on?"高于":"低于",on?settings.exitFps:settings.enterFps,on?"关闭":"开启");
        }
        Report(message,true,since!=0);
        if(!since || now<cooldown || now-since<1000ULL*settings.holdSeconds) continue;
        pse::Log(L"asw",L"rule.trigger on=%d fps=%.2f elapsed_ms=%llu hold_s=%d",
            on,fps,now-since,settings.holdSeconds);
        if(!changeAsw(on)) Report("未能确认 PICO 插帧切换，等待重试");
        else Report(on?"已关闭 PICO 插帧，游戏帧率取决于实际渲染性能":"已开启 PICO 原生插帧");
        since=lastSample=0;
        cooldown=GetTickCount64()+1000ULL*settings.holdSeconds;
    }
    Report("等待下一次 SteamVR 会话");
    return 0;
}
}

bool DriverUnlockEnabled() {
    return GetPrivateProfileIntW(L"Fps",L"ExperimentalDriverUnlock",0,IniPath)==1;
}

AswSettings LoadAsw() {
    auto read=[](const wchar_t* name,int fallback){return int(GetPrivateProfileIntW(L"AdaptiveASW",name,fallback,IniPath));};
    int enter=read(L"EnterFPS",45);
    int exit=read(L"ExitFPS",enter==45?45:90);
    // The old default used 90 FPS of estimated render headroom. Migrate that
    // pair to the new default and preserve explicit presets saved by this UI.
    if(read(L"RulesVersion",1)<2 && enter==45 && exit==90) exit=45;
    return {DriverUnlockEnabled() && read(L"Enabled",0)==1,enter,exit,read(L"HoldSeconds",4)};
}

bool ValidAsw(const AswSettings& s) {
    return s.enterFps>=10 && s.exitFps>=s.enterFps && s.exitFps<=240 && s.holdSeconds>=1 && s.holdSeconds<=60;
}

std::string AdaptiveAswStatus() {
    if(!DriverUnlockEnabled()) return "帧率解锁已关闭";
    Status state{};
    DWORD size=sizeof(state);
    if(RegGetValueW(HKEY_CURRENT_USER,StatusKey,L"Status",RRF_RT_REG_BINARY,NULL,&state,&size)==ERROR_SUCCESS &&
       size==sizeof(state) && state.updated && GetTickCount64()-state.updated<15000) {
        state.text[sizeof(state.text)-1]=0;
        std::string safe=state.text;
        safe.erase(std::remove_if(safe.begin(),safe.end(),[](unsigned char c){return c<32 || c==34 || c==92;}),safe.end());
        return safe;
    }
    return "等待 SteamVR 自动启动插帧控制";
}

static std::filesystem::path SelfPath() {
    wchar_t executable[32768];
    DWORD length=GetModuleFileNameW(NULL,executable,_countof(executable));
    return length && length<_countof(executable) ? std::filesystem::path(executable) : std::filesystem::path{};
}

bool ApplyAdaptiveAswRegistration(bool enabled) {
    try {
        Timing vr;
        if(!vr.connect(vr::VRApplication_Utility)) return !enabled;
        auto directory=RelayDirectory();
        if(directory.empty()) return false;
        auto path=winrt::to_string((directory/L"AdaptiveASW.vrmanifest").native());
        if(!enabled) {
            if(vr.applications->IsApplicationInstalled(AppKey)) {
                vr.applications->SetApplicationAutoLaunch(AppKey,false);
                vr.applications->RemoveApplicationManifest(path.c_str());
            }
            return true;
        }
        if(vr.applications->AddApplicationManifest(path.c_str())!=vr::VRApplicationError_None) return false;
        if(vr.applications->SetApplicationAutoLaunch(AppKey,true)!=vr::VRApplicationError_None) return false;
        if(vr.serverPid && (!vr.applications->GetApplicationProcessId(AppKey) ||
                           vr.applications->GetApplicationProcessId(AppKey)==GetCurrentProcessId()))
            vr.applications->LaunchApplication(AppKey);
        return true;
    } catch(...) { return false; }
}

static bool RegisterAdaptiveAswImpl(bool enabled) {
    if(!enabled) {
        HANDLE stop=OpenEventW(EVENT_MODIFY_STATE,FALSE,StopEvent);
        if(stop){SetEvent(stop);CloseHandle(stop);}
    }
    try {
        auto executable=SelfPath();
        if(executable.empty()) return false;
        if(enabled) {
            auto directory=RelayDirectory();
            if(directory.empty()) return false;
            std::filesystem::create_directories(directory);
            auto manifest=directory/L"AdaptiveASW.vrmanifest";
            auto data=Data::Json::JsonObject::Parse(LR"({"source":"builtin","applications":[{"app_key":"pico.streaming.set.adaptive_asw","launch_type":"binary","arguments":"--adaptive-asw","is_dashboard_overlay":true,"strings":{"en_us":{"name":"PicoStreamingEnhance Adaptive ASW"}}}]})");
            data.GetNamedArray(L"applications").GetObjectAt(0).SetNamedValue(
                L"binary_path_windows",Data::Json::JsonValue::CreateStringValue(executable.native()));
            std::ofstream file(manifest,std::ios::binary|std::ios::trunc);
            file<<winrt::to_string(data.Stringify());
            file.close();
            if(!file) return false;
        }
        HANDLE selfToken=NULL;
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&selfToken)) return false;
        TOKEN_ELEVATION elevation{};
        DWORD size=0;
        bool queried=GetTokenInformation(selfToken,TokenElevation,&elevation,sizeof(elevation),&size);
        CloseHandle(selfToken);
        if(!queried) return false;
        if(!elevation.TokenIsElevated) return ApplyAdaptiveAswRegistration(enabled);
        bool relayReady=ConfigurePicoRelay(enabled,executable);
        pse::Log(L"asw",L"registration.relay enable=%d ok=%d",enabled,relayReady);

        // SteamVR belongs to the interactive desktop user. Load its runtime there.
        DWORD shellPid=0;
        GetWindowThreadProcessId(GetShellWindow(),&shellPid);
        HANDLE shell=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,shellPid);
        if(!shell) return false;
        HANDLE token=NULL;
        bool tokenOpened=OpenProcessToken(shell,TOKEN_QUERY|TOKEN_DUPLICATE|TOKEN_ASSIGN_PRIMARY,&token);
        CloseHandle(shell);
        if(!tokenOpened) return false;
        HANDLE primary=NULL;
        bool duplicated=DuplicateTokenEx(token,MAXIMUM_ALLOWED,NULL,SecurityImpersonation,TokenPrimary,&primary);
        CloseHandle(token);
        if(!duplicated) return false;
        auto command=L"\""+executable.native()+L"\" "+
                     (enabled?L"--apply-adaptive-asw-registration":L"--remove-adaptive-asw-registration");
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION child{};
        BOOL launched=CreateProcessWithTokenW(primary,LOGON_WITH_PROFILE,executable.c_str(),command.data(),
                                             CREATE_NO_WINDOW,NULL,NULL,&startup,&child);
        CloseHandle(primary);
        if(!launched) return false;
        CloseHandle(child.hThread);
        DWORD exitCode=1;
        if(WaitForSingleObject(child.hProcess,4000)==WAIT_OBJECT_0) GetExitCodeProcess(child.hProcess,&exitCode);
        CloseHandle(child.hProcess);
        return exitCode==0 && relayReady;
    } catch(...) { return false; }
}
bool RegisterAdaptiveAsw(bool enabled) {
    pse::Log(L"asw",L"registration.begin enable=%d",enabled);
    bool ok=RegisterAdaptiveAswImpl(enabled);
    pse::Log(L"asw",L"registration.done enable=%d ok=%d",enabled,ok);
    return ok;
}
int RunAdaptiveAsw() {
    pse::Log(L"asw",L"session.start");
    HANDLE exclusive=CreateMutexW(NULL,FALSE,L"Local\\PicoStreamingSet.AdaptiveASW");
    if(!exclusive) {pse::Log(L"asw",L"mutex.error code=%lu",GetLastError());return 1;}
    if(GetLastError()==ERROR_ALREADY_EXISTS){CloseHandle(exclusive);pse::Log(L"asw",L"session.duplicate");return 0;}
    HANDLE stop=CreateEventW(NULL,TRUE,FALSE,StopEvent);
    int code=0;
    bool unlocked=DriverUnlockEnabled();
    pse::Log(L"asw",L"session.init stop_event=%d unlocked=%d",stop!=nullptr,unlocked);
    if(stop && unlocked) try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try { code=RunSession(stop); }
        catch(...) { Report("插帧控制暂停，请重新连接 PICO 和 SteamVR");code=1; }
        winrt::uninit_apartment();
    } catch(...) { code=1; }
    if(stop) CloseHandle(stop);
    CloseHandle(exclusive);
    pse::Log(L"asw",L"session.exit code=%d",code);
    return code;
}
static int TogglePicoAswImpl(bool expected,bool nativeMode) {
    if(!nativeMode && !DriverUnlockEnabled()) return 1;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        auto ocr=Media::Ocr::OcrEngine::TryCreateFromLanguage(Globalization::Language(L"zh-CN"));
        if(!ocr) ocr=Media::Ocr::OcrEngine::TryCreateFromUserProfileLanguages();
        int current=GameAsw();
        pse::Log(L"asw",L"toggle.read current=%d expected=%d native=%d",current,expected,nativeMode);
        if(nativeMode && current==0) return 0;
        bool clicked=current==int(expected) && ClickSetting(ocr,expected,nativeMode);
        if(clicked) for(int i=0;i<20 && GameAsw()==int(expected);i++) Sleep(100);
        return clicked && GameAsw()==int(!expected) ? 0 : 1;
    } catch(...) { return 1; }
}
int TogglePicoAsw(bool expected,bool nativeMode) {
    int code=TogglePicoAswImpl(expected,nativeMode);
    pse::Log(L"asw",L"toggle.done expected=%d native=%d code=%d",expected,nativeMode,code);
    return code;
}
