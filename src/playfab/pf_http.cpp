#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include "pf_http.h"
#include "pf_emu.h"
#include "../minhook/MinHook.h"
#include "../photon/pn_dns.h"
#include "../unreal_steam_emu.h"
#include "../steam_p2p_hook.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <security.h>
#include <schannel.h>
#include <winhttp.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern void ReFixLog(const char* fmt, ...);

namespace refix::playfab::http {
namespace {

constexpr uint32_t kPlayFabVirtIpHost = 0x7F510001u; // 127.81.0.1
constexpr const char* kPlayFabVirtIpStr = "127.81.0.1";

std::atomic<bool> g_active{ false };
std::atomic<bool> g_stop{ false };
std::atomic<uint16_t> g_httpsPort{ 0 };
SOCKET g_listenSock = INVALID_SOCKET;
std::thread g_acceptThread;

std::mutex g_cfgMu;
uint64_t g_steamId = 0;
std::string g_persona = "Player";

// Ephemeral RSA-2048 self-signed cert for *.playfabapi.com held strictly in memory
HCERTSTORE g_memStore = nullptr;
PCCERT_CONTEXT g_serverCert = nullptr;
HCRYPTPROV g_cryptProv = 0;
HCRYPTKEY g_cryptKey = 0;
CredHandle g_serverCred{};
bool g_credValid = false;

std::mutex g_rootStoreMu;
std::unordered_set<HCERTSTORE> g_rootStores;
thread_local PCCERT_CONTEXT t_yieldedRootCert = nullptr;
std::atomic<bool> g_cryptoInstalled{ false };
std::atomic<bool> g_certReady{ false };
std::mutex g_cryptoMu;
std::atomic<int> g_earlyCalls{ 0 };
std::atomic<int> g_openSysRootCalls{ 0 };
std::atomic<int> g_openStoreCalls{ 0 };
std::atomic<int> g_openStoreRootCalls{ 0 };
std::atomic<int> g_enumRootCalls{ 0 };
std::atomic<int> g_enumInjectCount{ 0 };
std::atomic<int> g_chainHookHits{ 0 };

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

std::string WideToUtf8(const wchar_t* w) {
    if (!w || !*w) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string out((size_t)n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

bool IsPlayFabHostInternal(const char* host) {
    if (!host || !*host) return false;
    std::string h = ToLowerAscii(host);
    size_t colon = h.find(':');
    if (colon != std::string::npos) h.resize(colon);
    const std::string suffix = ".playfabapi.com";
    if (h == "playfabapi.com") return true;
    return h.size() > suffix.size() && h.compare(h.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\b') out += "\\b";
        else if (c == '\f') out += "\\f";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            char buf[8];
            sprintf_s(buf, "\\u%04x", (unsigned)c);
            out += buf;
        } else {
            out.push_back((char)c);
        }
    }
    return out;
}

std::string Base64UrlEncode(const std::string& in) {
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    int val = 0, valb = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) {
            out.push_back(kTbl[(val >> valb) & 0x3F]);
            valb -= 6;
        }
    }
    if (valb > -6) out.push_back(kTbl[((val << 8) >> (valb + 8)) & 0x3F]);
    return out;
}

std::string MakeSyntheticJwt(const std::string& entityId, uint64_t steamId) {
    const std::string hdr = R"({"alg":"RS256","typ":"JWT","kid":"refix-pf-1"})";
    char payload[512];
    sprintf_s(payload,
        R"({"ec":"%s","ent":{"id":"%s","type":"title_player_account"},"aid":"%llu","iat":1700000000,"exp":4102444800,"iss":"https://playfabapi.com"})",
        entityId.c_str(), entityId.c_str(), (unsigned long long)steamId);
    const std::string sig = "refix-local-playfab-signature-0000000000000000";
    return Base64UrlEncode(hdr) + "." + Base64UrlEncode(payload) + "." + Base64UrlEncode(sig);
}

std::string ExtractJsonStringField(const std::string& body, const char* key) {
    if (!key || !*key) return "";
    std::string needle = std::string("\"") + key + "\"";
    size_t pos = body.find(needle);
    while (pos != std::string::npos) {
        size_t colon = body.find(':', pos + needle.size());
        if (colon == std::string::npos) break;
        size_t i = colon + 1;
        while (i < body.size() && (body[i] == ' ' || body[i] == '\t' || body[i] == '\r' || body[i] == '\n')) ++i;
        if (i < body.size() && body[i] == '"') {
            ++i;
            std::string val;
            while (i < body.size() && body[i] != '"') {
                if (body[i] == '\\' && i + 1 < body.size()) ++i;
                val.push_back(body[i++]);
            }
            return val;
        }
        pos = body.find(needle, pos + needle.size());
    }
    return "";
}

uint64_t ResolveSteamIdFromJson(const std::string& body, uint64_t fallbackSid) {
    static const char* kKeys[] = {
        "PlayFabId", "playfabId", "MasterPlayerAccountId", "masterPlayerAccountId",
        "Id", "id", "TargetId", "targetId", "UserId", "userId", "PlayerId", "playerId"
    };
    for (const char* k : kKeys) {
        std::string v = ExtractJsonStringField(body, k);
        if (!v.empty()) {
            uint64_t parsed = SteamIdFromEntityId(v.c_str());
            if (parsed >= 0x0110000100000000ULL) return parsed;
        }
    }
    // Fallback for anonymous C# FunctionParameter payloads passing a 16-hex PlayFab EntityId under any key
    for (size_t i = 0; i + 16 <= body.size(); ++i) {
        if ((i == 0 || body[i - 1] == '"') &&
            _strnicmp(body.c_str() + i, "01100001", 8) == 0 &&
            (i + 16 == body.size() || body[i + 16] == '"')) {
            uint64_t parsed = SteamIdFromEntityId(body.substr(i, 16).c_str());
            if (parsed >= 0x0110000100000000ULL) return parsed;
        }
    }
    return fallbackSid;
}

std::string ResolvePersonaForSteamId(uint64_t targetSid, uint64_t localSid, const std::string& localPersona) {
    if (targetSid == localSid || targetSid == 0) return localPersona.empty() ? "Player" : localPersona;
    const char* name = UnrealSteamEmu::GetFriendPersonaName(targetSid);
    if (name && name[0] && strcmp(name, "[unknown]") != 0) return name;
    return "Player_" + std::to_string(targetSid & 0xFFFFULL);
}

std::string MakeEntityProfileJson(const std::string& entId, const std::string& dispName) {
    const std::string escDisp = JsonEscape(dispName);
    const std::string escEnt = JsonEscape(entId);
    return "{\"Entity\":{\"Id\":\"" + escEnt + "\",\"Type\":\"title_player_account\"},"
           "\"DisplayName\":\"" + escDisp + "\",\"Language\":\"en\",\"VersionNumber\":1,"
           "\"Lineage\":{\"MasterPlayerAccountId\":\"" + escEnt + "\",\"TitlePlayerAccountId\":\"" + escEnt +
           "\",\"NamespaceId\":\"0000000000000000\",\"TitleId\":\"475A1\"},"
           "\"Statistics\":{},\"Objects\":{},\"Files\":{},\"Permissions\":[],\"ExperimentVariants\":[]}";
}

std::string BuildPlayFabRestResponse(const std::string& path, const std::string& body) {
    uint64_t sid = 0;
    std::string persona;
    {
        std::lock_guard<std::mutex> lock(g_cfgMu);
        sid = g_steamId;
        persona = g_persona;
    }
    if (!sid) sid = UnrealSteamEmu::GetLocalSteamID();
    if (!sid) sid = 76561198000000001ULL;
    const std::string entId = EntityIdFromSteamId(sid);
    const std::string jwt = MakeSyntheticJwt(entId, sid);
    const std::string escName = JsonEscape(persona);
    const std::string lowPath = ToLowerAscii(path);
    ReFixLog("[PlayFab-HTTP] REST %s (body=%zu)", path.c_str(), body.size());

    if (lowPath.find("/client/login") != std::string::npos || lowPath.find("/server/login") != std::string::npos) {
        char buf[2048];
        sprintf_s(buf,
            R"({"code":200,"status":"OK","data":{"SessionTicket":"%s---0000-00000000-7FFFFFFF","PlayFabId":"%s","NewlyCreated":false,"SettingsForUser":{"NeedsAttribution":false,"GatherDeviceInfo":false,"GatherFocusInfo":false},"EntityToken":{"EntityToken":"%s","TokenExpiration":"2099-12-31T23:59:59Z","Entity":{"Id":"%s","Type":"title_player_account","TypeString":"title_player_account"}},"InfoResultPayload":{"AccountInfo":{"PlayFabId":"%s","TitleInfo":{"DisplayName":"%s","isBanned":false},"SteamInfo":{"SteamId":"%llu","SteamName":"%s"}}}}})",
            entId.c_str(), entId.c_str(), jwt.c_str(), entId.c_str(), entId.c_str(),
            escName.c_str(), (unsigned long long)sid, escName.c_str());
        return buf;
    }

    if (lowPath.find("/authentication/getentitytoken") != std::string::npos) {
        char buf[1024];
        sprintf_s(buf,
            R"({"code":200,"status":"OK","data":{"EntityToken":"%s","TokenExpiration":"2099-12-31T23:59:59Z","Entity":{"Id":"%s","Type":"title_player_account","TypeString":"title_player_account"}}})",
            jwt.c_str(), entId.c_str());
        return buf;
    }

    if (lowPath.find("/profile/getprofiles") != std::string::npos) {
        const uint64_t targetSid = ResolveSteamIdFromJson(body, sid);
        const std::string targetEnt = EntityIdFromSteamId(targetSid);
        const std::string targetName = ResolvePersonaForSteamId(targetSid, sid, persona);
        return "{\"code\":200,\"status\":\"OK\",\"data\":{\"Profiles\":[" + MakeEntityProfileJson(targetEnt, targetName) + "]}}";
    }

    if (lowPath.find("/profile/getprofile") != std::string::npos) {
        const uint64_t targetSid = ResolveSteamIdFromJson(body, sid);
        const std::string targetEnt = EntityIdFromSteamId(targetSid);
        const std::string targetName = ResolvePersonaForSteamId(targetSid, sid, persona);
        return "{\"code\":200,\"status\":\"OK\",\"data\":{\"Profile\":" + MakeEntityProfileJson(targetEnt, targetName) + "}}";
    }

    if (lowPath.find("/client/executecloudscript") != std::string::npos || lowPath.find("/cloudscript/") != std::string::npos) {
        const std::string fn = ExtractJsonStringField(body, "FunctionName");
        const std::string fnLow = ToLowerAscii(fn);
        std::string fnRes = "{}";
        if (fnLow == "get_platform_id") {
            const uint64_t targetSid = ResolveSteamIdFromJson(body, sid);
            fnRes = "{\"Platform\":\"Steam\",\"Id\":\"" + std::to_string((unsigned long long)targetSid) + "\"}";
        } else if (fnLow == "get_blocked_users") {
            fnRes = "{\"Data\":{\"DataVersion\":1}}";
        } else if (fnLow == "set_game_network_cross_play") {
            fnRes = "{\"worldCode\":\"RFX001\"}";
        }
        return "{\"code\":200,\"status\":\"OK\",\"data\":{\"FunctionName\":\"" + JsonEscape(fn) +
               "\",\"Revision\":1,\"FunctionResult\":" + fnRes +
               ",\"ExecutionTimeSeconds\":0.001,\"ProcessorTimeSeconds\":0.001,\"MemoryConsumedBytes\":1024,\"APIRequestsIssued\":0,\"HttpRequestsIssued\":0}}";
    }

    if (lowPath.find("qosservers") != std::string::npos) {
        return R"({"code":200,"status":"OK","data":{"PageSize":10,"QosServers":[{"Region":"EastUs","ServerUrl":"127.0.0.1"},{"Region":"WestUs","ServerUrl":"127.0.0.1"},{"Region":"WestEurope","ServerUrl":"127.0.0.1"}]}})";
    }

    if (lowPath.find("gettitledata") != std::string::npos || lowPath.find("getuserdata") != std::string::npos) {
        return R"({"code":200,"status":"OK","data":{"Data":{},"DataVersion":1}})";
    }

    if (lowPath.find("getplayerstatistics") != std::string::npos) {
        return R"({"code":200,"status":"OK","data":{"Statistics":[]}})";
    }

    if (lowPath.find("/lobby/findlobbies") != std::string::npos) {
        return refix::playfab::HandleRestFindLobbies(body);
    }

    if (lowPath.find("/lobby/getlobby") != std::string::npos) {
        return refix::playfab::HandleRestGetLobby(body);
    }

    return R"({"code":200,"status":"OK","data":{}})";
}

// Loaded dynamically to avoid changing shared link inputs across targets.
struct SecApi {
    HMODULE hSec = nullptr;
    HMODULE hCrypt = nullptr;
    HMODULE hAdv = nullptr;
    SECURITY_STATUS(SEC_ENTRY* AcquireCredentialsHandleW)(LPWSTR, LPWSTR, unsigned long, void*, void*, SEC_GET_KEY_FN, void*, PCredHandle, PTimeStamp) = nullptr;
    SECURITY_STATUS(SEC_ENTRY* AcceptSecurityContext)(PCredHandle, PCtxtHandle, PSecBufferDesc, unsigned long, unsigned long, PCtxtHandle, PSecBufferDesc, unsigned long*, PTimeStamp) = nullptr;
    SECURITY_STATUS(SEC_ENTRY* DecryptMessage)(PCtxtHandle, PSecBufferDesc, unsigned long, unsigned long*) = nullptr;
    SECURITY_STATUS(SEC_ENTRY* EncryptMessage)(PCtxtHandle, unsigned long, PSecBufferDesc, unsigned long) = nullptr;
    SECURITY_STATUS(SEC_ENTRY* QueryContextAttributesW)(PCtxtHandle, unsigned long, void*) = nullptr;
    SECURITY_STATUS(SEC_ENTRY* FreeContextBuffer)(void*) = nullptr;
    SECURITY_STATUS(SEC_ENTRY* DeleteSecurityContext)(PCtxtHandle) = nullptr;
    SECURITY_STATUS(SEC_ENTRY* FreeCredentialsHandle)(PCredHandle) = nullptr;
    SECURITY_STATUS(SEC_ENTRY* ApplyControlToken)(PCtxtHandle, PSecBufferDesc) = nullptr;
    BOOL(WINAPI* CertStrToNameW)(DWORD, LPCWSTR, DWORD, void*, BYTE*, DWORD*, LPCWSTR*) = nullptr;
    BOOL(WINAPI* CryptEncodeObjectEx)(DWORD, LPCSTR, const void*, DWORD, PCRYPT_ENCODE_PARA, void*, DWORD*) = nullptr;
    PCCERT_CONTEXT(WINAPI* CertCreateSelfSignCertificate)(HCRYPTPROV_OR_NCRYPT_KEY_HANDLE, PCERT_NAME_BLOB, DWORD, PCRYPT_KEY_PROV_INFO, PCRYPT_ALGORITHM_IDENTIFIER, PSYSTEMTIME, PSYSTEMTIME, PCERT_EXTENSIONS) = nullptr;
    BOOL(WINAPI* CertSetCertificateContextProperty)(PCCERT_CONTEXT, DWORD, DWORD, const void*) = nullptr;
    HCERTSTORE(WINAPI* CertOpenStore)(LPCSTR, DWORD, HCRYPTPROV_LEGACY, DWORD, const void*) = nullptr;
    BOOL(WINAPI* CertAddCertificateContextToStore)(HCERTSTORE, PCCERT_CONTEXT, DWORD, PCCERT_CONTEXT*) = nullptr;
    PCCERT_CONTEXT(WINAPI* CertDuplicateCertificateContext)(PCCERT_CONTEXT) = nullptr;
    BOOL(WINAPI* CertFreeCertificateContext)(PCCERT_CONTEXT) = nullptr;
    BOOL(WINAPI* CertCloseStore)(HCERTSTORE, DWORD) = nullptr;
    BOOL(WINAPI* CryptAcquireContextW)(HCRYPTPROV*, LPCWSTR, LPCWSTR, DWORD, DWORD) = nullptr;
    BOOL(WINAPI* CryptGenKey)(HCRYPTPROV, ALG_ID, DWORD, HCRYPTKEY*) = nullptr;
    BOOL(WINAPI* CryptDestroyKey)(HCRYPTKEY) = nullptr;
    BOOL(WINAPI* CryptReleaseContext)(HCRYPTPROV, DWORD) = nullptr;

