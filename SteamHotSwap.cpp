#include "SteamHotSwap.h"
#include <cwchar>
#include <thread>
#include <chrono>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

namespace {

    enum : UINT { TIMER_HOTSWAP = 1 };

    struct WatcherState {
        SteamClient::HotSwapConfig cfg{};
        bool pendingAttach = false;
        bool pendingDetach = false;
    };

    void RunArrivalWorkflow(wchar_t letter, SteamClient::HotSwapConfig cfg) {
        std::thread([letter, cfg]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(cfg.arrivalDebounceMs));

            wchar_t activeLetter = static_cast<wchar_t>(towupper(letter));
            const wchar_t target = static_cast<wchar_t>(towupper(cfg.targetLetter));

            if (activeLetter != target) {
                if (!SteamClient::MatchesSteamCartridgeRule(activeLetter, cfg)) return;
                if (!SteamClient::RemapVolumeToTarget(activeLetter, cfg)) return;
                activeLetter = target;
            }

            const fs::path root = fs::path(std::wstring(1, activeLetter) + L":") / cfg.libraryFolderName;
            std::error_code ec;
            if (fs::is_directory(root / L"steamapps", ec)) {
                SteamClient::NewLibrary(root);
                SteamClient::RefreshLibraryUI();
            }
        }).detach();
    }

    LRESULT CALLBACK HotSwapWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* state = reinterpret_cast<WatcherState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }

        if (msg == WM_DEVICECHANGE && lParam != 0 && state) {
            auto* hdr = reinterpret_cast<DEV_BROADCAST_HDR*>(lParam);
            if (hdr->dbch_devicetype == DBT_DEVTYP_VOLUME) {
                auto* vol = reinterpret_cast<DEV_BROADCAST_VOLUME*>(lParam);
                for (int i = 0; i < 26; ++i) {
                    if ((vol->dbcv_unitmask & (1u << i)) == 0) continue;
                    const wchar_t letter = static_cast<wchar_t>(L'A' + i);
                    const wchar_t target = static_cast<wchar_t>(towupper(state->cfg.targetLetter));

                    if (wParam == DBT_DEVICEARRIVAL) {
                        if (letter == target || SteamClient::MatchesSteamCartridgeRule(letter, state->cfg)) {
                            state->pendingAttach = true;
                            state->pendingDetach = false;
                            SetTimer(hwnd, TIMER_HOTSWAP, state->cfg.arrivalDebounceMs, nullptr);
                            RunArrivalWorkflow(letter, state->cfg);
                        }
                    } else if (wParam == DBT_DEVICEREMOVECOMPLETE && letter == target) {
                        state->pendingDetach = true;
                        state->pendingAttach = false;
                        SetTimer(hwnd, TIMER_HOTSWAP, state->cfg.removalDebounceMs, nullptr);
                    }
                }
            }
            return TRUE;
        }

        if (msg == WM_TIMER && wParam == TIMER_HOTSWAP && state) {
            KillTimer(hwnd, TIMER_HOTSWAP);
            if (state->pendingDetach) {
                state->pendingDetach = false;
                const fs::path root = fs::path(std::wstring(1, state->cfg.targetLetter) + L":") / state->cfg.libraryFolderName;
                SteamClient::SetLibraryOnline(root, false);
                SteamClient::RefreshLibraryUI();
            }
            state->pendingAttach = false;
            return 0;
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SteamClient::HotSwapConfig cfg{};

    int argc = 0;
    PWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 3 && wcscmp(argv[1], L"--format") == 0) {
        const std::wstring guid = argv[2];
        const std::wstring label = (argc >= 4) ? argv[3] : cfg.defaultLabel;
        const bool ok = SteamClient::ProvisionNewHotSwapDrive(guid, label, cfg);
        LocalFree(argv);
        return ok ? 0 : 1;
    }
    if (argv) LocalFree(argv);

    WatcherState state{ cfg };
    const wchar_t* kClass = L"SteamHotSwapMsgClass";
    WNDCLASSW wc{};
    wc.lpfnWndProc = HotSwapWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kClass;
    if (!RegisterClassW(&wc)) return 1;

    HWND hwnd = CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInstance, &state);
    if (!hwnd) return 1;

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
