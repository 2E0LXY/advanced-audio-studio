#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <array>
#include <string>
#include "dsp.h"
namespace {
aas::Equalizer eq;
constexpr int kSliderBase=1000;
constexpr int kEnable=2000;
constexpr int kStatus=2002;
std::array<HWND,aas::kBands> tracks{};
HWND status{};
LRESULT CALLBACK windowProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
        case WM_CREATE: {
            InitCommonControls();
            CreateWindowW(L"BUTTON",L"Enable EQ",WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX,16,10,150,25,hwnd,(HMENU)kEnable,nullptr,nullptr);
            SendDlgItemMessageW(hwnd,kEnable,BM_SETCHECK,BST_CHECKED,0);
            CreateWindowW(L"STATIC",L"31-band graphic equaliser | -12 to +12 dB",WS_CHILD|WS_VISIBLE,16,44,600,24,hwnd,nullptr,nullptr,nullptr);
            for(int i=0;i<static_cast<int>(aas::kBands);++i) {
                const int col=i%16,row=i/16;
                tracks[i]=CreateWindowW(TRACKBAR_CLASSW,L"",WS_CHILD|WS_VISIBLE|TBS_VERT|TBS_NOTICKS,16+col*51,80+row*250,45,185,hwnd,(HMENU)(kSliderBase+i),nullptr,nullptr);
                SendMessageW(tracks[i],TBM_SETRANGE,TRUE,MAKELPARAM(0,24));
                SendMessageW(tracks[i],TBM_SETPOS,TRUE,12);
                const auto label=std::to_wstring(static_cast<int>(aas::kFrequencies[i]));
                CreateWindowW(L"STATIC",label.c_str(),WS_CHILD|WS_VISIBLE|SS_CENTER,16+col*51,265+row*250,45,22,hwnd,nullptr,nullptr,nullptr);
            }
            status=CreateWindowW(L"STATIC",L"Offline DSP editor preview: system-wide microphone and speaker routing not yet installed.",WS_CHILD|WS_VISIBLE,16,615,850,28,hwnd,(HMENU)kStatus,nullptr,nullptr);
            return 0;
        }
        case WM_COMMAND:
            if(LOWORD(wp)==kEnable) {eq.setEnabled(SendDlgItemMessageW(hwnd,kEnable,BM_GETCHECK,0,0)==BST_CHECKED); return 0;}
            break;
        case WM_HSCROLL:
        case WM_VSCROLL: {
            const auto track=reinterpret_cast<HWND>(lp);
            for(std::size_t i=0;i<tracks.size();++i) if(tracks[i]==track) {
                eq.setBand(i,12.0-static_cast<double>(SendMessageW(track,TBM_GETPOS,0,0)));
                return 0;
            }
            break;
        }
        case WM_DESTROY:PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE, PWSTR,int show) {
    eq.configure(48000,2);
    WNDCLASSW wc{}; wc.lpfnWndProc=windowProc;wc.hInstance=instance;wc.lpszClassName=L"AdvancedAudioStudioWindow";wc.hCursor=LoadCursor(nullptr,IDC_ARROW);wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
    if(!RegisterClassW(&wc)) return 1;
    auto hwnd=CreateWindowExW(0,wc.lpszClassName,L"Advanced Audio Studio - DSP preview 0.1",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,870,710,nullptr,nullptr,instance,nullptr);
    if(!hwnd)return 2;
    ShowWindow(hwnd,show);MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}return static_cast<int>(msg.wParam);
}