    bool Init() {
        hSec = LoadLibraryW(L"secur32.dll");
        hCrypt = LoadLibraryW(L"crypt32.dll");
        hAdv = LoadLibraryW(L"advapi32.dll");
        if (!hSec || !hCrypt || !hAdv) return false;
#define LOAD(mod, fn) fn = (decltype(fn))GetProcAddress(mod, #fn); if (!fn) return false
        LOAD(hSec, AcquireCredentialsHandleW);
        LOAD(hSec, AcceptSecurityContext);
        LOAD(hSec, DecryptMessage);
        LOAD(hSec, EncryptMessage);
        LOAD(hSec, QueryContextAttributesW);
        LOAD(hSec, FreeContextBuffer);
        LOAD(hSec, DeleteSecurityContext);
        LOAD(hSec, FreeCredentialsHandle);
        LOAD(hSec, ApplyControlToken);
        LOAD(hCrypt, CertStrToNameW);
        LOAD(hCrypt, CryptEncodeObjectEx);
        LOAD(hCrypt, CertCreateSelfSignCertificate);
        LOAD(hCrypt, CertSetCertificateContextProperty);
        LOAD(hCrypt, CertOpenStore);
        LOAD(hCrypt, CertAddCertificateContextToStore);
        LOAD(hCrypt, CertDuplicateCertificateContext);
        LOAD(hCrypt, CertFreeCertificateContext);
        LOAD(hCrypt, CertCloseStore);
        LOAD(hAdv, CryptAcquireContextW);
        LOAD(hAdv, CryptGenKey);
        LOAD(hAdv, CryptDestroyKey);
        LOAD(hAdv, CryptReleaseContext);
#undef LOAD
        return true;
    }
} g_sec;

bool CreateLoopbackPlayFabCert() {
    if (!g_sec.Init()) return false;

    wchar_t kContainer[64]{};
    swprintf_s(kContainer, L"ReFixPlayFabEphemeralTls_%lu", GetCurrentProcessId());
    g_sec.CryptAcquireContextW(&g_cryptProv, kContainer, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET | CRYPT_SILENT);
    if (!g_sec.CryptAcquireContextW(&g_cryptProv, kContainer, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET | CRYPT_SILENT)) {
        ReFixLog("[PlayFab-HTTP] CryptAcquireContextW failed (%lu)", GetLastError());
        return false;
    }
    if (!g_sec.CryptGenKey(g_cryptProv, AT_KEYEXCHANGE, (2048u << 16) | CRYPT_EXPORTABLE, &g_cryptKey)) {
        ReFixLog("[PlayFab-HTTP] CryptGenKey failed (%lu)", GetLastError());
        return false;
    }

    BYTE subjBuf[256]{};
    DWORD subjLen = sizeof(subjBuf);
    if (!g_sec.CertStrToNameW(X509_ASN_ENCODING, L"CN=*.playfabapi.com, O=ReFix", CERT_X500_NAME_STR, nullptr, subjBuf, &subjLen, nullptr)) {
        return false;
    }
    CERT_NAME_BLOB subjBlob{ subjLen, subjBuf };

    // Subject Alternative Name: DNS=*.playfabapi.com + DNS=playfabapi.com
    wchar_t dns1[] = L"*.playfabapi.com";
    wchar_t dns2[] = L"playfabapi.com";
    CERT_ALT_NAME_ENTRY sanEntries[2]{};
    sanEntries[0].dwAltNameChoice = CERT_ALT_NAME_DNS_NAME;
    sanEntries[0].pwszDNSName = dns1;
    sanEntries[1].dwAltNameChoice = CERT_ALT_NAME_DNS_NAME;
    sanEntries[1].pwszDNSName = dns2;
    CERT_ALT_NAME_INFO sanInfo{ 2, sanEntries };

    BYTE* sanEncoded = nullptr;
    DWORD sanEncodedLen = 0;
    if (!g_sec.CryptEncodeObjectEx(X509_ASN_ENCODING, X509_ALTERNATE_NAME, &sanInfo, CRYPT_ENCODE_ALLOC_FLAG, nullptr, &sanEncoded, &sanEncodedLen)) {
        return false;
    }

    // Basic Constraints: CA=TRUE so OpenSSL 1.1.1 accepts self-signed root + leaf cleanly
    CERT_BASIC_CONSTRAINTS2_INFO bcInfo{ TRUE, FALSE, 0 };
    BYTE* bcEncoded = nullptr;
    DWORD bcEncodedLen = 0;
    g_sec.CryptEncodeObjectEx(X509_ASN_ENCODING, X509_BASIC_CONSTRAINTS2, &bcInfo, CRYPT_ENCODE_ALLOC_FLAG, nullptr, &bcEncoded, &bcEncodedLen);

    // Key Usage: digitalSignature | keyEncipherment | keyCertSign | cRLSign (OpenSSL CA root check)
    BYTE kuByte = CERT_DIGITAL_SIGNATURE_KEY_USAGE | CERT_KEY_ENCIPHERMENT_KEY_USAGE |
                  CERT_KEY_CERT_SIGN_KEY_USAGE | CERT_CRL_SIGN_KEY_USAGE;
    CRYPT_BIT_BLOB kuBlob{ 1, &kuByte, 0 };
    BYTE* kuEncoded = nullptr;
    DWORD kuEncodedLen = 0;
    g_sec.CryptEncodeObjectEx(X509_ASN_ENCODING, X509_KEY_USAGE, &kuBlob, CRYPT_ENCODE_ALLOC_FLAG, nullptr, &kuEncoded, &kuEncodedLen);

    // Extended Key Usage: serverAuth
    LPSTR ekuOids[1] = { const_cast<LPSTR>(szOID_PKIX_KP_SERVER_AUTH) };
    CERT_ENHKEY_USAGE ekuInfo{ 1, ekuOids };
    BYTE* ekuEncoded = nullptr;
    DWORD ekuEncodedLen = 0;
    g_sec.CryptEncodeObjectEx(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &ekuInfo, CRYPT_ENCODE_ALLOC_FLAG, nullptr, &ekuEncoded, &ekuEncodedLen);

    CERT_EXTENSION exts[4]{};
    DWORD extCount = 0;
    exts[extCount].pszObjId = const_cast<LPSTR>(szOID_SUBJECT_ALT_NAME2);
    exts[extCount].fCritical = FALSE;
    exts[extCount].Value = { sanEncodedLen, sanEncoded };
    ++extCount;
    if (bcEncoded) {
        exts[extCount].pszObjId = const_cast<LPSTR>(szOID_BASIC_CONSTRAINTS2);
        exts[extCount].fCritical = TRUE;
        exts[extCount].Value = { bcEncodedLen, bcEncoded };
        ++extCount;
    }
    if (kuEncoded) {
        exts[extCount].pszObjId = const_cast<LPSTR>(szOID_KEY_USAGE);
        exts[extCount].fCritical = TRUE;
        exts[extCount].Value = { kuEncodedLen, kuEncoded };
        ++extCount;
    }
    if (ekuEncoded) {
        exts[extCount].pszObjId = const_cast<LPSTR>(szOID_ENHANCED_KEY_USAGE);
        exts[extCount].fCritical = FALSE;
        exts[extCount].Value = { ekuEncodedLen, ekuEncoded };
        ++extCount;
    }
    CERT_EXTENSIONS certExts{ extCount, exts };

    CRYPT_KEY_PROV_INFO kpi{};
    kpi.pwszContainerName = kContainer;
    kpi.pwszProvName = const_cast<LPWSTR>(MS_ENH_RSA_AES_PROV_W);
    kpi.dwProvType = PROV_RSA_AES;
    kpi.dwFlags = CRYPT_SILENT;
    kpi.dwKeySpec = AT_KEYEXCHANGE;

    CRYPT_ALGORITHM_IDENTIFIER sigAlg{};
    sigAlg.pszObjId = const_cast<LPSTR>(szOID_RSA_SHA256RSA);

    SYSTEMTIME stFrom{}, stTo{};
    GetSystemTime(&stFrom);
    stFrom.wYear = (stFrom.wYear > 2020) ? (stFrom.wYear - 1) : stFrom.wYear;
    stTo = stFrom;
    stTo.wYear += 10;

    PCCERT_CONTEXT selfCert = g_sec.CertCreateSelfSignCertificate(
        g_cryptProv, &subjBlob, 0, &kpi, &sigAlg, &stFrom, &stTo, &certExts);
    LocalFree(sanEncoded);
    if (bcEncoded) LocalFree(bcEncoded);
    if (kuEncoded) LocalFree(kuEncoded);
    if (ekuEncoded) LocalFree(ekuEncoded);
    if (!selfCert) {
        ReFixLog("[PlayFab-HTTP] CertCreateSelfSignCertificate failed (%lu)", GetLastError());
        return false;
    }

    g_memStore = g_sec.CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr);
    if (!g_memStore || !g_sec.CertAddCertificateContextToStore(g_memStore, selfCert, CERT_STORE_ADD_ALWAYS, &g_serverCert)) {
        g_sec.CertFreeCertificateContext(selfCert);
        return false;
    }
    g_sec.CertFreeCertificateContext(selfCert);

