// Editor host test: loads the plugin bundle, creates the editor view, attaches it to a
// real HWND, verifies the WebView2 ready -> settings -> settingsAck round-trip through
// the bridge log, enumerates installed fonts and checks the CF_HDROP drag data object.
#include "pluginterfaces/base/fplatform.h"
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/vsttypes.h"

#include "drag.h"
#include "fonts.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

int gFailures = 0;

void check (bool ok, const char* what)
{
    if (! ok)
    {
        ++gFailures;
        std::printf ("  FAIL  %s\n", what);
    }
    else
    {
        std::printf ("  ok    %s\n", what);
    }
}

std::string WideToUtf8 (const std::wstring& w)
{
    if (w.empty ())
        return {};
    const int n = WideCharToMultiByte (CP_UTF8, 0, w.data (), static_cast<int> (w.size ()), nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string out (static_cast<size_t> (n), '\0');
    WideCharToMultiByte (CP_UTF8, 0, w.data (), static_cast<int> (w.size ()), out.data (), n, nullptr, nullptr);
    return out;
}

std::string ReadFileBytes (const std::filesystem::path& path)
{
    std::ifstream in (path, std::ios::binary);
    if (! in)
        return {};
    return std::string ((std::istreambuf_iterator<char> (in)), std::istreambuf_iterator<char> ());
}

bool WriteTextFile (const std::filesystem::path& path, const std::string& content)
{
    std::error_code ec;
    if (path.has_parent_path ())
        std::filesystem::create_directories (path.parent_path (), ec);
    std::ofstream out (path, std::ios::binary | std::ios::trunc);
    if (! out)
        return false;
    out.write (content.data (), static_cast<std::streamsize> (content.size ()));
    return static_cast<bool> (out);
}

bool PumpUntil (const std::function<bool ()>& done, int timeoutMs)
{
    const ULONGLONG start = GetTickCount64 ();
    for (;;)
    {
        MSG msg;
        while (PeekMessageW (&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage (&msg);
            DispatchMessageW (&msg);
        }
        if (done ())
            return true;
        if (GetTickCount64 () - start >= static_cast<ULONGLONG> (timeoutMs))
            return false;
        MsgWaitForMultipleObjects (0, nullptr, FALSE, 50, QS_ALLINPUT);
    }
}

void PumpFor (int ms)
{
    PumpUntil ([] () { return false; }, ms);
}

LRESULT CALLBACK HostWndProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcW (hwnd, msg, wp, lp);
}

std::string FixtureHtml ()
{
    return R"HTML(<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><title>Netmusic editortest fixture</title></head>
<body style="margin:0;background:#000;color:#F4F2FF;font:14px system-ui">
<div id="root">fixture</div>
<script>
(function () {
  var wv = window.chrome && window.chrome.webview;
  if (!wv) { document.getElementById('root').textContent = 'no webview bridge'; return; }
  wv.addEventListener('message', function (ev) {
    var m = ev.data;
    if (!m || typeof m !== 'object') return;
    if (m.type === 'settings') {
      var p = m.payload || {};
      wv.postMessage({
        type: 'settingsAck',
        ok: true,
        payload: {
          quality: p.quality || '',
          font: p.font || '',
          fontCount: (p.fonts || []).length,
          version: p.version || ''
        }
      });
    }
  });
  wv.postMessage({ type: 'ready' });
  wv.postMessage({ type: 'layout', payload: { width: window.innerWidth, height: window.innerHeight } });
})();
</script>
</body></html>
)HTML";
}

std::string LastLineFor (const std::string& log, const std::string& key)
{
    std::string found;
    size_t pos = 0;
    while ((pos = log.find (key, pos)) != std::string::npos)
    {
        const size_t lineStartRaw = log.rfind ('\n', pos);
        const size_t start = lineStartRaw == std::string::npos ? 0 : lineStartRaw + 1;
        size_t end = log.find ('\n', pos);
        if (end == std::string::npos)
            end = log.size ();
        found = log.substr (start, end - start);
        pos = end;
    }
    return found;
}

std::string FieldOf (const std::string& line, const std::string& key)
{
    const size_t p = line.find (key);
    if (p == std::string::npos)
        return {};
    const size_t v = p + key.size ();
    size_t end = v;
    while (end < line.size () && line[end] != ' ' && line[end] != '\r' && line[end] != '\n')
        ++end;
    return line.substr (v, end - v);
}

