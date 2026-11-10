// taptb.cpp: loaded into explorer.exe by taskbar.exe through InitializeXamlDiagnosticsEx.
// Watches Explorer's XAML tree and sets Opacity = 0 on the taskbar background, so the
// Windows 11 (22H2+) taskbar draws no fill. No polling: work runs only when XAML adds elements.
//
// Build (macOS/Linux): zig c++ -target x86_64-windows-gnu -shared -Os -s -fno-exceptions -fno-rtti -o taptb.dll taptb.cpp taptb.def -lole32 -loleaut32 -luser32
// Build (MSVC):        cl /O1 /LD /EHs-c- /GR- taptb.cpp ole32.lib oleaut32.lib user32.lib /link /DEF:taptb.def

#include <windows.h>
#include <ocidl.h>
#include <xamlom.h>

// Must match CLSID_TAP in taskbar.c.
static const CLSID CLSID_TAP = {0xbb148876, 0x770e, 0x4173, {0xa6, 0x51, 0x4a, 0x7f, 0xbc, 0x48, 0x98, 0xba}};

// ponytail: one element type from the 22H2+ tree (TaskbarFrame > RootGrid > TaskbarBackground).
// If a Windows update renames it, inspect Explorer's live tree with UWPSpy and change this string.
static const wchar_t TARGET[] = L"Taskbar.TaskbarBackground";

static void log(const wchar_t *step, HRESULT hr) {
    wchar_t s[96];
    wsprintfW(s, L"taptb: %s failed 0x%08lX\n", step, hr);
    OutputDebugStringW(s); // visible in Sysinternals DebugView
}

static void free_chain(unsigned ns, PropertyChainSource *src, unsigned nv, PropertyChainValue *val) {
    for (unsigned i = 0; i < ns; i++) {
        SysFreeString(src[i].TargetType);
        SysFreeString(src[i].Name);
        SysFreeString(src[i].SrcInfo.FileName);
        SysFreeString(src[i].SrcInfo.Hash);
    }
    for (unsigned i = 0; i < nv; i++) {
        SysFreeString(val[i].Type);
        SysFreeString(val[i].DeclaringType);
        SysFreeString(val[i].ValueType);
        SysFreeString(val[i].ItemType);
        SysFreeString(val[i].Value);
        SysFreeString(val[i].PropertyName);
    }
    CoTaskMemFree(src);
    CoTaskMemFree(val);
}

// Sets Opacity to 0. The value is created from the type XAML itself reports for the
// property, so no WinRT projection headers are needed.
static void hide(IVisualTreeService3 *svc, InstanceHandle el) {
    unsigned idx, ns = 0, nv = 0;
    PropertyChainSource *src = nullptr;
    PropertyChainValue *val = nullptr;

    HRESULT hr = svc->GetPropertyIndex(el, L"Opacity", &idx);
    if (FAILED(hr)) return log(L"GetPropertyIndex", hr);
    hr = svc->GetPropertyValuesChain(el, &ns, &src, &nv, &val);
    if (FAILED(hr)) return log(L"GetPropertyValuesChain", hr);

    hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    for (unsigned i = 0; i < nv; i++) {
        if (val[i].Index != idx) continue;
        BSTR zero = SysAllocString(L"0");
        InstanceHandle v;
        hr = svc->CreateInstance(val[i].Type, zero, &v);
        if (SUCCEEDED(hr)) hr = svc->SetProperty(el, v, idx);
        SysFreeString(zero);
        break;
    }
    if (FAILED(hr)) log(L"set Opacity", hr);
    free_chain(ns, src, nv, val);
}

struct Tap final : IObjectWithSite, IVisualTreeServiceCallback2 {
    IVisualTreeService3 *svc = nullptr;

    // ponytail: one static instance per Explorer process, so reference counting is a no-op.
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IObjectWithSite))
            *ppv = static_cast<IObjectWithSite *>(this);
        else if (riid == __uuidof(IVisualTreeServiceCallback) || riid == __uuidof(IVisualTreeServiceCallback2))
            *ppv = static_cast<IVisualTreeServiceCallback2 *>(this);
        else
            return *ppv = nullptr, E_NOINTERFACE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetSite(IUnknown *site) override {
        if (svc) {
            svc->UnadviseVisualTreeChange(this);
            svc->Release();
            svc = nullptr;
        }
        if (!site) return S_OK;
        HRESULT hr = site->QueryInterface(__uuidof(IVisualTreeService3), reinterpret_cast<void **>(&svc));
        if (FAILED(hr)) return hr;
        // Advising from this thread deadlocks Explorer in RunOnUIThread, so use a worker thread.
        HANDLE t = CreateThread(nullptr, 0, advise, this, 0, nullptr);
        if (!t) return HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(t);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSite(REFIID riid, void **ppv) override {
        if (!svc) return *ppv = nullptr, E_FAIL;
        return svc->QueryInterface(riid, ppv);
    }

    // Called for every existing element on advise, then for each change. One string compare per element.
    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation, VisualElement el, VisualMutationType type) override {
        if (type == Add && el.Type && !wcscmp(el.Type, TARGET)) hide(svc, el.Handle);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) override { return S_OK; }

    static DWORD WINAPI advise(void *p) {
        Tap *self = static_cast<Tap *>(p);
        HRESULT hr = self->svc->AdviseVisualTreeChange(self);
        if (FAILED(hr)) log(L"AdviseVisualTreeChange", hr);
        return 0;
    }
};

static Tap tap;

struct Factory final : IClassFactory {
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (riid != __uuidof(IUnknown) && riid != __uuidof(IClassFactory)) return *ppv = nullptr, E_NOINTERFACE;
        *ppv = this;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID riid, void **ppv) override {
        if (outer) return *ppv = nullptr, CLASS_E_NOAGGREGATION;
        return tap.QueryInterface(riid, ppv);
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }
};

static Factory factory;

// Exported through taptb.def: MSVC rejects dllexport on functions windows.h already declares (C2375).
STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **ppv) {
    if (clsid != CLSID_TAP) return *ppv = nullptr, CLASS_E_CLASSNOTAVAILABLE;
    return factory.QueryInterface(riid, ppv);
}

// Explorer holds our callback for its whole life; unloading would leave it dangling.
STDAPI DllCanUnloadNow() { return S_FALSE; }