    SCHANNEL_CRED cred{};
    cred.dwVersion = SCHANNEL_CRED_VERSION;
    cred.cCreds = 1;
    cred.paCred = &g_serverCert;
    cred.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER | SP_PROT_TLS1_1_SERVER;
    cred.dwFlags = SCH_CRED_NO_DEFAULT_CREDS;
    TimeStamp exp{};
    SECURITY_STATUS st = g_sec.AcquireCredentialsHandleW(
        nullptr, const_cast<LPWSTR>(UNISP_NAME_W), SECPKG_CRED_INBOUND,
        nullptr, &cred, nullptr, nullptr, &g_serverCred, &exp);
    if (st != SEC_E_OK) {
        // Retry without explicit protocol mask for Wine/Proton Schannel compatibility.
        cred.grbitEnabledProtocols = 0;
        st = g_sec.AcquireCredentialsHandleW(
            nullptr, const_cast<LPWSTR>(UNISP_NAME_W), SECPKG_CRED_INBOUND,
            nullptr, &cred, nullptr, nullptr, &g_serverCred, &exp);
    }
    if (st != SEC_E_OK) {
        ReFixLog("[PlayFab-HTTP] AcquireCredentialsHandleW failed (0x%08lx)", (unsigned long)st);
        return false;
    }
    g_credValid = true;
    return true;
}

