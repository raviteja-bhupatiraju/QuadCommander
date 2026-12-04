// NOT COMPILED ON THIS HOST (Windows only): shell integration (recycle bin, icons, file types).
#include "win_internal.hpp"  // first: it defines the windows.h configuration macros

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <vector>


namespace qc::win {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

std::error_code trash_with_shell(const fs::path& p) {
    ComInit com;  // each worker thread initialises COM for itself; never assume the UI thread did
    if (!com.usable()) return from_hresult(com.result());
    ComPtr<IFileOperation> op;
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op));
    if (FAILED(hr)) return from_hresult(hr);
    // RECYCLEONDELETE sends to the bin instead of deleting; NOERRORUI/SILENT keep the call free of progress
    // and error dialogs; ALLOWUNDO is required for the bin on older shells. NOCONFIRMATION is deliberately
    // absent: where the bin cannot take the item (too large, network or USB drive) the shell would otherwise
    // delete it permanently without asking; now it asks, and a "No" comes back as an aborted operation.
    hr = op->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_NOERRORUI | FOF_SILENT);
    if (FAILED(hr)) return from_hresult(hr);
    ComPtr<IShellItem> item;
    hr = SHCreateItemFromParsingName(win_path(p).c_str(), nullptr, IID_PPV_ARGS(&item));
    if (FAILED(hr)) return from_hresult(hr);
    if (FAILED(hr = op->DeleteItem(item.Get(), nullptr))) return from_hresult(hr);
    if (FAILED(hr = op->PerformOperations())) return from_hresult(hr);
    BOOL aborted = FALSE;
    op->GetAnyOperationsAborted(&aborted);  // e.g. the item is too big for the bin and the shell declined
    return aborted ? std::make_error_code(std::errc::operation_canceled) : std::error_code{};
}

namespace {

// HBITMAP (32-bit BGRA, bottom-up or top-down) -> straight RGBA, top row first.
std::optional<IconImage> bitmap_to_rgba(HBITMAP bmp) {
    BITMAP info{};
    if (!GetObjectW(bmp, sizeof info, &info) || info.bmWidth <= 0 || info.bmHeight == 0) return std::nullopt;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), info.bmWidth, -std::abs(info.bmHeight), 1, 32, BI_RGB, 0, 0, 0, 0, 0};  // negative: top-down
    IconImage img{info.bmWidth, std::abs(info.bmHeight), {}};
    img.rgba.resize(static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height) * 4);
    HDC dc = GetDC(nullptr);
    const int lines = GetDIBits(dc, bmp, 0, static_cast<UINT>(img.height), img.rgba.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (lines == 0) return std::nullopt;
    bool any_alpha = false;
    for (std::size_t i = 0; i < img.rgba.size(); i += 4) {
        std::swap(img.rgba[i], img.rgba[i + 2]);  // BGRA -> RGBA
        any_alpha = any_alpha || img.rgba[i + 3] != 0;
    }
    // Icons without an alpha channel (old-style masks) come back all zero: make them opaque.
    if (!any_alpha)
        for (std::size_t i = 3; i < img.rgba.size(); i += 4) img.rgba[i] = 255;
    return img;
}

std::optional<IconImage> icon_from_item(const std::wstring& parsing_name, int size_px) {
    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(parsing_name.c_str(), nullptr, IID_PPV_ARGS(&item)))) return std::nullopt;
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(item.As(&factory))) return std::nullopt;
    HBITMAP bmp = nullptr;
    if (FAILED(factory->GetImage({size_px, size_px}, SIIGBF_ICONONLY, &bmp)) || !bmp) return std::nullopt;
    auto img = bitmap_to_rgba(bmp);
    DeleteObject(bmp);
    return img;
}

// Generic icons for a name or extension that need not exist: SHGFI_USEFILEATTRIBUTES, small/large system list.
std::optional<IconImage> generic_icon(const std::wstring& name, DWORD attrs, int size_px) {
    SHFILEINFOW sfi{};
    const UINT size_flag = size_px <= 16 ? SHGFI_SMALLICON : SHGFI_LARGEICON;
    if (!SHGetFileInfoW(name.c_str(), attrs, &sfi, sizeof sfi, SHGFI_ICON | size_flag | SHGFI_USEFILEATTRIBUTES)) return std::nullopt;
    ICONINFO ii{};
    std::optional<IconImage> img;
    if (GetIconInfo(sfi.hIcon, &ii)) {
        img = bitmap_to_rgba(ii.hbmColor);
        DeleteObject(ii.hbmColor);
        DeleteObject(ii.hbmMask);
    }
    DestroyIcon(sfi.hIcon);
    return img;
}

}  // namespace

