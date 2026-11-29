// See blu_license.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "blu_license.h"
#include "blu_keys.h"

#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <mutex>
#include <vector>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "advapi32.lib")

namespace refix::overlay::blu {
namespace {

constexpr char kCodeAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";   // Crockford base32: no I, L, O, U
constexpr size_t kCodeChars = 20, kMaxToken = 1024, kSignatureBytes = 64;
constexpr ULONGLONG kRecheckMs = 60 * 1000;

bool Sha256(const std::string& data, uint8_t out[32]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    const bool ok = BCryptHash(alg, nullptr, 0, (PUCHAR)data.data(), (ULONG)data.size(), out, 32) >= 0;
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool VerifySignature(const std::string& message, const std::vector<uint8_t>& sig, const uint8_t* publicKey) {
    uint8_t digest[32];
    if (sig.size() != kSignatureBytes || !Sha256(message, digest)) return false;
    struct { BCRYPT_ECCKEY_BLOB head; uint8_t xy[64]; } blob = { { BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32 }, {} };
    memcpy(blob.xy, publicKey, sizeof(blob.xy));
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) >= 0) {
        if (BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, (PUCHAR)&blob, sizeof(blob), 0) >= 0) {
            ok = BCryptVerifySignature(key, nullptr, digest, sizeof(digest), (PUCHAR)sig.data(), (ULONG)sig.size(), 0) == 0;
            BCryptDestroyKey(key);
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    return ok;
}

bool FromBase64Url(const std::string& in, std::vector<uint8_t>& out) {
    out.clear();
    uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '-') v = 62;
        else if (c == '_') v = 63;
        else return false;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((uint8_t)(acc >> bits));
        }
    }
    return !out.empty();
}

// Identifiers of this PC. Never sent anywhere: only a hash that includes the activation code leaves the PC.
std::string MachineSecret() {
    std::string id;
    if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) {
        // Every Wine / Proton prefix has its own MachineGuid: use the Linux machine's, so one PC stays one PC.
        std::ifstream f("Z:\\etc\\machine-id");
        std::getline(f, id);
        if (!id.empty()) return "linux|" + id;
    }
    char guid[64] = {};
    DWORD size = sizeof(guid);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Cryptography", "MachineGuid",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, guid, &size) != ERROR_SUCCESS || !guid[0])
        return "";
    id = guid;
    // The motherboard's UUID (SMBIOS "system information", type 1), so a copied registry is not enough.
    const UINT need = GetSystemFirmwareTable('RSMB', 0, nullptr, 0);
    std::vector<uint8_t> raw(need);
    if (need > 8 && GetSystemFirmwareTable('RSMB', 0, raw.data(), need) == need) {
        for (size_t p = 8; p + 4 <= raw.size();) {   // 8: the RawSMBIOSData header
            const uint8_t type = raw[p], len = raw[p + 1];
            if (len < 4 || p + len > raw.size()) break;
            if (type == 1 && len >= 24) {
                id += '|';
                id.append((const char*)&raw[p + 8], 16);
                break;
            }
            size_t next = p + len;                    // skip the strings that follow, ended by a double zero
            while (next + 1 < raw.size() && (raw[next] || raw[next + 1])) ++next;
            p = next + 2;
        }
    }
    return id;
}

// ---- Stored licence ---------------------------------------------------------------------------------------------
std::mutex g_mu;
std::wstring g_dir;
Status g_status = Status::None;
long long g_expires = 0;
std::string g_code;
ULONGLONG g_checkedAt = 0;
bool g_checked = false;

std::wstring File() { return g_dir + L"\\blu.lic"; }

bool Write(const std::string& code, const std::string& token, long long lastSeen) {
    std::ofstream f(File(), std::ios::binary | std::ios::trunc);
    return f && (f << code << '\n' << token << '\n' << lastSeen << '\n').good();
}

void CheckLocked() {
    g_checked = true;
    g_checkedAt = GetTickCount64();
    g_status = Status::None;
    g_expires = 0;
    g_code.clear();
    if (g_dir.empty()) return;
    std::ifstream f(File(), std::ios::binary);
    std::string code, token, seen;
    if (!f || !std::getline(f, code) || !std::getline(f, token)) return;
    std::getline(f, seen);
    f.close();
    const long long now = (long long)time(nullptr), lastSeen = std::atoll(seen.c_str());
    code = NormalizeCode(code);
    g_status = code.empty() ? Status::Invalid : Verify(token, DeviceTag(code), kPublicKey, now, lastSeen, &g_expires);
    if (g_status != Status::Invalid) g_code = code;
    if (g_status == Status::Active && now > lastSeen + 3600) Write(code, token, now);   // clock watermark, at most hourly
}