bool SendAllRaw(SOCKET s, const char* data, int len) {
    int off = 0;
    while (off < len) {
        int sent = send(s, data + off, len - off, 0);
        if (sent <= 0) return false;
        off += sent;
    }
    return true;
}

bool TlsEncryptAndSend(SOCKET s, PCtxtHandle hCtx, const SecPkgContext_StreamSizes& sizes, const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        size_t chunk = (len - off > sizes.cbMaximumMessage) ? sizes.cbMaximumMessage : (len - off);
        std::vector<BYTE> io(sizes.cbHeader + chunk + sizes.cbTrailer);
        memcpy(io.data() + sizes.cbHeader, data + off, chunk);
        SecBuffer bufs[4]{};
        bufs[0] = { sizes.cbHeader, SECBUFFER_STREAM_HEADER, io.data() };
        bufs[1] = { (unsigned long)chunk, SECBUFFER_DATA, io.data() + sizes.cbHeader };
        bufs[2] = { sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, io.data() + sizes.cbHeader + chunk };
        bufs[3] = { 0, SECBUFFER_EMPTY, nullptr };
        SecBufferDesc desc{ SECBUFFER_VERSION, 4, bufs };
        if (g_sec.EncryptMessage(hCtx, 0, &desc, 0) != SEC_E_OK) return false;
        int total = (int)(bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer);
        if (!SendAllRaw(s, (const char*)io.data(), total)) return false;
        off += chunk;
    }
    return true;
}

void HandleHttpsClient(SOCKET s) {
    SteamP2PHook::RegisterInternalSocket((uintptr_t)s);
    DWORD tv = 5000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));

    CtxtHandle hCtx{};
    bool hasCtx = false;
    std::vector<BYTE> inBuf;
    inBuf.reserve(16384);
    BYTE tmp[4096];

    bool handshakeDone = false;
    SECURITY_STATUS lastTlsErr = SEC_E_OK;
    int lastRecvErr = 0;
    while (!handshakeDone && !g_stop.load()) {
        if (inBuf.empty()) {
            int n = recv(s, (char*)tmp, sizeof(tmp), 0);
            if (n <= 0) {
                lastRecvErr = (n == 0) ? -1 : WSAGetLastError();
                break;
            }
            inBuf.insert(inBuf.end(), tmp, tmp + n);
        }
        SecBuffer inSec[2]{};
        inSec[0] = { (unsigned long)inBuf.size(), SECBUFFER_TOKEN, inBuf.data() };
        inSec[1] = { 0, SECBUFFER_EMPTY, nullptr };
        SecBufferDesc inDesc{ SECBUFFER_VERSION, 2, inSec };

        SecBuffer outSec[1]{};
        outSec[0] = { 0, SECBUFFER_TOKEN, nullptr };
        SecBufferDesc outDesc{ SECBUFFER_VERSION, 1, outSec };

        DWORD flags = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY | ASC_REQ_EXTENDED_ERROR | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM;
        DWORD outFlags = 0;
        TimeStamp ts{};
        SECURITY_STATUS st = g_sec.AcceptSecurityContext(
            &g_serverCred, hasCtx ? &hCtx : nullptr, &inDesc, flags, SECURITY_NATIVE_DREP,
            &hCtx, &outDesc, &outFlags, &ts);
        if (st == SEC_E_OK || st == SEC_I_CONTINUE_NEEDED) {
            hasCtx = true;
            if (outSec[0].cbBuffer > 0 && outSec[0].pvBuffer) {
                SendAllRaw(s, (const char*)outSec[0].pvBuffer, (int)outSec[0].cbBuffer);
                g_sec.FreeContextBuffer(outSec[0].pvBuffer);
            }
            if (inSec[1].BufferType == SECBUFFER_EXTRA && inSec[1].cbBuffer > 0) {
                size_t keep = inSec[1].cbBuffer;
                memmove(inBuf.data(), inBuf.data() + (inBuf.size() - keep), keep);
                inBuf.resize(keep);
            } else {
                inBuf.clear();
            }
            if (st == SEC_E_OK) handshakeDone = true;
        } else if (st == SEC_E_INCOMPLETE_MESSAGE) {
            int n = recv(s, (char*)tmp, sizeof(tmp), 0);
            if (n <= 0) {
                lastRecvErr = (n == 0) ? -2 : WSAGetLastError();
                break;
            }
            inBuf.insert(inBuf.end(), tmp, tmp + n);
        } else {
            lastTlsErr = st;
            if (outSec[0].pvBuffer) g_sec.FreeContextBuffer(outSec[0].pvBuffer);
            break;
        }
    }

    if (!handshakeDone) {
        static int s_tlsFailLogs = 0;
        if (s_tlsFailLogs < 10) {
            ++s_tlsFailLogs;
            ReFixLog("[PlayFab-HTTP] TLS handshake incomplete (sec=0x%08lx, recv=%d, hasCtx=%d, buf=%zu, early=%d, sysRoot=%d, openStore=%d, openRoot=%d, inject=%d, chain=%d)",
                     (unsigned long)lastTlsErr, lastRecvErr, hasCtx ? 1 : 0, inBuf.size(),
                     g_earlyCalls.load(), g_openSysRootCalls.load(), g_openStoreCalls.load(),
                     g_openStoreRootCalls.load(), g_enumInjectCount.load(), g_chainHookHits.load());
        }
    }

    SecPkgContext_StreamSizes sizes{};
    if (handshakeDone && g_sec.QueryContextAttributesW(&hCtx, SECPKG_ATTR_STREAM_SIZES, &sizes) == SEC_E_OK) {
        std::string httpReq;
        size_t hdrEnd = std::string::npos;
        size_t contentLen = 0;
        for (int iter = 0; iter < 64 && !g_stop.load(); ++iter) {
            if (!inBuf.empty()) {
                SecBuffer dBufs[4]{};
                dBufs[0] = { (unsigned long)inBuf.size(), SECBUFFER_DATA, inBuf.data() };
                for (int i = 1; i < 4; ++i) dBufs[i] = { 0, SECBUFFER_EMPTY, nullptr };
                SecBufferDesc dDesc{ SECBUFFER_VERSION, 4, dBufs };
                SECURITY_STATUS st = g_sec.DecryptMessage(&hCtx, &dDesc, 0, nullptr);
                if (st == SEC_E_OK) {
                    const BYTE* extraPtr = nullptr;
                    size_t extraLen = 0;
                    for (int i = 0; i < 4; ++i) {
                        if (dBufs[i].BufferType == SECBUFFER_DATA && dBufs[i].cbBuffer > 0) {
                            httpReq.append((const char*)dBufs[i].pvBuffer, dBufs[i].cbBuffer);
                        } else if (dBufs[i].BufferType == SECBUFFER_EXTRA && dBufs[i].cbBuffer > 0) {
                            extraPtr = (const BYTE*)dBufs[i].pvBuffer;
                            extraLen = dBufs[i].cbBuffer;
                        }
                    }
                    if (extraPtr && extraLen > 0) {
                        memmove(inBuf.data(), extraPtr, extraLen);
                        inBuf.resize(extraLen);
                    } else {
                        inBuf.clear();
                    }
                    if (hdrEnd == std::string::npos) {
                        hdrEnd = httpReq.find("\r\n\r\n");
                        if (hdrEnd != std::string::npos) {
                            std::string hdrs = ToLowerAscii(httpReq.substr(0, hdrEnd));
                            size_t cl = hdrs.find("content-length:");
                            if (cl != std::string::npos) contentLen = (size_t)_atoi64(hdrs.c_str() + cl + 15);
                        }
                    }
                    if (hdrEnd != std::string::npos && httpReq.size() >= hdrEnd + 4 + contentLen) break;
                    continue;
                } else if (st == SEC_I_CONTEXT_EXPIRED) {
                    break;
                } else if (st != SEC_E_INCOMPLETE_MESSAGE) {
                    static int s_decFailLogs = 0;
                    if (s_decFailLogs < 10) {
                        ++s_decFailLogs;
                        ReFixLog("[PlayFab-HTTP] DecryptMessage status=0x%08lx", (unsigned long)st);
                    }
                    break;
                }
            }
            int n = recv(s, (char*)tmp, sizeof(tmp), 0);
            if (n <= 0) break;
            inBuf.insert(inBuf.end(), tmp, tmp + n);
        }

        if (hdrEnd != std::string::npos) {
            size_t sp1 = httpReq.find(' ');
            size_t sp2 = (sp1 != std::string::npos) ? httpReq.find(' ', sp1 + 1) : std::string::npos;
            std::string path = (sp1 != std::string::npos && sp2 != std::string::npos)
                ? httpReq.substr(sp1 + 1, sp2 - sp1 - 1)
                : "/";
            std::string reqBody = (httpReq.size() > hdrEnd + 4) ? httpReq.substr(hdrEnd + 4) : "";
            std::string jsonBody = BuildPlayFabRestResponse(path, reqBody);
            char respHdr[256];
            sprintf_s(respHdr,
                "HTTP/1.1 200 OK\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                jsonBody.size());
            std::string fullResp = std::string(respHdr) + jsonBody;
            TlsEncryptAndSend(s, &hCtx, sizes, fullResp.data(), fullResp.size());
        } else {
            static int s_hdrMissLogs = 0;
            if (s_hdrMissLogs < 10) {
                ++s_hdrMissLogs;
                ReFixLog("[PlayFab-HTTP] No HTTP request after TLS handshake (bytes=%zu, wsa=%d)", httpReq.size(), WSAGetLastError());
            }
        }
    }

    if (hasCtx) g_sec.DeleteSecurityContext(&hCtx);
    SteamP2PHook::UnregisterInternalSocket((uintptr_t)s);
    closesocket(s);
}