long long NumberFieldOf (const std::string& line, const std::string& key)
{
    const std::string value = FieldOf (line, key);
    if (value.empty ())
        return -1;
    return std::atoll (value.c_str ());
}

} // namespace

int main ()
{
    SetConsoleOutputCP (CP_UTF8);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW (GetCommandLineW (), &argc);
    wchar_t exeBuf[4096] {};
    const DWORD exeLen = GetModuleFileNameW (nullptr, exeBuf, static_cast<DWORD> (sizeof exeBuf / sizeof exeBuf[0]));
    const std::filesystem::path exePath (std::wstring (exeBuf, exeLen));
    const std::filesystem::path repoRoot = exePath.parent_path ().parent_path ();
    std::filesystem::path pluginPath =
        (argc > 1) ? std::filesystem::path (argv[1])
                   : repoRoot / L"dist" / L"Netmusic.vst3" / L"Contents" / L"x86_64-win" / L"Netmusic.vst3";
    if (argv)
        LocalFree (argv);
    pluginPath = std::filesystem::absolute (pluginPath);
    std::printf ("[editortest] plugin: %s\n", WideToUtf8 (pluginPath.wstring ()).c_str ());

    // UI: use the bundled page when present, otherwise a tiny fixture implementing the handshake.
    const std::filesystem::path bundleUi =
        pluginPath.parent_path ().parent_path () / L"Resources" / L"ui" / L"index.html";
    bool fixtureMode = false;
    std::error_code ec;
    if (std::filesystem::exists (bundleUi, ec))
    {
        SetEnvironmentVariableW (L"NETMUSIC_UI_DIR", nullptr);
        std::printf ("[editortest] ui: bundled %s\n", WideToUtf8 (bundleUi.wstring ()).c_str ());
    }
    else
    {
        fixtureMode = true;
        const std::filesystem::path fixtureDir = repoRoot / L"build" / L"editortest-ui";
        std::filesystem::remove_all (fixtureDir, ec);
        WriteTextFile (fixtureDir / L"index.html", FixtureHtml ());
        SetEnvironmentVariableW (L"NETMUSIC_UI_DIR", fixtureDir.c_str ());
        std::printf ("[editortest] ui: fixture %s\n",
                     WideToUtf8 ((fixtureDir / L"index.html").wstring ()).c_str ());
    }

    const std::filesystem::path logPath = repoRoot / L"build" / L"editortest-bridge.log";
    std::filesystem::remove (logPath, ec);
    SetEnvironmentVariableW (L"NETMUSIC_BRIDGE_LOG", logPath.wstring ().c_str ());

    if (FAILED (OleInitialize (nullptr)))
    {
        std::printf ("  FAIL  OleInitialize\n");
        return 1;
    }

    HMODULE mod = LoadLibraryW (pluginPath.c_str ());
    if (! mod)
    {
        std::printf ("  FAIL  LoadLibrary error %lu\n", GetLastError ());
        return 1;
    }

    using InitDllProc = bool (*) ();
    using ExitDllProc = bool (*) ();
    using GetFactoryProc = IPluginFactory* (*) ();

    auto initDll = reinterpret_cast<InitDllProc> (GetProcAddress (mod, "InitDll"));
    auto exitDll = reinterpret_cast<ExitDllProc> (GetProcAddress (mod, "ExitDll"));
    auto getFactory = reinterpret_cast<GetFactoryProc> (GetProcAddress (mod, "GetPluginFactory"));
    check (initDll && exitDll && getFactory, "plugin exports InitDll/ExitDll/GetPluginFactory");
    if (! initDll || ! exitDll || ! getFactory)
        return 2;
    check (initDll (), "InitDll()");

    IPluginFactory* factory = getFactory ();
    check (factory != nullptr, "GetPluginFactory() != null");
    if (! factory)
        return 3;

    TUID audioUid {};
    bool foundClass = false;
    const int32 numClasses = factory->countClasses ();
    for (int32 i = 0; i < numClasses; ++i)
    {
        PClassInfo ci {};
        if (factory->getClassInfo (i, &ci) == kResultOk && std::strcmp (ci.category, kVstAudioEffectClass) == 0)
        {
            std::memcpy (audioUid, ci.cid, sizeof (TUID));
            foundClass = true;
            break;
        }
    }
    check (foundClass, "audio effect class found in factory");
    IComponent* comp = nullptr;
    if (foundClass)
        factory->createInstance (audioUid, IComponent::iid, reinterpret_cast<void**> (&comp));
    check (comp != nullptr, "createInstance(IComponent)");
    if (! comp)
        return 4;
    check (comp->initialize (nullptr) == kResultOk, "IComponent::initialize");

    IEditController* ctrl = nullptr;
    comp->queryInterface (IEditController::iid, reinterpret_cast<void**> (&ctrl));
    check (ctrl != nullptr, "IEditController available");
    if (! ctrl)
        return 5;

    IPlugView* view = ctrl->createView ("view");
    check (view != nullptr, "IEditController::createView(\"view\")");
    if (! view)
        return 6;
    check (view->isPlatformTypeSupported (kPlatformTypeHWND) == kResultTrue,
           "isPlatformTypeSupported(kPlatformTypeHWND)");
    check (view->canResize () == kResultTrue, "canResize()");

    ViewRect size {};
    const bool sizeOk = view->getSize (&size) == kResultOk && size.right - size.left >= 560 &&
                        size.bottom - size.top >= 460;
    std::printf ("[editortest] view size: %dx%d\n", static_cast<int> (size.right - size.left),
                 static_cast<int> (size.bottom - size.top));
    check (sizeOk, "getSize() >= 560x460");

    ViewRect constrained {0, 0, 100, 100};
    view->checkSizeConstraint (&constrained);
    check (constrained.right - constrained.left >= 560 && constrained.bottom - constrained.top >= 460,
           "checkSizeConstraint() clamps to >= 560x460");

    WNDCLASSEXW wc {};
    wc.cbSize = sizeof (wc);
    wc.lpfnWndProc = &HostWndProc;
    wc.hInstance = GetModuleHandleW (nullptr);
    wc.hCursor = LoadCursorW (nullptr, IDC_ARROW);
    wc.lpszClassName = L"NetmusicEditorTestHost";
    RegisterClassExW (&wc);
    HWND hwnd = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic editortest", WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr, nullptr, GetModuleHandleW (nullptr),
                                 nullptr);
    check (hwnd != nullptr, "Win32 host window created");
    if (! hwnd)
        return 7;
    ShowWindow (hwnd, SW_SHOW);
    UpdateWindow (hwnd);

    const tresult attachResult = view->attached (hwnd, kPlatformTypeHWND);
    check (attachResult == kResultOk, "view->attached(HWND)");

    RECT client {};
    GetClientRect (hwnd, &client);
    ViewRect hostRect {0, 0, client.right - client.left, client.bottom - client.top};
    check (view->onSize (&hostRect) == kResultOk, "view->onSize()");

    auto readLog = [&] () { return ReadFileBytes (logPath); };
    const bool handshake = PumpUntil (
        [&] () {
            const std::string log = readLog ();
            return log.find ("event=settings-out") != std::string::npos &&
                   log.find ("event=settingsAck") != std::string::npos &&
                   log.find ("event=layout") != std::string::npos;
        },
        30000);
    check (handshake, "WebView2 page ready -> settings -> settingsAck round-trip");

    const std::string log = readLog ();
    std::printf ("[editortest] bridge log:\n%s\n", log.empty () ? "(empty)\n" : log.c_str ());
    const std::string readyLine = LastLineFor (log, "event=ready");
    const std::string settingsLine = LastLineFor (log, "event=settings-out");
    const std::string ackLine = LastLineFor (log, "event=settingsAck");
    check (! readyLine.empty (), "page sent ready message to host");
    check (! settingsLine.empty (), "host sent settings message to page");
    check (! ackLine.empty () && ackLine.find ("ok=1") != std::string::npos,
           "page acknowledged settings (JS -> native round-trip)");

    const std::vector<std::wstring> fonts = Netmusic::Fonts::List ();
    check (! fonts.empty (), "EnumFontFamiliesExW returned font families");
    const std::string sampleFonts = fonts.empty ()
                                        ? std::string ()
                                        : WideToUtf8 (fonts[0]) + ", " +
                                              WideToUtf8 (fonts[fonts.size () / 2]) + ", " +
                                              WideToUtf8 (fonts.back ());
    std::printf ("[editortest] fonts: %zu (%s)\n", fonts.size (), sampleFonts.c_str ());

    const long long outCount = NumberFieldOf (settingsLine, "fontCount=");
    const long long ackCount = NumberFieldOf (ackLine, "fontCount=");
    check (outCount == static_cast<long long> (fonts.size ()),
           "settings payload carries the enumerated font list");
    check (ackCount == static_cast<long long> (fonts.size ()),
           "page echoed font list size back in settingsAck");
    const std::string qualityOut = FieldOf (settingsLine, "quality=");
    const std::string qualityAck = FieldOf (ackLine, "quality=");
    check (! qualityOut.empty () && qualityOut == qualityAck, "page echoed quality setting");

    const std::string layoutLine = LastLineFor (log, "event=layout");
    check (! layoutLine.empty (), "page reported layout size to host");
    const long long layoutWidth = NumberFieldOf (layoutLine, "width=");
    const long long layoutHeight = NumberFieldOf (layoutLine, "height=");
    check (layoutWidth > 0 && layoutHeight > 0, "layout report has positive width/height");
    std::printf ("[editortest] layout: %lldx%lld\n", layoutWidth, layoutHeight);

    // OLE drag data object: CF_HDROP must expose the cached audio absolute path.
    const std::filesystem::path cacheRoot = repoRoot / L".runtime" / L"cache";
    const std::filesystem::path dragDir = cacheRoot / L"_editortest";
    const std::filesystem::path dragFile = dragDir / L"editortest - drag.mp3";
    std::filesystem::remove_all (dragDir, ec);
    WriteTextFile (dragFile, "netmusic editortest dummy audio");
    const std::wstring absPath = std::filesystem::absolute (dragFile).lexically_normal ().wstring ();
    {
        IDataObject* data = Netmusic::Drag::CreateDataObject ({absPath});
        check (data != nullptr, "Drag::CreateDataObject");
        if (data)
        {
            FORMATETC fe {};
            fe.cfFormat = static_cast<CLIPFORMAT> (CF_HDROP);
            fe.dwAspect = DVASPECT_CONTENT;
            fe.lindex = -1;
            fe.tymed = TYMED_HGLOBAL;
            check (data->QueryGetData (&fe) == S_OK, "IDataObject::QueryGetData(CF_HDROP)");

            STGMEDIUM stg {};
            const HRESULT hr = data->GetData (&fe, &stg);
            check (SUCCEEDED (hr) && stg.tymed == TYMED_HGLOBAL && stg.hGlobal != nullptr,
                   "IDataObject::GetData(CF_HDROP)");
            std::wstring got;
            bool wide = false;
            if (SUCCEEDED (hr) && stg.hGlobal)
            {
                auto* df = static_cast<DROPFILES*> (GlobalLock (stg.hGlobal));
                if (df)
                {
                    wide = df->fWide != FALSE;
                    if (wide)
                    {
                        auto* files =
                            reinterpret_cast<const wchar_t*> (reinterpret_cast<const char*> (df) + df->pFiles);
                        got = files;
                    }
                    GlobalUnlock (stg.hGlobal);
                }
                ReleaseStgMedium (&stg);
            }
            check (wide, "CF_HDROP block is wide (fWide=TRUE)");
            check (got == absPath, "CF_HDROP exposes cached audio absolute path");
            std::printf ("[editortest] drag path: %s\n", WideToUtf8 (got).c_str ());

            IEnumFORMATETC* en = nullptr;
            if (SUCCEEDED (data->EnumFormatEtc (DATADIR_GET, &en)) && en)
            {
                FORMATETC out {};
                ULONG fetched = 0;
                const bool listed = en->Next (1, &out, &fetched) == S_OK && fetched == 1 && out.cfFormat == CF_HDROP;
                check (listed, "IDataObject::EnumFormatEtc lists CF_HDROP");
                en->Release ();
            }
            else
            {
                check (false, "IDataObject::EnumFormatEtc(DATADIR_GET)");
            }
            data->Release ();
        }
    }
    std::filesystem::remove_all (dragDir, ec);

    check (view->removed () == kResultOk, "view->removed()");
    view->release ();
    PumpFor (250);
    ctrl->release ();
    comp->terminate ();
    comp->release ();
    factory->release ();
    exitDll ();
    DestroyWindow (hwnd);
    OleUninitialize ();

    if (gFailures == 0)
        std::printf ("[editortest] SUCCESS%s\n", fixtureMode ? " (fixture UI)" : " (bundled UI)");
    else
        std::printf ("[editortest] %d check(s) FAILED\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
