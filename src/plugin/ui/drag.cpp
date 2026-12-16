#include "drag.h"

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cstring>

namespace Netmusic::Drag {

namespace {

constexpr wchar_t kPreferredDropEffect[] = L"Preferred DropEffect";

class DropEnumFormatEtc final : public IEnumFORMATETC
{
public:
    DropEnumFormatEtc (const std::vector<FORMATETC>& formats, size_t start = 0)
        : formats_ (formats), index_ (start)
    {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface (REFIID riid, void** ppv) override
    {
        if (! ppv)
            return E_POINTER;
        if (riid == __uuidof (IUnknown) || riid == __uuidof (IEnumFORMATETC))
        {
            *ppv = static_cast<IEnumFORMATETC*> (this);
            AddRef ();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef () override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release () override
    {
        const ULONG n = --refs_;
        if (n == 0)
            delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE Next (ULONG celt, FORMATETC* rgelt, ULONG* pceltFetched) override
    {
        ULONG fetched = 0;
        while (fetched < celt && index_ < formats_.size ())
        {
            if (rgelt)
                rgelt[fetched] = formats_[index_];
            ++index_;
            ++fetched;
        }
        if (pceltFetched)
            *pceltFetched = fetched;
        return fetched == celt ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip (ULONG celt) override
    {
        index_ = (std::min) (formats_.size (), index_ + celt);
        return index_ < formats_.size () ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Reset () override
    {
        index_ = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone (IEnumFORMATETC** ppEnum) override
    {
        if (! ppEnum)
            return E_POINTER;
        *ppEnum = new DropEnumFormatEtc (formats_, index_);
        return S_OK;
    }

private:
    std::vector<FORMATETC> formats_;
    size_t index_ = 0;
    std::atomic<ULONG> refs_ {1};
};

UINT DropEffectFormat ()
{
    static const UINT format = RegisterClipboardFormatW (kPreferredDropEffect);
    return format;
}

std::vector<FORMATETC> Formats ()
{
    std::vector<FORMATETC> formats;
    FORMATETC hdrop {};
    hdrop.cfFormat = static_cast<CLIPFORMAT> (CF_HDROP);
    hdrop.dwAspect = DVASPECT_CONTENT;
    hdrop.lindex = -1;
    hdrop.tymed = TYMED_HGLOBAL;
    formats.push_back (hdrop);

    FORMATETC effect {};
    effect.cfFormat = static_cast<CLIPFORMAT> (DropEffectFormat ());
    effect.dwAspect = DVASPECT_CONTENT;
    effect.lindex = -1;
    effect.tymed = TYMED_HGLOBAL;
    formats.push_back (effect);
    return formats;
}

class HdropDataObject final : public IDataObject
{
public:
    explicit HdropDataObject (const std::vector<std::wstring>& paths) : paths_ (paths)
    {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface (REFIID riid, void** ppv) override
    {
        if (! ppv)
            return E_POINTER;
        if (riid == __uuidof (IUnknown) || riid == __uuidof (IDataObject))
        {
            *ppv = static_cast<IDataObject*> (this);
            AddRef ();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef () override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release () override
    {
        const ULONG n = --refs_;
        if (n == 0)
            delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE GetData (FORMATETC* format, STGMEDIUM* medium) override
    {
        if (! format || ! medium)
            return E_INVALIDARG;
        std::memset (medium, 0, sizeof (*medium));
        if (format->lindex != -1 || format->dwAspect != DVASPECT_CONTENT)
            return DV_E_FORMATETC;
        if ((format->tymed & TYMED_HGLOBAL) == 0)
            return DV_E_TYMED;
        if (format->cfFormat == CF_HDROP)
            return MakeHdrop (medium);
        if (format->cfFormat == DropEffectFormat ())
            return MakeDropEffect (medium);
        return DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere (FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData (FORMATETC* format) override
    {
        if (! format)
            return E_INVALIDARG;
        if (format->lindex != -1)
            return DV_E_LINDEX;
        if (format->dwAspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        if ((format->tymed & TYMED_HGLOBAL) == 0)
            return DV_E_TYMED;
        if (format->cfFormat == CF_HDROP || format->cfFormat == DropEffectFormat ())
            return S_OK;
        return DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc (FORMATETC* formatIn, FORMATETC* formatOut) override
    {
        if (! formatOut)
            return E_INVALIDARG;
        if (formatIn)
            *formatOut = *formatIn;
        formatOut->ptd = nullptr;
        return DATA_S_SAMEFORMATETC;
    }
    HRESULT STDMETHODCALLTYPE SetData (FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc (DWORD direction, IEnumFORMATETC** enumOut) override
    {
        if (! enumOut)
            return E_POINTER;
        *enumOut = nullptr;
        if (direction != DATADIR_GET)
            return E_NOTIMPL;
        *enumOut = new DropEnumFormatEtc (Formats ());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DAdvise (FORMATETC*, DWORD, IAdviseSink*, DWORD*) override
    {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise (DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise (IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    HRESULT MakeDropEffect (STGMEDIUM* medium)
    {
        HGLOBAL global = GlobalAlloc (GHND, sizeof (DWORD));
        if (! global)
            return E_OUTOFMEMORY;
        if (auto* value = static_cast<DWORD*> (GlobalLock (global)))
        {
            *value = DROPEFFECT_COPY;
            GlobalUnlock (global);
        }
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = global;
        return S_OK;
    }

    HRESULT MakeHdrop (STGMEDIUM* medium)
    {
        size_t totalChars = 1; // terminating empty string
        for (const auto& p : paths_)
            totalChars += p.size () + 1;
        const SIZE_T bytes = sizeof (DROPFILES) + totalChars * sizeof (wchar_t);
        HGLOBAL global = GlobalAlloc (GHND, bytes);
        if (! global)
            return E_OUTOFMEMORY;
        auto* df = static_cast<DROPFILES*> (GlobalLock (global));
        if (! df)
        {
            GlobalFree (global);
            return E_OUTOFMEMORY;
        }
        df->pFiles = sizeof (DROPFILES);
        df->fWide = TRUE;
        wchar_t* dst = reinterpret_cast<wchar_t*> (reinterpret_cast<char*> (df) + sizeof (DROPFILES));
        for (const auto& p : paths_)
        {
            std::memcpy (dst, p.c_str (), (p.size () + 1) * sizeof (wchar_t));
            dst += p.size () + 1;
        }
        *dst = 0;
        GlobalUnlock (global);
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = global;
        return S_OK;
    }

    std::vector<std::wstring> paths_;
    std::atomic<ULONG> refs_ {1};
};

class HdropDropSource final : public IDropSource
{
public:
    HRESULT STDMETHODCALLTYPE QueryInterface (REFIID riid, void** ppv) override
    {
        if (! ppv)
            return E_POINTER;
        if (riid == __uuidof (IUnknown) || riid == __uuidof (IDropSource))
        {
            *ppv = static_cast<IDropSource*> (this);
            AddRef ();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef () override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release () override
    {
        const ULONG n = --refs_;
        if (n == 0)
            delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE QueryContinueDrag (BOOL escapePressed, DWORD keyState) override
    {
        if (escapePressed)
            return DRAGDROP_S_CANCEL;
        if ((keyState & (MK_LBUTTON | MK_RBUTTON)) == 0)
            return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback (DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    std::atomic<ULONG> refs_ {1};
};

HGLOBAL MakeHdropGlobal (const std::vector<std::wstring>& paths)
{
    size_t totalChars = 1; // terminating empty string
    for (const auto& p : paths)
        totalChars += p.size () + 1;
    const SIZE_T bytes = sizeof (DROPFILES) + totalChars * sizeof (wchar_t);
    HGLOBAL global = GlobalAlloc (GHND, bytes);
    if (! global)
        return nullptr;
    auto* df = static_cast<DROPFILES*> (GlobalLock (global));
    if (! df)
    {
        GlobalFree (global);
        return nullptr;
    }
    df->pFiles = sizeof (DROPFILES);
    df->fWide = TRUE;
    wchar_t* dst = reinterpret_cast<wchar_t*> (reinterpret_cast<char*> (df) + sizeof (DROPFILES));
    for (const auto& p : paths)
    {
        std::memcpy (dst, p.c_str (), (p.size () + 1) * sizeof (wchar_t));
        dst += p.size () + 1;
    }
    *dst = 0;
    GlobalUnlock (global);
    return global;
}

} // namespace

IDataObject* CreateDataObject (const std::vector<std::wstring>& paths)
{
    return static_cast<IDataObject*> (new HdropDataObject (paths));
}

HRESULT DoDragFiles (const std::vector<std::wstring>& paths, DWORD* effect)
{
    if (effect)
        *effect = DROPEFFECT_NONE;
    if (paths.empty ())
        return E_INVALIDARG;
    IDataObject* data = CreateDataObject (paths);
    auto* source = new HdropDropSource ();
    DWORD dropEffect = DROPEFFECT_COPY;
    const HRESULT hr = DoDragDrop (data, static_cast<IDropSource*> (source), DROPEFFECT_COPY, &dropEffect);
    source->Release ();
    data->Release ();
    if (effect)
        *effect = dropEffect;
    return hr;
}

bool CopyFilesToClipboard (const std::vector<std::wstring>& paths, HWND owner)
{
    if (paths.empty ())
        return false;
    if (! OpenClipboard (owner))
        return false;
    bool ok = false;
    do
    {
        if (! EmptyClipboard ())
            break;
        HGLOBAL hdrop = MakeHdropGlobal (paths);
        if (! hdrop)
            break;
        if (! SetClipboardData (CF_HDROP, hdrop))
        {
            GlobalFree (hdrop);
            break;
        }
        if (const UINT effectFormat = DropEffectFormat ())
        {
            HGLOBAL effect = GlobalAlloc (GHND, sizeof (DWORD));
            if (! effect)
                break;
            if (auto* value = static_cast<DWORD*> (GlobalLock (effect)))
            {
                *value = DROPEFFECT_COPY;
                GlobalUnlock (effect);
            }
            if (! SetClipboardData (effectFormat, effect))
                GlobalFree (effect);
        }
        ok = true;
    } while (false);
    CloseClipboard ();
    return ok;
}

} // namespace Netmusic::Drag
