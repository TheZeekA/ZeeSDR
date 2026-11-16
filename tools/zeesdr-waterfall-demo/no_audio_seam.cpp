// SPDX-License-Identifier: GPL-3.0-or-later
// Test seam (ZEESDR_DEMO_FAKE_NO_AUDIO_DEVICES=1): makes the engine's audio sink see a machine without any audio
// endpoint, as on a CI runner ("RtApiWasapi::probeDevices: No devices found"). rtaudio.dll (next to the engine modules)
// is loaded before zse_init and its import of ole32!CoCreateInstance is redirected: CLSID_MMDeviceEnumerator gets an
// enumerator whose collections are empty and that has no default endpoint; every other class goes to the real
// CoCreateInstance. So RtAudio runs its own no-device path (probeDevices -> RTAUDIO_DRIVER_ERROR) unchanged.
#include "no_audio_seam.h"

#include <windows.h>

#include <mmdeviceapi.h>

#include <atomic>
#include <cstdio>
#include <map>
#include <mutex>
#include <cstring>
#include <initializer_list>

namespace {

template <class I>
class ComBase : public I {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(I)) {
            *ppv = static_cast<I*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

protected:
    virtual ~ComBase() = default;

private:
    std::atomic<ULONG> refs_{1};
};

class EmptyCollection final : public ComBase<IMMDeviceCollection> {
public:
    HRESULT STDMETHODCALLTYPE GetCount(UINT* n) override {
        if (!n) return E_POINTER;
        *n = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Item(UINT, IMMDevice** d) override {
        if (d) *d = nullptr;
        return E_INVALIDARG;
    }
};

class EmptyEnumerator final : public ComBase<IMMDeviceEnumerator> {
public:
    HRESULT STDMETHODCALLTYPE EnumAudioEndpoints(EDataFlow, DWORD, IMMDeviceCollection** c) override {
        if (!c) return E_POINTER;
        *c = new EmptyCollection;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDefaultAudioEndpoint(EDataFlow, ERole, IMMDevice** d) override {
        if (d) *d = nullptr;
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    HRESULT STDMETHODCALLTYPE GetDevice(LPCWSTR, IMMDevice** d) override {
        if (d) *d = nullptr;
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    HRESULT STDMETHODCALLTYPE RegisterEndpointNotificationCallback(IMMNotificationClient*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE UnregisterEndpointNotificationCallback(IMMNotificationClient*) override { return S_OK; }
};

using CoCreateInstanceFn = HRESULT(WINAPI*)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);
CoCreateInstanceFn realCoCreateInstance = nullptr;

HRESULT WINAPI fakeCoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD ctx, REFIID iid, LPVOID* ppv) {
    if (clsid == __uuidof(MMDeviceEnumerator)) {
        if (!ppv) return E_POINTER;
        auto* e = new EmptyEnumerator;
        const HRESULT hr = e->QueryInterface(iid, ppv);
        e->Release();
        return hr;
    }
    return realCoCreateInstance(clsid, outer, ctx, iid, ppv);
}

// RtAudio's COM bookkeeping per thread: RtApiWasapi calls CoInitialize in its constructor and CoUninitialize in its
// destructor, on whatever threads construct and destroy the audio sink. A CoUninitialize on a thread where RtAudio
// never initialised COM tears down a COM initialisation that belongs to someone else (the host's UI thread).
using CoInitializeFn = HRESULT(WINAPI*)(LPVOID);
using CoUninitializeFn = void(WINAPI*)();
CoInitializeFn realCoInitialize = nullptr;
CoUninitializeFn realCoUninitialize = nullptr;
std::mutex comMtx;
std::map<DWORD, int> comCount;  // thread id -> RtAudio's outstanding successful CoInitialize calls
int comImbalances = 0;

HRESULT WINAPI trackCoInitialize(LPVOID reserved) {
    const HRESULT hr = realCoInitialize(reserved);
    if (SUCCEEDED(hr)) {
        std::lock_guard<std::mutex> lk(comMtx);
        ++comCount[GetCurrentThreadId()];
    }
    return hr;
}

void WINAPI trackCoUninitialize() {
    {
        std::lock_guard<std::mutex> lk(comMtx);
        int& n = comCount[GetCurrentThreadId()];
        if (n > 0) {
            --n;
        } else {
            ++comImbalances;
            std::fprintf(stderr,
                         "zeesdr-waterfall-demo: test seam: rtaudio called CoUninitialize on thread %lu, which it never "
                         "initialised (the audio sink was destroyed on another thread than it was created on)\n",
                         GetCurrentThreadId());
            std::fflush(stderr);
        }
    }
    realCoUninitialize();
}

// Replaces module m's import `func` from `dll` (case-insensitive) with `repl`; returns the old pointer or nullptr.
void* patchImport(HMODULE m, const char* dll, const char* func, void* repl) {
    auto* base = reinterpret_cast<uint8_t*>(m);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress == 0) return nullptr;
    for (auto* imp = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), dll) != 0) continue;
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(byName->Name), func) != 0) continue;
            DWORD old = 0;
            if (!VirtualProtect(&slots->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) return nullptr;
            void* prev = reinterpret_cast<void*>(slots->u1.Function);
            slots->u1.Function = reinterpret_cast<ULONG_PTR>(repl);
            VirtualProtect(&slots->u1.Function, sizeof(void*), old, &old);
            return prev;
        }
    }
    return nullptr;
}

}  // namespace

bool installNoAudioDevicesSeam(const std::wstring& modulesDir, std::string& err) {
    // Kept loaded for the life of the process: the engine's audio_sink.dll binds to this same module (rtaudiod.dll in
    // Debug builds).
    HMODULE m = nullptr;
    for (const wchar_t* name : {L"\\rtaudio.dll", L"\\rtaudiod.dll"}) {
        const std::wstring path = modulesDir + name;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        m = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        break;
    }
    if (!m) {
        err = "cannot load rtaudio.dll from the modules directory";
        return false;
    }
    void* prev = patchImport(m, "ole32.dll", "CoCreateInstance", reinterpret_cast<void*>(&fakeCoCreateInstance));
    if (!prev) {
        err = "rtaudio.dll does not import ole32!CoCreateInstance";
        return false;
    }
    realCoCreateInstance = reinterpret_cast<CoCreateInstanceFn>(prev);
    void* init = patchImport(m, "ole32.dll", "CoInitialize", reinterpret_cast<void*>(&trackCoInitialize));
    if (init) realCoInitialize = reinterpret_cast<CoInitializeFn>(init);
    void* uninit = patchImport(m, "ole32.dll", "CoUninitialize", reinterpret_cast<void*>(&trackCoUninitialize));
    if (uninit) realCoUninitialize = reinterpret_cast<CoUninitializeFn>(uninit);
    if (!init || !uninit) {
        err = "rtaudio.dll does not import ole32!CoInitialize and CoUninitialize";
        return false;
    }
    return true;
}

int noAudioSeamComImbalances() {
    std::lock_guard<std::mutex> lk(comMtx);
    return comImbalances;
}
