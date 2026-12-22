// Photo mode pictures: PNG files in the user's Pictures folder, "MTX Mototrax Captures" (user 2026-12-20).
// Encoding a 1080p PNG takes ~100 ms, so it runs on its own thread; the game hands over the pixels and goes on.
#include "photo_save.h"

#include <windows.h>
#include <shlobj.h>
#include <wincodec.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "log.h"

namespace {

struct Job { std::vector<uint8_t> px; int w, h; };
std::mutex g_mu;
std::condition_variable g_cv;
std::deque<Job> g_jobs;
std::atomic<int> g_pending{0};
bool g_started = false;
PhotoSaveResult g_last;

std::wstring g_folderOverride;   // background test: the game folder, not the player's Pictures

std::wstring Folder() {
    if (!g_folderOverride.empty()) {
        CreateDirectoryW(g_folderOverride.c_str(), nullptr);
        return g_folderOverride;
    }
    PWSTR pics = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, KF_FLAG_CREATE, nullptr, &pics)) && pics) dir = pics;
    if (pics) CoTaskMemFree(pics);
    if (dir.empty()) return {};
    dir += L"\\MTX Mototrax Captures";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring NewName(const std::wstring& dir) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t base[96];
    swprintf(base, 96, L"MTX Mototrax %04u-%02u-%02u %02u-%02u-%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    for (int n = 1; n < 100; ++n) {
        wchar_t name[128];
        if (n == 1) swprintf(name, 128, L"%s.png", base);
        else swprintf(name, 128, L"%s (%d).png", base, n);
        std::wstring p = dir + L"\\" + name;
        if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) return p;
    }
    return {};
}

bool WritePng(IWICImagingFactory* f, const std::wstring& path, const Job& j) {
    IWICStream* st = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* fr = nullptr;
    bool ok = false;
    do {
        if (FAILED(f->CreateStream(&st)) || FAILED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) break;
        if (FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(st, WICBitmapEncoderNoCache))) break;
        if (FAILED(enc->CreateNewFrame(&fr, nullptr)) || FAILED(fr->Initialize(nullptr))) break;
        if (FAILED(fr->SetSize((UINT)j.w, (UINT)j.h))) break;
        WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
        if (FAILED(fr->SetPixelFormat(&fmt)) || fmt != GUID_WICPixelFormat24bppBGR) break;
        if (FAILED(fr->WritePixels((UINT)j.h, (UINT)j.w * 3, (UINT)j.px.size(), const_cast<BYTE*>(j.px.data())))) break;
        if (FAILED(fr->Commit()) || FAILED(enc->Commit())) break;
        ok = true;
    } while (false);
    if (fr) fr->Release();
    if (enc) enc->Release();
    if (st) st->Release();
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

std::string Utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

void Worker() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* f = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait(lk, [] { return !g_jobs.empty(); });
            j = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        const DWORD t0 = GetTickCount();
        std::wstring dir = Folder(), path = dir.empty() ? std::wstring() : NewName(dir);
        bool ok = f && !path.empty() && WritePng(f, path, j);
        std::string p8 = Utf8(path);
        if (ok) Log("photo mode: saved %s (%dx%d, %lu ms)", p8.c_str(), j.w, j.h, GetTickCount() - t0);
        else Log("photo mode: could not save the photo (%s)", path.empty() ? "no Pictures folder" : p8.c_str());
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_last.seq++;
            g_last.ok = ok;
            g_last.path = p8;
        }
        --g_pending;
    }
}

}  // namespace

void PhotoSaveAsync(std::vector<uint8_t> pixels, int width, int height) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_started) {
        g_started = true;
        std::thread(Worker).detach();
    }
    ++g_pending;
    g_jobs.push_back({std::move(pixels), width, height});
    g_cv.notify_one();
}

PhotoSaveResult PhotoLastSave() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_last;
}

int PhotoSavesPending() { return g_pending.load(); }

void PhotoSaveSetFolder(const std::wstring& dir) { g_folderOverride = dir; }