void HttpsAcceptLoop() {
    while (!g_stop.load()) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(g_listenSock, &fds);
        timeval tv{ 0, 100000 };
        int sel = select(0, &fds, nullptr, nullptr, &tv);
        if (sel > 0 && FD_ISSET(g_listenSock, &fds)) {
            sockaddr_in cli{};
            int cliLen = sizeof(cli);
            SOCKET client = accept(g_listenSock, (sockaddr*)&cli, &cliLen);
            if (client != INVALID_SOCKET) {
                static int s_acceptLogs = 0;
                if (s_acceptLogs < 5) {
                    ++s_acceptLogs;
                    ReFixLog("[PlayFab-HTTP] Accepted loopback TLS client socket %llu", (unsigned long long)client);
                }
                std::thread(HandleHttpsClient, client).detach();
            }
        }
    }
}

// Injects the in-memory ephemeral CA into process ROOT store enumeration.
decltype(&CertOpenSystemStoreW) TrueCertOpenSystemStoreW = nullptr;
decltype(&CertOpenStore) TrueCertOpenStore = nullptr;
decltype(&CertEnumCertificatesInStore) TrueCertEnumCertificatesInStore = nullptr;
decltype(&CertCloseStore) TrueCertCloseStore = nullptr;

bool IsTrackedRootStore(HCERTSTORE h) {
    if (!h) return false;
    std::lock_guard<std::mutex> lock(g_rootStoreMu);
    return g_rootStores.count(h) != 0;
}

