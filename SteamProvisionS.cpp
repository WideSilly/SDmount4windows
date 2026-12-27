#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <vds.h>
#include <initguid.h>
#include <filesystem>
#include <iostream>
#include <string>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

namespace fs = std::filesystem;

namespace SteamInternal {

    // Hypothetical Valve client entrypoint: provisions <root>\SteamLibrary,
    // writes libraryfolder.vdf, and registers the library in config\libraryfolders.vdf.
    bool NewLibrary(const fs::path& mountRoot);

} // namespace SteamInternal

namespace StorageSetup {

    bool IsSystemVolume(const std::wstring& volumeGuid) {
        wchar_t sysDir[MAX_PATH]{};
        wchar_t sysVolGuid[MAX_PATH]{};
        if (!GetSystemDirectoryW(sysDir, MAX_PATH)) return false;

        const std::wstring sysRoot = std::wstring(sysDir, 2) + L"\\";
        return GetVolumeNameForVolumeMountPointW(sysRoot.c_str(), sysVolGuid, MAX_PATH) &&
               _wcsicmp(volumeGuid.c_str(), sysVolGuid) == 0;
    }

    bool FormatNtfsQuick(IVdsVolume* volume, const wchar_t* label) {
        if (!volume) return false;

        IVdsVolumeMF* volumeMF = nullptr;
        HRESULT hr = volume->QueryInterface(IID_IVdsVolumeMF, reinterpret_cast<void**>(&volumeMF));
        if (FAILED(hr) || !volumeMF) return false;

        VDS_ASYNC_OUTPUT asyncOut{};
        IVdsAsync* async = nullptr;
        hr = volumeMF->Format(
            const_cast<LPWSTR>(L"NTFS"),
            nullptr,
            0,
            const_cast<LPWSTR>(label),
            TRUE,   // quick format
            FALSE,
            FALSE,
            &async
        );

        if (SUCCEEDED(hr) && async) {
            HRESULT asyncHr = S_OK;
            hr = async->Wait(&asyncHr, &asyncOut);
            async->Release();
            if (SUCCEEDED(hr)) hr = asyncHr;
        }

        volumeMF->Release();
        return SUCCEEDED(hr);
    }

    bool AssignDriveLetterS(const std::wstring& volumeGuid) {
        // Clear any prior mapping on S:\ before binding the newly formatted volume.
        DeleteVolumeMountPointW(L"S:\\");
        return SetVolumeMountPointW(L"S:\\", volumeGuid.c_str()) != FALSE;
    }

} // namespace StorageSetup

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        std::wcerr << L"Usage: SteamProvisionS.exe <\\\\?\\Volume{GUID}\\> [LABEL]\n";
        return 2;
    }

    const std::wstring volumeGuid = argv[1];
    const std::wstring label = (argc >= 3) ? argv[2] : L"STEAM_S";

    if (StorageSetup::IsSystemVolume(volumeGuid)) {
        std::wcerr << L"Refusing to format system volume.\n";
        return 3;
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) return 1;

    IVdsServiceLoader* loader = nullptr;
    IVdsService* service = nullptr;
    IVdsVolume* targetVolume = nullptr;

    hr = CoCreateInstance(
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

    // Resolve targetVolume by matching IVdsVolumeMF::GetAccessPaths against volumeGuid.
    bool formatted = false;
    if (targetVolume) {
        formatted = StorageSetup::FormatNtfsQuick(targetVolume, label.c_str());
        targetVolume->Release();
    }

    if (service) service->Release();
    CoUninitialize();

    if (!formatted) {
        std::wcerr << L"NTFS format failed (or VDS volume lookup wasn't wired).\n";
        return 4;
    }

    if (!StorageSetup::AssignDriveLetterS(volumeGuid)) {
        std::wcerr << L"Failed to bind volume to S:\\\n";
        return 5;
    }

    // Internal client call: creates S:\SteamLibrary and updates config\libraryfolders.vdf.
    if (!SteamInternal::NewLibrary(fs::path(L"S:\\"))) {
        std::wcerr << L"NewLibrary(S:\\) failed.\n";
        return 6;
    }

    return 0;
}
