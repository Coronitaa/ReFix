// See overlay_sound_packs.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_sound_packs.h"
#include "overlay_i18n.h"
#include "profile_store.h"
#include "overlay_host.h"

#include <windows.h>
#include <initguid.h>   // the Media Foundation GUIDs below are defined in this file, no mfuuid.lib
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <random>

using Microsoft::WRL::ComPtr;

namespace refix::overlay::sound {
namespace {

constexpr const wchar_t* kCueFiles[kCueGroupCount] = { L"open.wav", L"close.wav", L"click.wav", L"move.wav", L"notify.wav", L"achievement.wav" };
constexpr const wchar_t* kCueKeys[kCueGroupCount] = { L"Open", L"Close", L"Click", L"Move", L"Notify", L"Achievement" };
constexpr DWORD kMaxSourceBytes = 64u * 1024 * 1024;   // a WAV bigger than this is not a cue

std::wstring Widen(const std::string& s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring SoundsRoot() { return profiles::RootDir() + L"\\Sounds"; }

// Empty for anything that is not a generated custom id: no name ever becomes a path.
std::wstring PackDir(const std::string& id) {
    return IsCustomPackId(id) ? SoundsRoot() + L"\\" + Widen(id) : std::wstring();
}

std::wstring PackIni(const std::string& id) { return PackDir(id) + L"\\pack.ini"; }

std::wstring ReadIni(const std::string& id, const wchar_t* section, const wchar_t* key) {
    wchar_t buf[256] = {};
    GetPrivateProfileStringW(section, key, L"", buf, 256, PackIni(id).c_str());
    return buf;
}

// pack.ini starts with a UTF-16 byte-order mark so the INI APIs keep names and file names in Unicode.
bool WritePackIni(const std::string& id, const std::wstring& name) {
    const std::wstring text = L"\xFEFF[Pack]\r\n";
    HANDLE f = CreateFileW(PackIni(id).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const BOOL ok = WriteFile(f, text.data(), (DWORD)(text.size() * 2), &wrote, nullptr);
    CloseHandle(f);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const std::wstring created = std::to_wstring(((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime);
    return ok && WritePrivateProfileStringW(L"Pack", L"Name", name.c_str(), PackIni(id).c_str()) &&
           WritePrivateProfileStringW(L"Pack", L"Created", created.c_str(), PackIni(id).c_str());
}

std::vector<PackInfo> g_packs;
bool g_packsLoaded = false;

void AddBuiltins(std::vector<PackInfo>& out) {
    for (int i = 0; i < BuiltinPackCount(); ++i) {
        const BuiltinPack& p = BuiltinPacks()[i];
        out.push_back({ p.id, p.nameEn, p.nameEs, false, p.descEn, p.descEs });
    }
}

void Rescan() {
    struct Found { unsigned long long created; PackInfo info; };
    std::vector<Found> found;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((SoundsRoot() + L"\\c_*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::string id = Narrow(fd.cFileName);
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !IsCustomPackId(id)) continue;
            std::wstring name = SanitizePackName(ReadIni(id, L"Pack", L"Name"));
            if (name.empty()) name = L"?";
            const std::string utf8 = Narrow(name);
            found.push_back({ _wcstoui64(ReadIni(id, L"Pack", L"Created").c_str(), nullptr, 10), { id, utf8, utf8, true, "", "" } });
        } while (FindNextFileW(h, &fd) && found.size() < (size_t)kMaxCustomPacks);
        FindClose(h);
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.created < b.created; });
    g_packs.clear();
    AddBuiltins(g_packs);
    for (const Found& f : found) g_packs.push_back(f.info);
    g_packsLoaded = true;
}

bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const DWORD size = GetFileSize(f, nullptr);
    bool ok = size != INVALID_FILE_SIZE && size <= kMaxSourceBytes;
    DWORD got = 0;
    if (ok) {
        out.resize(size);
        ok = ReadFile(f, out.data(), size, &got, nullptr) && got == size;
    }
    CloseHandle(f);
    return ok;
}

bool WriteFileAtomic(const std::wstring& path, const std::vector<uint8_t>& bytes) {
    const std::wstring tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const BOOL ok = WriteFile(f, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    CloseHandle(f);
    if (ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}

// ---- Decoding: WAV by hand, everything else (MP3, M4A, AAC, WMA, FLAC...) through Media Foundation ----
// Media Foundation is loaded on demand: Windows N editions without the Media Feature Pack simply lack it.

using StartupFn = HRESULT(WINAPI*)(ULONG, DWORD);
using ShutdownFn = HRESULT(WINAPI*)();
using CreateTypeFn = HRESULT(WINAPI*)(IMFMediaType**);
using CreateReaderFn = HRESULT(WINAPI*)(LPCWSTR, IMFAttributes*, IMFSourceReader**);

bool SetPcmMono(IMFSourceReader* reader) {
    ComPtr<IMFMediaType> t;
    const HMODULE plat = GetModuleHandleW(L"mfplat.dll");
    const auto create = (CreateTypeFn)GetProcAddress(plat, "MFCreateMediaType");
    if (!create || FAILED(create(&t))) return false;
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
    t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
    t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 2);
    t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kRate * 2);
    return SUCCEEDED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, t.Get()));
}

// Reads just over kMaxCustomSeconds (Conform cuts the rest), so a long song is never decoded whole.
void ReadSamples(IMFSourceReader* reader, std::vector<int16_t>& mono) {
    const size_t want = (size_t)((kMaxCustomSeconds + 0.1f) * kRate);
    while (mono.size() < want) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample)) ||
            (flags & MF_SOURCE_READERF_ENDOFSTREAM) || !sample) break;
        ComPtr<IMFMediaBuffer> buf;
        BYTE* data = nullptr;
        DWORD len = 0;
        if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || FAILED(buf->Lock(&data, nullptr, &len))) break;
        const int16_t* s = (const int16_t*)data;
        mono.insert(mono.end(), s, s + len / 2);
        buf->Unlock();
    }
}