HCERTSTORE WINAPI HookCertOpenSystemStoreW(HCRYPTPROV_LEGACY hProv, LPCWSTR szSubsystemProtocol) {
    HCERTSTORE h = TrueCertOpenSystemStoreW(hProv, szSubsystemProtocol);
    if (h && g_certReady.load(std::memory_order_acquire) && szSubsystemProtocol && _wcsicmp(szSubsystemProtocol, L"ROOT") == 0) {
        g_openSysRootCalls.fetch_add(1, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(g_rootStoreMu);
        g_rootStores.insert(h);
    }
    return h;
}

HCERTSTORE WINAPI HookCertOpenStore(LPCSTR lpszStoreProvider, DWORD dwEncoding, HCRYPTPROV_LEGACY hProv, DWORD dwFlags, const void* pvPara) {
    HCERTSTORE h = TrueCertOpenStore(lpszStoreProvider, dwEncoding, hProv, dwFlags, pvPara);
    g_openStoreCalls.fetch_add(1, std::memory_order_relaxed);
    if (h && g_certReady.load(std::memory_order_acquire) && pvPara) {
        uintptr_t pVal = (uintptr_t)lpszStoreProvider;
        bool isRoot = false;
        if (pVal == (uintptr_t)CERT_STORE_PROV_SYSTEM_W || pVal == (uintptr_t)CERT_STORE_PROV_SYSTEM_REGISTRY_W) {
            const wchar_t* w = (const wchar_t*)pvPara;
            if (w && _wcsicmp(w, L"ROOT") == 0) isRoot = true;
        } else if (pVal == (uintptr_t)CERT_STORE_PROV_SYSTEM_A || pVal == (uintptr_t)CERT_STORE_PROV_SYSTEM_REGISTRY_A) {
            const char* a = (const char*)pvPara;
            if (a && _stricmp(a, "ROOT") == 0) isRoot = true;
        }
        if (isRoot) {
            g_openStoreRootCalls.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(g_rootStoreMu);
            g_rootStores.insert(h);
        }
    }
    return h;
}

PCCERT_CONTEXT WINAPI HookCertEnumCertificatesInStore(HCERTSTORE hCertStore, PCCERT_CONTEXT pPrevCertContext) {
    if (g_certReady.load(std::memory_order_acquire) && g_serverCert && pPrevCertContext != nullptr && pPrevCertContext == t_yieldedRootCert) {
        g_sec.CertFreeCertificateContext(t_yieldedRootCert);
        t_yieldedRootCert = nullptr;
        SetLastError((DWORD)CRYPT_E_NOT_FOUND);
        return nullptr;
    }
    PCCERT_CONTEXT real = TrueCertEnumCertificatesInStore(hCertStore, pPrevCertContext);
    if (!real && g_certReady.load(std::memory_order_acquire) && g_serverCert && IsTrackedRootStore(hCertStore)) {
        g_enumRootCalls.fetch_add(1, std::memory_order_relaxed);
        g_enumInjectCount.fetch_add(1, std::memory_order_relaxed);
        PCCERT_CONTEXT dup = g_sec.CertDuplicateCertificateContext(g_serverCert);
        t_yieldedRootCert = dup;
        return dup;
    }
    return real;
}

BOOL WINAPI HookCertCloseStore(HCERTSTORE hCertStore, DWORD dwFlags) {
    {
        std::lock_guard<std::mutex> lock(g_rootStoreMu);
        g_rootStores.erase(hCertStore);
    }
    return TrueCertCloseStore(hCertStore, dwFlags);
}

bool IsLoopbackPlayFabCert(PCCERT_CONTEXT cert) {
    if (!cert || !g_serverCert || !g_certReady.load(std::memory_order_acquire)) return false;
    return cert->cbCertEncoded == g_serverCert->cbCertEncoded &&
           memcmp(cert->pbCertEncoded, g_serverCert->pbCertEncoded, cert->cbCertEncoded) == 0;
}

bool ChainContainsLoopbackPlayFabCert(PCCERT_CHAIN_CONTEXT chain) {
    if (!chain || !g_serverCert || !g_certReady.load(std::memory_order_acquire)) return false;
    for (DWORD i = 0; i < chain->cChain; ++i) {
        PCERT_SIMPLE_CHAIN sc = chain->rgpChain ? chain->rgpChain[i] : nullptr;
        if (!sc) continue;
        for (DWORD j = 0; j < sc->cElement; ++j) {
            PCERT_CHAIN_ELEMENT el = sc->rgpElement ? sc->rgpElement[j] : nullptr;
            if (el && IsLoopbackPlayFabCert(el->pCertContext)) return true;
        }
    }
    return false;
}

void ClearChainErrors(PCERT_CHAIN_CONTEXT chain) {
    if (!chain) return;
    chain->TrustStatus.dwErrorStatus = CERT_TRUST_NO_ERROR;
    for (DWORD i = 0; i < chain->cChain; ++i) {
        PCERT_SIMPLE_CHAIN sc = chain->rgpChain ? chain->rgpChain[i] : nullptr;
        if (!sc) continue;
        sc->TrustStatus.dwErrorStatus = CERT_TRUST_NO_ERROR;
        for (DWORD j = 0; j < sc->cElement; ++j) {
            PCERT_CHAIN_ELEMENT el = sc->rgpElement ? sc->rgpElement[j] : nullptr;
            if (el) el->TrustStatus.dwErrorStatus = CERT_TRUST_NO_ERROR;
        }
    }
}

decltype(&CertGetCertificateChain) TrueCertGetCertificateChain = nullptr;
decltype(&CertVerifyCertificateChainPolicy) TrueCertVerifyCertificateChainPolicy = nullptr;

BOOL WINAPI HookCertGetCertificateChain(
    HCERTCHAINENGINE hChainEngine, PCCERT_CONTEXT pCertContext, LPFILETIME pTime,
    HCERTSTORE hAdditionalStore, PCERT_CHAIN_PARA pChainPara, DWORD dwFlags,
    LPVOID pvReserved, PCCERT_CHAIN_CONTEXT* ppChainContext) {
    BOOL ok = TrueCertGetCertificateChain(hChainEngine, pCertContext, pTime, hAdditionalStore, pChainPara, dwFlags, pvReserved, ppChainContext);
    if (ok && ppChainContext && *ppChainContext && IsLoopbackPlayFabCert(pCertContext)) {
        ClearChainErrors(const_cast<PCERT_CHAIN_CONTEXT>(*ppChainContext));
        g_chainHookHits.fetch_add(1, std::memory_order_relaxed);
    }
    return ok;
}

BOOL WINAPI HookCertVerifyCertificateChainPolicy(
    LPCSTR pszPolicyOID, PCCERT_CHAIN_CONTEXT pChainContext,
    PCERT_CHAIN_POLICY_PARA pPolicyPara, PCERT_CHAIN_POLICY_STATUS pPolicyStatus) {
    BOOL ok = TrueCertVerifyCertificateChainPolicy(pszPolicyOID, pChainContext, pPolicyPara, pPolicyStatus);
    if (pPolicyStatus && ChainContainsLoopbackPlayFabCert(pChainContext)) {
        bool hostAllowed = true;
        if (pszPolicyOID == CERT_CHAIN_POLICY_SSL && pPolicyPara && pPolicyPara->pvExtraPolicyPara) {
            const auto* ssl = (const SSL_EXTRA_CERT_CHAIN_POLICY_PARA*)pPolicyPara->pvExtraPolicyPara;
            if (ssl->cbSize >= sizeof(SSL_EXTRA_CERT_CHAIN_POLICY_PARA) && ssl->pwszServerName && ssl->pwszServerName[0]) {
                std::string srv = WideToUtf8(ssl->pwszServerName);
                hostAllowed = IsPlayFabHostInternal(srv.c_str());
            }
        }
        if (hostAllowed) {
            pPolicyStatus->dwError = 0;
            pPolicyStatus->lChainIndex = -1;
            pPolicyStatus->lElementIndex = -1;
            g_chainHookHits.fetch_add(1, std::memory_order_relaxed);
            return TRUE;
        }
    }
    return ok;
}

// Routes *.playfabapi.com via virtual 127.81.0.1 to loopback TLS when SteamP2PHook is inactive.
int (WSAAPI* TrueConnect)(SOCKET, const sockaddr*, int) = nullptr;

int WSAAPI HookConnectFallback(SOCKET s, const sockaddr* name, int namelen) {
    sockaddr_storage out{};
    int outLen = namelen;
    if (TranslateConnectEndpoint(name, out, outLen)) {
        return TrueConnect(s, (const sockaddr*)&out, outLen);
    }
    return TrueConnect(s, name, namelen);
}

// WinHTTP detours for PlayFab native SDKs.
struct WinHttpConnectInfo {
    std::string host;
    INTERNET_PORT port = 0;
};
struct WinHttpReqState {
    bool isPlayFab = false;
    std::string host;
    std::string path;
    std::string reqBody;
    std::string respBody;
    size_t readOffset = 0;
    bool ready = false;
};

std::mutex g_whMu;
std::unordered_map<HINTERNET, WinHttpConnectInfo> g_whConns;
std::unordered_map<HINTERNET, WinHttpReqState> g_whReqs;

decltype(&WinHttpConnect) TrueWinHttpConnect = nullptr;
decltype(&WinHttpOpenRequest) TrueWinHttpOpenRequest = nullptr;
decltype(&WinHttpSendRequest) TrueWinHttpSendRequest = nullptr;
decltype(&WinHttpWriteData) TrueWinHttpWriteData = nullptr;
decltype(&WinHttpReceiveResponse) TrueWinHttpReceiveResponse = nullptr;
decltype(&WinHttpQueryDataAvailable) TrueWinHttpQueryDataAvailable = nullptr;
decltype(&WinHttpReadData) TrueWinHttpReadData = nullptr;
decltype(&WinHttpQueryHeaders) TrueWinHttpQueryHeaders = nullptr;
decltype(&WinHttpCloseHandle) TrueWinHttpCloseHandle = nullptr;

HINTERNET WINAPI HookWinHttpConnect(HINTERNET hSession, LPCWSTR pswzServerName, INTERNET_PORT nServerPort, DWORD dwReserved) {
    HINTERNET h = TrueWinHttpConnect(hSession, pswzServerName, nServerPort, dwReserved);
    if (h && g_active.load() && pswzServerName) {
        std::string host = WideToUtf8(pswzServerName);
        if (IsPlayFabHostInternal(host.c_str())) {
            std::lock_guard<std::mutex> lock(g_whMu);
            g_whConns[h] = WinHttpConnectInfo{ host, nServerPort };
        }
    }
    return h;
}

HINTERNET WINAPI HookWinHttpOpenRequest(HINTERNET hConnect, LPCWSTR pwszVerb, LPCWSTR pwszObjectName, LPCWSTR pwszVersion, LPCWSTR pwszReferrer, LPCWSTR* ppwszAcceptTypes, DWORD dwFlags) {
    HINTERNET h = TrueWinHttpOpenRequest(hConnect, pwszVerb, pwszObjectName, pwszVersion, pwszReferrer, ppwszAcceptTypes, dwFlags);
    if (h && g_active.load()) {
        std::lock_guard<std::mutex> lock(g_whMu);
        auto it = g_whConns.find(hConnect);
        if (it != g_whConns.end()) {
            WinHttpReqState st;
            st.isPlayFab = true;
            st.host = it->second.host;
            st.path = WideToUtf8(pwszObjectName);
            g_whReqs[h] = std::move(st);
        }
    }
    return h;
}

BOOL WINAPI HookWinHttpSendRequest(HINTERNET hRequest, LPCWSTR lpszHeaders, DWORD dwHeadersLength, LPVOID lpOptional, DWORD dwOptionalLength, DWORD dwTotalLength, DWORD_PTR dwContext) {
    {
        std::lock_guard<std::mutex> lock(g_whMu);
        auto it = g_whReqs.find(hRequest);
        if (it != g_whReqs.end() && it->second.isPlayFab) {
            if (lpOptional && dwOptionalLength > 0) {
                it->second.reqBody.assign((const char*)lpOptional, dwOptionalLength);
            }
            it->second.respBody = BuildPlayFabRestResponse(it->second.path, it->second.reqBody);
            it->second.readOffset = 0;
            it->second.ready = true;
            return TRUE;
        }
    }
    return TrueWinHttpSendRequest(hRequest, lpszHeaders, dwHeadersLength, lpOptional, dwOptionalLength, dwTotalLength, dwContext);
}

BOOL WINAPI HookWinHttpWriteData(HINTERNET hRequest, LPCVOID lpBuffer, DWORD dwNumberOfBytesToWrite, LPDWORD lpdwNumberOfBytesWritten) {
    {
        std::lock_guard<std::mutex> lock(g_whMu);
        auto it = g_whReqs.find(hRequest);
        if (it != g_whReqs.end() && it->second.isPlayFab) {
            if (lpBuffer && dwNumberOfBytesToWrite > 0) {
                it->second.reqBody.append((const char*)lpBuffer, dwNumberOfBytesToWrite);
                it->second.respBody = BuildPlayFabRestResponse(it->second.path, it->second.reqBody);
            }
            if (lpdwNumberOfBytesWritten) *lpdwNumberOfBytesWritten = dwNumberOfBytesToWrite;
            return TRUE;
        }
    }
    return TrueWinHttpWriteData(hRequest, lpBuffer, dwNumberOfBytesToWrite, lpdwNumberOfBytesWritten);
}

BOOL WINAPI HookWinHttpReceiveResponse(HINTERNET hRequest, LPVOID lpReserved) {
    {
        std::lock_guard<std::mutex> lock(g_whMu);
        auto it = g_whReqs.find(hRequest);
        if (it != g_whReqs.end() && it->second.isPlayFab) {
            if (!it->second.ready) {
                it->second.respBody = BuildPlayFabRestResponse(it->second.path, it->second.reqBody);
                it->second.ready = true;
            }
            return TRUE;
        }
    }
    return TrueWinHttpReceiveResponse(hRequest, lpReserved);
}

BOOL WINAPI HookWinHttpQueryDataAvailable(HINTERNET hRequest, LPDWORD lpdwNumberOfBytesAvailable) {
    {
        std::lock_guard<std::mutex> lock(g_whMu);
        auto it = g_whReqs.find(hRequest);
        if (it != g_whReqs.end() && it->second.isPlayFab) {
            size_t rem = (it->second.respBody.size() > it->second.readOffset)
                ? (it->second.respBody.size() - it->second.readOffset)
                : 0;
            if (lpdwNumberOfBytesAvailable) *lpdwNumberOfBytesAvailable = (DWORD)rem;
            return TRUE;
        }
    }
    return TrueWinHttpQueryDataAvailable(hRequest, lpdwNumberOfBytesAvailable);
}

BOOL WINAPI HookWinHttpReadData(HINTERNET hRequest, LPVOID lpBuffer, DWORD dwNumberOfBytesToRead, LPDWORD lpdwNumberOfBytesRead) {
    {
        std::lock_guard<std::mutex> lock(g_whMu);
        auto it = g_whReqs.find(hRequest);
        if (it != g_whReqs.end() && it->second.isPlayFab) {
            size_t rem = (it->second.respBody.size() > it->second.readOffset)
                ? (it->second.respBody.size() - it->second.readOffset)
                : 0;
            DWORD n = (rem < dwNumberOfBytesToRead) ? (DWORD)rem : dwNumberOfBytesToRead;
            if (n > 0 && lpBuffer) {
                memcpy(lpBuffer, it->second.respBody.data() + it->second.readOffset, n);
                it->second.readOffset += n;
            }
            if (lpdwNumberOfBytesRead) *lpdwNumberOfBytesRead = n;
            return TRUE;
        }
    }
    return TrueWinHttpReadData(hRequest, lpBuffer, dwNumberOfBytesToRead, lpdwNumberOfBytesRead);
}

BOOL WINAPI HookWinHttpQueryHeaders(HINTERNET hRequest, DWORD dwInfoLevel, LPCWSTR pwszName, LPVOID lpBuffer, LPDWORD lpdwBufferLength, LPDWORD lpdwIndex) {
    {
        std::lock_guard<std::mutex> lock(g_whMu);
        auto it = g_whReqs.find(hRequest);
        if (it != g_whReqs.end() && it->second.isPlayFab) {
            const DWORD q = dwInfoLevel & 0xFFFFu;
            const bool asNum = (dwInfoLevel & WINHTTP_QUERY_FLAG_NUMBER) != 0;
            if (q == WINHTTP_QUERY_STATUS_CODE) {
                if (asNum && lpBuffer && lpdwBufferLength && *lpdwBufferLength >= sizeof(DWORD)) {
                    *(DWORD*)lpBuffer = 200;
                    *lpdwBufferLength = sizeof(DWORD);
                    return TRUE;
                }
                const wchar_t* s = L"200";
                DWORD need = 8;
                if (!lpBuffer || !lpdwBufferLength || *lpdwBufferLength < need) {
                    if (lpdwBufferLength) *lpdwBufferLength = need;
                    SetLastError(ERROR_INSUFFICIENT_BUFFER);
                    return FALSE;
                }
                memcpy(lpBuffer, s, need);
                *lpdwBufferLength = 6;
                return TRUE;
            }
            if (q == WINHTTP_QUERY_CONTENT_LENGTH && asNum && lpBuffer && lpdwBufferLength && *lpdwBufferLength >= sizeof(DWORD)) {
                *(DWORD*)lpBuffer = (DWORD)it->second.respBody.size();
                *lpdwBufferLength = sizeof(DWORD);
                return TRUE;
            }
            if (q == WINHTTP_QUERY_CONTENT_TYPE) {
                const wchar_t* ct = L"application/json; charset=utf-8";
                DWORD need = (DWORD)((wcslen(ct) + 1) * sizeof(wchar_t));
                if (!lpBuffer || !lpdwBufferLength || *lpdwBufferLength < need) {
                    if (lpdwBufferLength) *lpdwBufferLength = need;
                    SetLastError(ERROR_INSUFFICIENT_BUFFER);
                    return FALSE;
                }
                memcpy(lpBuffer, ct, need);
                *lpdwBufferLength = need - sizeof(wchar_t);
                return TRUE;
            }
            SetLastError(ERROR_WINHTTP_HEADER_NOT_FOUND);
            return FALSE;
        }
    }
    return TrueWinHttpQueryHeaders(hRequest, dwInfoLevel, pwszName, lpBuffer, lpdwBufferLength, lpdwIndex);
}

BOOL WINAPI HookWinHttpCloseHandle(HINTERNET hInternet) {
    {
        std::lock_guard<std::mutex> lock(g_whMu);
        g_whConns.erase(hInternet);
        g_whReqs.erase(hInternet);
    }
    return TrueWinHttpCloseHandle(hInternet);
}

void InstallHook(HMODULE mod, const char* name, void* detour, void** orig) {
    if (!mod) return;
    void* target = (void*)GetProcAddress(mod, name);
    if (!target) return;
    MH_STATUS st = MH_CreateHook(target, detour, orig);
    if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
        MH_EnableHook(target);
    }
}

} // namespace

