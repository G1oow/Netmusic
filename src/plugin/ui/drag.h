// OLE drag source: exposes cached audio files through CF_HDROP.
#pragma once

#include <windows.h>
#include <ole2.h>

#include <string>
#include <vector>

namespace Netmusic::Drag {

// Creates an IDataObject (refcount 1) advertising the given absolute file paths via
// CF_HDROP (plus Preferred DropEffect = COPY). Caller must Release().
IDataObject* CreateDataObject (const std::vector<std::wstring>& paths);

// Runs DoDragDrop with a copy-only drop source. Must be called on an OLE-initialised
// UI thread; blocks in the OLE drag loop until the user drops or cancels.
HRESULT DoDragFiles (const std::vector<std::wstring>& paths, DWORD* effect = nullptr);

// Copies the given absolute file paths to the clipboard as CF_HDROP (plus
// Preferred DropEffect = COPY), so the host/Explorer can paste them like copied files.
bool CopyFilesToClipboard (const std::vector<std::wstring>& paths, HWND owner = nullptr);

} // namespace Netmusic::Drag