std::optional<IconImage> shell_icon(const IconKey& key, int size_px) {
    ComInit com;
    if (!com.usable() || size_px <= 0) return std::nullopt;
    switch (key.kind) {
        case IconKey::Kind::Folder:
            return generic_icon(L"folder", FILE_ATTRIBUTE_DIRECTORY, size_px);
        case IconKey::Kind::GenericFile:
            return generic_icon(L"file", FILE_ATTRIBUTE_NORMAL, size_px);
        case IconKey::Kind::Extension:
            return generic_icon(L"file." + widen(key.value), FILE_ATTRIBUTE_NORMAL, size_px);
        case IconKey::Kind::Path:
            if (auto img = icon_from_item(win_path(from_utf8(key.value)), size_px)) return img;
            return generic_icon(widen(key.value), FILE_ATTRIBUTE_NORMAL, size_px);  // e.g. the item vanished
    }
    return std::nullopt;
}

std::string shell_type_description(std::string_view ext) {
    SHFILEINFOW sfi{};
    const std::wstring name = L"file." + widen(ext);
    if (!ext.empty() && SHGetFileInfoW(name.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof sfi, SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES) &&
        sfi.szTypeName[0])
        return narrow(sfi.szTypeName);
    return ext.empty() ? "File" : std::string(ext) + " file";
}

std::string registry_content_type(std::string_view ext) {
    if (ext.empty()) return {};
    const std::wstring dotted = L"." + widen(ext);
    wchar_t buf[256];
    DWORD len = 256;
    if (FAILED(AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_CONTENTTYPE, dotted.c_str(), nullptr, buf, &len))) return {};
    return narrow(buf);
}


// ---- "Open with": the handlers Explorer itself offers for this file type ------------------------------

namespace {
std::string utf8_of(const wchar_t* w) { return w ? narrow(std::wstring_view(w)) : std::string(); }

// Enumerates the recommended handlers; `visit` returns true to stop.
template <class F>
void for_each_handler(const fs::path& p, F&& visit) {
    const std::wstring ext = p.extension().wstring();
    if (ext.empty()) return;
    ComPtr<IEnumAssocHandlers> en;
    if (FAILED(SHAssocEnumHandlers(ext.c_str(), ASSOC_FILTER_RECOMMENDED, &en))) return;
    for (;;) {
        ComPtr<IAssocHandler> h;
        ULONG got = 0;
        if (en->Next(1, &h, &got) != S_OK || got == 0) break;
        if (visit(h)) break;
    }
}
}  // namespace

std::vector<OpenWithApp> open_with_handlers(const fs::path& p) {
    ComInit com;
    std::vector<OpenWithApp> out;
    if (!com.usable()) return out;
    for_each_handler(p, [&](ComPtr<IAssocHandler>& h) {
        PWSTR ui = nullptr, name = nullptr;
        h->GetUIName(&ui);
        h->GetName(&name);
        if (ui && name) out.push_back({utf8_of(ui), utf8_of(name)});
        CoTaskMemFree(ui);
        CoTaskMemFree(name);
        return false;
    });
    return out;
}

std::error_code invoke_open_with_handler(const fs::path& p, const std::string& id) {
    ComInit com;
    if (!com.usable()) return from_hresult(com.result());
    ComPtr<IShellItem> item;
    HRESULT hr = SHCreateItemFromParsingName(p.c_str(), nullptr, IID_PPV_ARGS(&item));
    if (FAILED(hr)) return from_hresult(hr);
    ComPtr<IDataObject> data;
    hr = item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data));
    if (FAILED(hr)) return from_hresult(hr);
    std::error_code result = std::make_error_code(std::errc::no_such_file_or_directory);  // handler vanished
    for_each_handler(p, [&](ComPtr<IAssocHandler>& h) {
        PWSTR name = nullptr;
        h->GetName(&name);
        const bool match = utf8_of(name) == id;
        CoTaskMemFree(name);
        if (!match) return false;
        ComPtr<IAssocHandlerInvoker> invoker;
        HRESULT r = h->CreateInvoker(data.Get(), &invoker);
        if (SUCCEEDED(r)) r = invoker->Invoke();
        result = SUCCEEDED(r) ? std::error_code() : from_hresult(r);
        return true;
    });
    return result;
}

}  // namespace qc::win