bool DecodeWithMf(const std::wstring& path, Pcm& out) {
    const HMODULE plat = LoadLibraryW(L"mfplat.dll"), rd = LoadLibraryW(L"mfreadwrite.dll");
    if (!plat || !rd) return false;
    const auto startup = (StartupFn)GetProcAddress(plat, "MFStartup");
    const auto shutdown = (ShutdownFn)GetProcAddress(plat, "MFShutdown");
    const auto create = (CreateReaderFn)GetProcAddress(rd, "MFCreateSourceReaderFromURL");
    if (!startup || !shutdown || !create || FAILED(startup(MF_VERSION, MFSTARTUP_LITE))) return false;
    bool ok = false;
    {
        ComPtr<IMFSourceReader> reader;
        if (SUCCEEDED(create(path.c_str(), nullptr, &reader)) && SetPcmMono(reader.Get())) {
            out.rate = kRate;
            ReadSamples(reader.Get(), out.mono);
            ok = !out.mono.empty();
        }
    }
    shutdown();
    return ok;
}

ImportError Decode(const std::wstring& path, Pcm& out) {
    std::vector<uint8_t> bytes;
    const bool read = ReadFileBytes(path, bytes);
    if (!read && GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return ImportError::Unreadable;
    if (read && ParseWav(bytes.data(), bytes.size(), out)) return ImportError::None;
    if (DecodeWithMf(path, out)) return ImportError::None;
    return read ? ImportError::Unsupported : ImportError::Unreadable;
}

// ---- The file dialog (own thread, own STA) ----

// Owned by the overlay window: an owned window always stays above its owner (even a topmost one), and the
// overlay is disabled while the dialog is open.
bool PickFile(HWND owner, std::wstring& path) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return false;
    const std::wstring audio = Widen(i18n::T("Audio files", "Archivos de audio"));
    const std::wstring all = Widen(i18n::T("All files", "Todos los archivos"));
    const std::wstring title = Widen(i18n::T("Choose a sound", "Elige un sonido"));
    const COMDLG_FILTERSPEC filters[] = { { audio.c_str(), L"*.wav;*.mp3;*.m4a;*.aac;*.wma;*.flac" }, { all.c_str(), L"*.*" } };
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    dlg->SetFileTypes(2, filters);
    dlg->SetTitle(title.c_str());
    const HRESULT shown = dlg->Show(owner);
    ComPtr<IShellItem> item;
    PWSTR name = nullptr;
    if (FAILED(shown) || FAILED(dlg->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) return false;
    path = name;
    CoTaskMemFree(name);
    return true;
}

std::mutex g_importMu;
bool g_busy = false;
bool g_haveResult = false;
ImportResult g_result;

struct Job { std::string packId; CueGroup group; HWND owner = nullptr; };

ImportError Store(const Job& job, const std::wstring& path) {
    Pcm pcm;
    ImportError err = Decode(path, pcm);
    if (err != ImportError::None) return err;
    if (!Conform(pcm)) return ImportError::Silent;
    const std::wstring dir = PackDir(job.packId);
    if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) return ImportError::Disk;   // deleted meanwhile
    if (!WriteFileAtomic(dir + L"\\" + kCueFiles[(int)job.group], WriteWav(pcm.mono, kRate))) return ImportError::Disk;
    const size_t slash = path.find_last_of(L"\\/");
    WritePrivateProfileStringW(L"Files", kCueKeys[(int)job.group], path.substr(slash == std::wstring::npos ? 0 : slash + 1).c_str(),
                               PackIni(job.packId).c_str());
    return ImportError::None;
}

