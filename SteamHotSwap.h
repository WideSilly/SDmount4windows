#pragma once

#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <vds.h>
#include <initguid.h>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace SteamClient {

    // Provided by your client build: adopts an existing SteamLibrary or provisions a new one,
    // registers games, and queues update checks.
    bool NewLibrary(const fs::path& libraryRoot);
    void SetLibraryOnline(const fs::path& libraryRoot, bool online);
    void RefreshLibraryUI();

    struct HotSwapConfig {
        wchar_t targetLetter = L'S';
        std::wstring libraryFolderName = L"SteamLibrary";
        std::wstring defaultLabel = L"STEAM_S";
        UINT arrivalDebounceMs = 1500;
        UINT removalDebounceMs = 500;
    };

    inline bool IsSystemVolumeGuid(const std::wstring& volumeGuid) {
        wchar_t sysDir[MAX_PATH]{};
        wchar_t sysGuid[MAX_PATH]{};
        if (!GetSystemDirectoryW(sysDir, MAX_PATH)) return false;
        const std::wstring sysRoot = std::wstring(sysDir, 2) + L"\\";
        return GetVolumeNameForVolumeMountPointW(sysRoot.c_str(), sysGuid, MAX_PATH) &&
               _wcsicmp(volumeGuid.c_str(), sysGuid) == 0;
    }

    inline bool MatchesSteamCartridgeRule(wchar_t letter, const HotSwapConfig& cfg) {
        const fs::path vdf = fs::path(std::wstring(1, letter) + L":") / cfg.libraryFolderName / L"libraryfolder.vdf";
        std::error_code ec;
        if (!fs::is_regular_file(vdf, ec)) return false;

        std::ifstream in(vdf);
        std::string line;
        while (std::getline(in, line)) {
            if (line.find("\"libraryfolder\"") != std::string::npos) return true;
        }
        return false;
    }

    inline bool MountVolumeToLetter(const std::wstring& volumeGuid, wchar_t letter) {
        const std::wstring root = std::wstring(1, letter) + L":\\";
        DeleteVolumeMountPointW(root.c_str());
        return SetVolumeMountPointW(root.c_str(), volumeGuid.c_str()) != FALSE;
    }

    inline bool RemapVolumeToTarget(wchar_t currentLetter, const HotSwapConfig& cfg) {
        const wchar_t target = static_cast<wchar_t>(towupper(cfg.targetLetter));
        if (static_cast<wchar_t>(towupper(currentLetter)) == target) return true;

        const std::wstring currentRoot = std::wstring(1, currentLetter) + L":\\";
        const std::wstring targetRoot = std::wstring(1, target) + L":\\";
        wchar_t guid[MAX_PATH]{};

        if (!GetVolumeNameForVolumeMountPointW(currentRoot.c_str(), guid, MAX_PATH)) return false;
        if (!DeleteVolumeMountPointW(currentRoot.c_str())) return false;

        if (!SetVolumeMountPointW(targetRoot.c_str(), guid)) {
            SetVolumeMountPointW(currentRoot.c_str(), guid);
            return false;
        }
        return true;
    }

    inline bool FormatVolumeNtfsQuick(IVdsVolume* volume, const wchar_t* label) {
        if (!volume) return false;

        IVdsVolumeMF* mf = nullptr;
        if (FAILED(volume->QueryInterface(IID_IVdsVolumeMF, reinterpret_cast<void**>(&mf))) || !mf) {
            return false;
        }

        VDS_ASYNC_OUTPUT out{};
        IVdsAsync* async = nullptr;
        HRESULT hr = mf->Format(
            const_cast<LPWSTR>(L"NTFS"), nullptr, 0,
            const_cast<LPWSTR>(label), TRUE, FALSE, FALSE, &async
        );

        if (SUCCEEDED(hr) && async) {
            HRESULT asyncHr = S_OK;
            hr = async->Wait(&asyncHr, &out);
            async->Release();
            if (SUCCEEDED(hr)) hr = asyncHr;
        }

        mf->Release();
        return SUCCEEDED(hr);
    }

    // Resolves targetVolume by matching IVdsVolumeMF::GetAccessPaths against volumeGuid,
    // formats NTFS, binds to cfg.targetLetter, and runs NewLibrary(S:\).
    inline bool ProvisionNewHotSwapDrive(const std::wstring& volumeGuid,
                                         const std::wstring& label,
                                         const HotSwapConfig& cfg) {
        if (volumeGuid.empty() || IsSystemVolumeGuid(volumeGuid)) return false;

        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return false;

        IVdsServiceLoader* loader = nullptr;
        IVdsService* service = nullptr;
        IVdsVolume* targetVolume = nullptr; // Wire provider/pack/volume lookup for volumeGuid

        HRESULT hr = CoCreateInstance(
            CLSID_VdsLoader, nullptr, CLSCTX_LOCAL_SERVER,
            IID_IVdsServiceLoader, reinterpret_cast<void**>(&loader)
        );
        if (SUCCEEDED(hr)) {
            hr = loader->LoadService(nullptr, &service);
            loader->Release();
        }
        if (SUCCEEDED(hr) && service) {
            hr = service->WaitForServiceReady();
        }

        bool ok = false;
        if (SUCCEEDED(hr) && targetVolume) {
            ok = FormatVolumeNtfsQuick(targetVolume, label.c_str());
            targetVolume->Release();
        }

        if (service) service->Release();
        CoUninitialize();

        if (!ok) return false;
        if (!MountVolumeToLetter(volumeGuid, cfg.targetLetter)) return false;

        const fs::path mountRoot = std::wstring(1, cfg.targetLetter) + L":\\";
        return NewLibrary(mountRoot);
    }

} // namespace SteamClient