void Refresh() {
    if (!g_checked || GetTickCount64() - g_checkedAt >= kRecheckMs) CheckLocked();
}

} // namespace

std::string NormalizeCode(const std::string& typed) {
    std::string s;
    for (char c : typed) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) s += c;
        else if (c != '-' && c != ' ' && c != '\t' && c != '\r' && c != '\n') return "";
        if (s.size() > 3 + kCodeChars) return "";
    }
    if (s.size() != 3 + kCodeChars || s.compare(0, 3, "BLU") != 0) return "";
    std::string out = "BLU";
    for (size_t i = 0; i < kCodeChars; ++i) {
        char c = s[3 + i];
        if (c == 'O') c = '0';                       // the usual misreadings
        if (c == 'I' || c == 'L') c = '1';
        if (!strchr(kCodeAlphabet, c)) return "";
        if (i % 5 == 0) out += '-';
        out += c;
    }
    return out;
}

std::string DeviceTag(const std::string& code) {
    const std::string machine = MachineSecret();
    uint8_t d[32];
    if (machine.empty() || !Sha256("ReFix-BLU-device|" + machine + "|" + code, d)) return "";
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (uint8_t b : d) { out += hex[b >> 4]; out += hex[b & 15]; }
    return out;
}

Status Verify(const std::string& token, const std::string& deviceTag, const uint8_t* publicKey, long long now,
              long long lastSeen, long long* expires) {
    if (expires) *expires = 0;
    if (token.size() > kMaxToken || token.compare(0, 5, "BLU1.") != 0) return Status::Invalid;
    const size_t dot = token.find('.', 5);
    if (dot == std::string::npos) return Status::Invalid;
    std::vector<uint8_t> payload, sig;
    if (!FromBase64Url(token.substr(5, dot - 5), payload) || !FromBase64Url(token.substr(dot + 1), sig)) return Status::Invalid;
    // The signature covers everything before the second dot, version prefix included.
    if (!VerifySignature(token.substr(0, dot), sig, publicKey)) return Status::Invalid;
    const std::string text(payload.begin(), payload.end());
    const size_t a = text.find('|'), b = text.find('|', a + 1), c = text.find('|', b + 1);
    if (a == std::string::npos || b == std::string::npos || c == std::string::npos || text.substr(0, a) != "1") return Status::Invalid;
    const std::string device = text.substr(a + 1, b - a - 1);
    const long long issued = std::atoll(text.c_str() + b + 1), until = std::atoll(text.c_str() + c + 1);
    if (issued <= 0 || until <= issued) return Status::Invalid;
    if (deviceTag.empty() || device != deviceTag) return Status::WrongDevice;
    if (expires) *expires = until;
    // `issued` is the server's time of this very activation (or move), so a clock set before it is wrong.
    if (now + kClockSlack < std::max(issued, lastSeen)) return Status::ClockWrong;
    return now < until && lastSeen < until ? Status::Active : Status::Expired;
}

void Init(const std::wstring& dir) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (dir == g_dir) return;
    g_dir = dir;
    g_checked = false;
}

bool Save(const std::string& code, const std::string& token) {
    std::lock_guard<std::mutex> lock(g_mu);
    const long long now = (long long)time(nullptr);
    if (g_dir.empty() || Verify(token, DeviceTag(code), kPublicKey, now, 0) != Status::Active) return false;
    CreateDirectoryW(g_dir.c_str(), nullptr);
    const bool ok = Write(code, token, now);
    CheckLocked();
    return ok;
}

void Remove() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_dir.empty()) DeleteFileW(File().c_str());
    CheckLocked();
}

Status State() { std::lock_guard<std::mutex> lock(g_mu); Refresh(); return g_status; }
bool Active() { return State() == Status::Active; }
long long Expires() { std::lock_guard<std::mutex> lock(g_mu); Refresh(); return g_expires; }
std::string SavedCode() { std::lock_guard<std::mutex> lock(g_mu); Refresh(); return g_code; }

bool StyleAllowed(int style, bool member) { return member || style == 0; }
bool PackAllowed(const std::string& packId, bool member) {
    return member || packId == "soft" || packId.compare(0, 2, "c_") == 0;
}

ui::Appearance Gate(ui::Appearance wanted, bool member) {
    if (!member) {
        wanted.style = 0;
        wanted.primary = 0;
        wanted.secondary = 0;
    }
    return wanted;
}

std::string GatePack(const std::string& wanted, bool member) { return PackAllowed(wanted, member) ? wanted : "soft"; }

} // namespace refix::overlay::blu