DWORD WINAPI ImportThread(void* arg) {
    std::unique_ptr<Job> job((Job*)arg);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ImportResult res;
    res.packId = job->packId;
    res.group = job->group;
    std::wstring path;
    res.error = PickFile(job->owner, path) ? Store(*job, path) : ImportError::Cancelled;
    if (SUCCEEDED(com)) CoUninitialize();
    std::lock_guard<std::mutex> lock(g_importMu);
    g_result = res;
    g_haveResult = true;
    return 0;
}

} // namespace

const std::vector<PackInfo>& Packs() {
    if (!g_packsLoaded) Rescan();
    return g_packs;
}

bool PackExists(const std::string& id) {
    const std::wstring dir = PackDir(id);
    return !dir.empty() && GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::string CreatePack(const std::string& nameUtf8) {
    if (Packs().size() >= (size_t)(BuiltinPackCount() + kMaxCustomPacks)) return "";
    std::wstring name = SanitizePackName(Widen(nameUtf8));
    if (name.empty()) name = L"?";
    CreateDirectoryW(profiles::RootDir().c_str(), nullptr);
    CreateDirectoryW(SoundsRoot().c_str(), nullptr);
    std::random_device rd;
    for (int tries = 0; tries < 8; ++tries) {
        const std::string id = MakePackId(rd());
        if (CreateDirectoryW(PackDir(id).c_str(), nullptr)) {   // fails when the id exists: pick another
            if (WritePackIni(id, name)) {
                g_packsLoaded = false;
                return id;
            }
            RemoveDirectoryW(PackDir(id).c_str());
            return "";
        }
    }
    return "";
}

bool RenamePack(const std::string& id, const std::string& nameUtf8) {
    const std::wstring name = SanitizePackName(Widen(nameUtf8));
    if (name.empty() || !PackExists(id)) return false;
    const bool ok = WritePrivateProfileStringW(L"Pack", L"Name", name.c_str(), PackIni(id).c_str()) != FALSE;
    g_packsLoaded = false;
    return ok;
}

bool DeletePack(const std::string& id) {
    const std::wstring dir = PackDir(id);
    if (dir.empty()) return false;
    for (const wchar_t* f : kCueFiles) DeleteFileW((dir + L"\\" + f).c_str());
    DeleteFileW((dir + L"\\pack.ini").c_str());
    const bool ok = RemoveDirectoryW(dir.c_str()) != FALSE;   // fails (kept) if the player put other files there
    g_packsLoaded = false;
    return ok;
}

std::string CueFileName(const std::string& id, CueGroup group) {
    const std::wstring dir = PackDir(id);
    if (dir.empty() || GetFileAttributesW((dir + L"\\" + kCueFiles[(int)group]).c_str()) == INVALID_FILE_ATTRIBUTES) return "";
    const std::wstring name = ReadIni(id, L"Files", kCueKeys[(int)group]);
    return Narrow(name.empty() ? kCueFiles[(int)group] : name);
}

bool ClearCue(const std::string& id, CueGroup group) {
    const std::wstring dir = PackDir(id);
    if (dir.empty()) return false;
    DeleteFileW((dir + L"\\" + kCueFiles[(int)group]).c_str());
    WritePrivateProfileStringW(L"Files", kCueKeys[(int)group], nullptr, PackIni(id).c_str());
    return true;
}

bool LoadCustomCue(const std::string& id, CueGroup group, std::vector<int16_t>& pcm) {
    const std::wstring dir = PackDir(id);
    std::vector<uint8_t> bytes;
    Pcm p;
    if (dir.empty() || !ReadFileBytes(dir + L"\\" + kCueFiles[(int)group], bytes) || !ParseWav(bytes.data(), bytes.size(), p) ||
        p.rate != kRate || p.mono.empty())
        return false;
    pcm = std::move(p.mono);
    return true;
}

bool BeginImport(const std::string& packId, CueGroup group) {
    if (!PackExists(packId)) return false;
    std::lock_guard<std::mutex> lock(g_importMu);
    if (g_busy) return false;
    HANDLE t = CreateThread(nullptr, 0, ImportThread, new Job{ packId, group, host::Window() }, 0, nullptr);
    if (!t) return false;
    CloseHandle(t);
    g_busy = true;
    return true;
}

bool ImportBusy() {
    std::lock_guard<std::mutex> lock(g_importMu);
    return g_busy;
}

bool PollImport(ImportResult& out) {
    std::lock_guard<std::mutex> lock(g_importMu);
    if (!g_haveResult) return false;
    out = g_result;
    g_haveResult = false;
    g_busy = false;
    return true;
}

} // namespace refix::overlay::sound