std::string EntityIdFromSteamId(uint64_t steamId) {
    char buf[32];
    sprintf_s(buf, "%016llX", (unsigned long long)(steamId ? steamId : 76561198000000001ULL));
    return buf;
}

uint64_t SteamIdFromEntityId(const char* entityId) {
    if (!entityId || !*entityId) return 0;
    uint64_t v = _strtoui64(entityId, nullptr, 16);
    if (v >= 0x0110000100000000ULL) return v;
    uint64_t d = _strtoui64(entityId, nullptr, 10);
    return d >= 0x0110000100000000ULL ? d : v;
}

void InstallCryptoHooks() {
    g_earlyCalls.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(g_cryptoMu);
    if (g_cryptoInstalled.load(std::memory_order_acquire)) return;
    MH_Initialize();
    if (CreateLoopbackPlayFabCert()) {
        g_certReady.store(true, std::memory_order_release);
        InstallHook(g_sec.hCrypt, "CertOpenSystemStoreW", (void*)&HookCertOpenSystemStoreW, (void**)&TrueCertOpenSystemStoreW);
        InstallHook(g_sec.hCrypt, "CertOpenStore", (void*)&HookCertOpenStore, (void**)&TrueCertOpenStore);
        InstallHook(g_sec.hCrypt, "CertEnumCertificatesInStore", (void*)&HookCertEnumCertificatesInStore, (void**)&TrueCertEnumCertificatesInStore);
        InstallHook(g_sec.hCrypt, "CertCloseStore", (void*)&HookCertCloseStore, (void**)&TrueCertCloseStore);
        InstallHook(g_sec.hCrypt, "CertGetCertificateChain", (void*)&HookCertGetCertificateChain, (void**)&TrueCertGetCertificateChain);
        InstallHook(g_sec.hCrypt, "CertVerifyCertificateChainPolicy", (void*)&HookCertVerifyCertificateChainPolicy, (void**)&TrueCertVerifyCertificateChainPolicy);
    }
    g_cryptoInstalled.store(true, std::memory_order_release);
}

bool Install(uint64_t steamId, const std::string& personaName) {
    {
        std::lock_guard<std::mutex> lock(g_cfgMu);
        if (steamId) g_steamId = steamId;
        if (!personaName.empty()) g_persona = personaName;
    }
    if (g_active.exchange(true)) return true;

    MH_Initialize();

    InstallCryptoHooks();
    if (g_certReady.load(std::memory_order_acquire)) {
        SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (ls != INVALID_SOCKET) {
            SteamP2PHook::RegisterInternalSocket((uintptr_t)ls);
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = 0;
            int alen = sizeof(addr);
            if (bind(ls, (const sockaddr*)&addr, sizeof(addr)) == 0 &&
                getsockname(ls, (sockaddr*)&addr, &alen) == 0 &&
                listen(ls, 32) == 0) {
                g_listenSock = ls;
                g_httpsPort.store(ntohs(addr.sin_port), std::memory_order_release);
                g_stop.store(false);
                g_acceptThread = std::thread(HttpsAcceptLoop);
                ReFixLog("[PlayFab-HTTP] Loopback PlayFab HTTPS responder listening on 127.0.0.1:%u (early=%d sysRoot=%d openStore=%d openRoot=%d inject=%d)",
                         (unsigned)g_httpsPort.load(), g_earlyCalls.load(), g_openSysRootCalls.load(),
                         g_openStoreCalls.load(), g_openStoreRootCalls.load(), g_enumInjectCount.load());
            } else {
                SteamP2PHook::UnregisterInternalSocket((uintptr_t)ls);
                closesocket(ls);
            }
        }
    }

    PnDns::EnsureHooks();
    HMODULE ws2 = LoadLibraryW(L"ws2_32.dll");
    if (ws2) {
        void* pConnect = (void*)GetProcAddress(ws2, "connect");
        if (pConnect && MH_CreateHook(pConnect, (void*)&HookConnectFallback, (void**)&TrueConnect) == MH_OK) {
            MH_EnableHook(pConnect);
        }
    }

    HMODULE wh = LoadLibraryW(L"winhttp.dll");
    InstallHook(wh, "WinHttpConnect", (void*)&HookWinHttpConnect, (void**)&TrueWinHttpConnect);
    InstallHook(wh, "WinHttpOpenRequest", (void*)&HookWinHttpOpenRequest, (void**)&TrueWinHttpOpenRequest);
    InstallHook(wh, "WinHttpSendRequest", (void*)&HookWinHttpSendRequest, (void**)&TrueWinHttpSendRequest);
    InstallHook(wh, "WinHttpWriteData", (void*)&HookWinHttpWriteData, (void**)&TrueWinHttpWriteData);
    InstallHook(wh, "WinHttpReceiveResponse", (void*)&HookWinHttpReceiveResponse, (void**)&TrueWinHttpReceiveResponse);
    InstallHook(wh, "WinHttpQueryDataAvailable", (void*)&HookWinHttpQueryDataAvailable, (void**)&TrueWinHttpQueryDataAvailable);
    InstallHook(wh, "WinHttpReadData", (void*)&HookWinHttpReadData, (void**)&TrueWinHttpReadData);
    InstallHook(wh, "WinHttpQueryHeaders", (void*)&HookWinHttpQueryHeaders, (void**)&TrueWinHttpQueryHeaders);
    InstallHook(wh, "WinHttpCloseHandle", (void*)&HookWinHttpCloseHandle, (void**)&TrueWinHttpCloseHandle);

    return true;
}

void Shutdown() {
    if (!g_active.exchange(false)) return;
    g_stop.store(true);
    if (g_listenSock != INVALID_SOCKET) {
        SteamP2PHook::UnregisterInternalSocket((uintptr_t)g_listenSock);
        closesocket(g_listenSock);
        g_listenSock = INVALID_SOCKET;
    }
    if (g_acceptThread.joinable()) g_acceptThread.join();
    if (g_credValid && g_sec.FreeCredentialsHandle) {
        g_sec.FreeCredentialsHandle(&g_serverCred);
        g_credValid = false;
    }
    if (g_serverCert && g_sec.CertFreeCertificateContext) {
        g_sec.CertFreeCertificateContext(g_serverCert);
        g_serverCert = nullptr;
    }
    if (g_memStore && g_sec.CertCloseStore) {
        g_sec.CertCloseStore(g_memStore, 0);
        g_memStore = nullptr;
    }
    if (g_cryptKey && g_sec.CryptDestroyKey) {
        g_sec.CryptDestroyKey(g_cryptKey);
        g_cryptKey = 0;
    }
    if (g_cryptProv && g_sec.CryptReleaseContext) {
        g_sec.CryptReleaseContext(g_cryptProv, 0);
        g_cryptProv = 0;
    }
}

bool IsActive() {
    return g_active.load(std::memory_order_acquire);
}

bool IsHttpsReady() {
    return g_active.load(std::memory_order_acquire) &&
           g_certReady.load(std::memory_order_acquire) &&
           g_httpsPort.load(std::memory_order_acquire) != 0;
}

bool IsPlayFabHost(const char* host) {
    return IsPlayFabHostInternal(host);
}

const char* VirtualIpString() {
    return kPlayFabVirtIpStr;
}

const wchar_t* VirtualIpWideString() {
    return L"127.81.0.1";
}

void* PlayFabHostEnt() {
    static in_addr kPfInAddr;
    static char* kPfAddrPtrs[2];
    static char* kPfAliases[1] = { nullptr };
    static char kPfHost[64] = "playfabapi.com";
    static hostent kPfHe{};
    kPfInAddr.s_addr = htonl(kPlayFabVirtIpHost);
    kPfAddrPtrs[0] = (char*)&kPfInAddr;
    kPfAddrPtrs[1] = nullptr;
    kPfHe.h_name = kPfHost;
    kPfHe.h_aliases = kPfAliases;
    kPfHe.h_addrtype = AF_INET;
    kPfHe.h_length = sizeof(in_addr);
    kPfHe.h_addr_list = kPfAddrPtrs;
    return &kPfHe;
}

bool IsPlayFabVirtualAddr(const sockaddr* addr) {
    if (!addr || addr->sa_family != AF_INET) return false;
    const auto* sin = (const sockaddr_in*)addr;
    return ntohl(sin->sin_addr.s_addr) == kPlayFabVirtIpHost;
}

bool TranslateConnectEndpoint(const sockaddr* inAddr, sockaddr_storage& outAddr, int& outLen) {
    const uint16_t port = g_httpsPort.load(std::memory_order_acquire);
    if (!g_active.load(std::memory_order_acquire) || port == 0 || !inAddr) return false;
    if (inAddr->sa_family == AF_INET) {
        const auto* sin = (const sockaddr_in*)inAddr;
        if (ntohl(sin->sin_addr.s_addr) != kPlayFabVirtIpHost || ntohs(sin->sin_port) != 443) return false;
        memset(&outAddr, 0, sizeof(outAddr));
        auto* dst = (sockaddr_in*)&outAddr;
        dst->sin_family = AF_INET;
        dst->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        dst->sin_port = htons(port);
        outLen = sizeof(sockaddr_in);
        return true;
    }
    if (inAddr->sa_family == AF_INET6) {
        const auto* sin6 = (const sockaddr_in6*)inAddr;
        if (ntohs(sin6->sin6_port) != 443) return false;
        const BYTE* b = sin6->sin6_addr.s6_addr;
        static const BYTE kV4Mapped[12] = { 0,0,0,0,0,0,0,0,0,0,0xFF,0xFF };
        if (memcmp(b, kV4Mapped, 12) != 0) return false;
        uint32_t ipv4 = ((uint32_t)b[12] << 24) | ((uint32_t)b[13] << 16) | ((uint32_t)b[14] << 8) | (uint32_t)b[15];
        if (ipv4 != kPlayFabVirtIpHost) return false;
        memset(&outAddr, 0, sizeof(outAddr));
        auto* dst6 = (sockaddr_in6*)&outAddr;
        dst6->sin6_family = AF_INET6;
        memcpy(dst6->sin6_addr.s6_addr, kV4Mapped, 12);
        dst6->sin6_addr.s6_addr[12] = 127;
        dst6->sin6_addr.s6_addr[13] = 0;
        dst6->sin6_addr.s6_addr[14] = 0;
        dst6->sin6_addr.s6_addr[15] = 1;
        dst6->sin6_port = htons(port);
        outLen = sizeof(sockaddr_in6);
        return true;
    }
    return false;
}

} // namespace refix::playfab::http
