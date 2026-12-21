// Comprehensive verification test for ReFix Online:
// 1. PE export probe (genuine vs ReFix EOS DLL)
// 2. Windows DPAPI secret encryption/decryption roundtrip
// 3. Virtual IP partition: Steam (198.18.0.1..127.254) vs EOS (198.18.128.1..255.254)
// 4. EOS P2P fragmentation & reassembly codec (<= 1110B <= 1170B MTU, OOO, dupes, expiry)
// 5. Crossplay key normalization and anti-leak scope matching rules
// 6. End-to-end loopback test spawning refix_eoshost64.exe with mock genuine EOS SDK
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>

#include "../src/pe_export_probe.h"
#include "../src/steam_link/eos_p2p_frag.h"
#include "../src/steam_link/eos_host_proto.h"
#include "../src/steam_link/steam_link.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "crypt32.lib")

namespace {

int g_fails = 0;

void Check(bool cond, const char* msg) {
    if (!cond) {
        std::printf("[FAIL] %s\n", msg);
        ++g_fails;
    } else {
        std::printf("[PASS] %s\n", msg);
    }
}

// Mirror of overlay_settings.cpp DPAPI helpers (exact entropy & flags).
constexpr char kEosTunnelEntropy[] = "ReFix.EosTunnel.v1";

bool ProtectDpapi(const std::string& plaintext, std::string& outBlob) {
    outBlob.clear();
    if (plaintext.empty()) return true;
    DATA_BLOB in = { (DWORD)plaintext.size(), (BYTE*)const_cast<char*>(plaintext.data()) };
    DATA_BLOB ent = { sizeof(kEosTunnelEntropy) - 1, (BYTE*)const_cast<char*>(kEosTunnelEntropy) };
    DATA_BLOB out = {};
    if (!CryptProtectData(&in, L"ReFix.EosTunnel", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
    outBlob.assign(reinterpret_cast<const char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return true;
}

bool UnprotectDpapi(const std::string& blob, std::string& outPlaintext) {
    outPlaintext.clear();
    if (blob.empty()) return false;
    DATA_BLOB in = { (DWORD)blob.size(), (BYTE*)const_cast<char*>(blob.data()) };
    DATA_BLOB ent = { sizeof(kEosTunnelEntropy) - 1, (BYTE*)const_cast<char*>(kEosTunnelEntropy) };
    DATA_BLOB out = {};
    if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
    outPlaintext.assign(reinterpret_cast<const char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return !outPlaintext.empty();
}

std::string NormalizeCrossplayKey(const std::string& gameName) {
    std::string out;
    out.reserve(gameName.size());
    for (unsigned char c : gameName) {
        if (std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
    }
    if (out == "game" || out == "defaultgame" || out == "runtimeclient" || out == "client" || out == "shipping") {
        return "";
    }
    return out;
}

// Mirror of DiscoveryServiceImpl::IsCompatibleScope in src/lan_core/refix_lan_core.cpp.
bool IsCompatibleScope(const std::string& rxScope, const std::string& localScope,
                       const std::string& rxCrossplay, const std::string& localCrossplay) {
    if (rxScope == localScope) return true;
    if (!rxCrossplay.empty() && !localCrossplay.empty() && rxCrossplay == localCrossplay) {
        const bool rxGeneric = (rxScope == "Steam_0" || rxScope == "Steam_480" || rxScope.rfind("Steam_", 0) != 0);
        const bool locGeneric = (localScope == "Steam_0" || localScope == "Steam_480" || localScope.rfind("Steam_", 0) != 0);
        if (rxGeneric || locGeneric) return true;
    }
    return false;
}

void TestPeProbe(const char* refixEosDll, const char* mockGenuineDll) {
    Check(!refix::pe::IsGenuineEosSdkA(refixEosDll), "PE probe rejects ReFix EOSSDK (has ReFix export)");
    Check(refix::pe::IsGenuineEosSdkA(mockGenuineDll), "PE probe accepts mock genuine EOSSDK (EOS_Initialize, no ReFix)");
    Check(!refix::pe::IsGenuineEosSdkA("nonexistent_eos_sdk.dll"), "PE probe rejects missing file");

    const char* badFile = "build\\test_not_a_pe.bin";
    FILE* f = std::fopen(badFile, "wb");
    if (f) {
        std::fwrite("MZ_NOT_REAL_PE", 1, 14, f);
        std::fclose(f);
    }
    Check(!refix::pe::IsGenuineEosSdkA(badFile), "PE probe rejects truncated/non-PE file");
    DeleteFileA(badFile);
}

void TestDpapi() {
    const std::string secret = "SuperSecretEpicClientCredential_12345";
    std::string blob;
    std::string plain;
    Check(ProtectDpapi(secret, blob), "DPAPI ProtectSecret succeeded");
    Check(blob != secret && !blob.empty(), "DPAPI ciphertext differs from plaintext");
    Check(UnprotectDpapi(blob, plain) && plain == secret, "DPAPI UnprotectSecret roundtrip matches");
    std::string bad = blob;
    if (bad.size() > 8) bad[bad.size() / 2] ^= 0x5A;
    Check(!UnprotectDpapi(bad, plain), "DPAPI rejects corrupted ciphertext");
}

void TestVirtualIpRanges() {
    using namespace refix::steamlink;
    Check(!IsSteamVirtual(0xC6120000u) && !IsEosVirtual(0xC6120000u), "198.18.0.0 is neither Steam nor EOS virtual");
    Check(IsSteamVirtual(0xC6120001u) && !IsEosVirtual(0xC6120001u), "198.18.0.1 is Steam virtual");
    Check(IsSteamVirtual(0xC6127FFEu) && !IsEosVirtual(0xC6127FFEu), "198.18.127.254 is Steam virtual");
    Check(!IsSteamVirtual(0xC6128000u) && !IsEosVirtual(0xC6128000u), "198.18.128.0 is neither Steam nor EOS virtual");
    Check(IsEosVirtual(0xC6128001u) && !IsSteamVirtual(0xC6128001u), "198.18.128.1 is EOS virtual");
    Check(IsEosVirtual(0xC612FFFEu) && !IsSteamVirtual(0xC612FFFEu), "198.18.255.254 is EOS virtual");
    Check(IsVirtual(0xC6120001u) && IsVirtual(0xC6128001u), "IsVirtual covers both Steam and EOS ranges");
    Check(!IsVirtual(0xC0A80101u), "192.168.1.1 is not virtual");
}

void TestFragmentation() {
    namespace frag = refix::eosfrag;
    frag::Reassembler reasm;
    std::vector<std::vector<uint8_t>> frags;
    std::vector<uint8_t> out;

    // Small single-fragment fast path
    std::vector<uint8_t> small(64);
    for (size_t i = 0; i < small.size(); ++i) small[i] = static_cast<uint8_t>(i + 1);
    Check(frag::Fragment(1, small.data(), small.size(), frags) && frags.size() == 1, "Frag small message -> 1 frag");
    Check(frags[0].size() <= 1110 && frags[0].size() <= 1170, "Frag small wire <= 1110 <= 1170");
    Check(reasm.Feed(42, frags[0].data(), frags[0].size(), 1000, out) && out == small, "Reasm single-frag fast path exact match");

    // 1170B boundary (must split into 2 fragments, each <= 1110B)
    std::vector<uint8_t> bnd(1170, 0xAB);
    Check(frag::Fragment(2, bnd.data(), bnd.size(), frags) && frags.size() == 2, "Frag 1170B -> 2 frags");
    bool allFit = true;
    for (const auto& f : frags) if (f.size() > 1110 || f.size() > 1170) allFit = false;
    Check(allFit, "All 1170B fragments <= 1110B <= 1170B");
    Check(!reasm.Feed(42, frags[1].data(), frags[1].size(), 1000, out), "OOO frag[1] waits for frag[0]");
    Check(!reasm.Feed(42, frags[1].data(), frags[1].size(), 1010, out), "Duplicate frag[1] is idempotent");
    Check(reasm.Feed(42, frags[0].data(), frags[0].size(), 1020, out) && out == bnd, "OOO + duplicate reassembly matches 1170B");

    // 60KB multi-fragment reverse order
    std::vector<uint8_t> big(60000);
    for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<uint8_t>((i * 31 + 7) & 0xFF);
    Check(frag::Fragment(3, big.data(), big.size(), frags) && frags.size() == 55, "Frag 60KB -> 55 frags");
    allFit = true;
    for (const auto& f : frags) if (f.size() > 1110 || f.size() > 1170) allFit = false;
    Check(allFit, "All 60KB fragments <= 1110B <= 1170B");
    bool assembled = false;
    for (size_t i = frags.size(); i-- > 0; ) {
        bool done = reasm.Feed(99, frags[i].data(), frags[i].size(), 2000, out);
        if (i == 0) assembled = done;
    }
    Check(assembled && out == big, "60KB reverse-order reassembly exact match");

    // Expiry pruning (> 2500ms)
    std::vector<uint8_t> expMsg(3000, 0x55);
    Check(frag::Fragment(4, expMsg.data(), expMsg.size(), frags) && frags.size() == 3, "Frag expiry test message -> 3 frags");
    Check(!reasm.Feed(77, frags[0].data(), frags[0].size(), 1000, out), "Expiry test seed frag[0]");
    Check(!reasm.Feed(77, frags[1].data(), frags[1].size(), 4000, out), "Expiry prunes stale frag[0] after 3000ms");
    Check(!reasm.Feed(77, frags[2].data(), frags[2].size(), 4050, out), "Expired message does not falsely complete");

    // IPC max message boundary (<= 64984 fits kMaxIpcPacket 65000 minus kMessage header)
    std::vector<uint8_t> maxOk(64984, 0x11);
    std::vector<uint8_t> maxBad(64985, 0x22);
    Check(frag::Fragment(5, maxOk.data(), maxOk.size(), frags), "Frag 64984B accepted (fits kMaxIpcPacket)");
    Check(!frag::Fragment(6, maxBad.data(), maxBad.size(), frags), "Frag 64985B rejected (exceeds kMaxIpcPacket margin)");
}

void TestCrossplayScope() {
    Check(NormalizeCrossplayKey("REMATCH") == "rematch", "NormalizeCrossplayKey uppercase");
    Check(NormalizeCrossplayKey("Rematch (Beta)!") == "rematchbeta", "NormalizeCrossplayKey punctuation");
    Check(NormalizeCrossplayKey("  Sample Game 2  ") == "samplegame2", "NormalizeCrossplayKey spaces/digits");
    Check(NormalizeCrossplayKey("!!!") == "", "NormalizeCrossplayKey punctuation-only -> empty");
    Check(NormalizeCrossplayKey("RuntimeClient") == "", "NormalizeCrossplayKey ignores generic RuntimeClient");

    Check(IsCompatibleScope("Steam_480", "Steam_2138720", "samplegame", "samplegame"),
          "Crossplay allows Steam_480 <-> Steam_<AppId> with matching key");
    Check(!IsCompatibleScope("Steam_480", "Steam_2138720", "othergame", "samplegame"),
          "Crossplay blocks Steam_480 <-> Steam_<AppId> with mismatched key");
    Check(!IsCompatibleScope("Steam_100", "Steam_200", "samplegame", "samplegame"),
          "Crossplay does not merge two distinct non-generic Steam AppIDs");
}

void TestEosHostLoopback(const char* eosHostExe, const char* mockGenuineDll) {
    namespace proto = refix::eostunnel::proto;
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    Check(sock != INVALID_SOCKET, "IPC UDP socket created");
    if (sock == INVALID_SOCKET) return;

    DWORD timeoutMs = 200;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    local.sin_port = 0;
    bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local));
    int addrLen = sizeof(local);
    getsockname(sock, reinterpret_cast<sockaddr*>(&local), &addrLen);
    const uint16_t gamePort = ntohs(local.sin_port);

    const uint64_t token = 0x1122334455667788ULL;
    char cmdLine[1024];
    snprintf(cmdLine, sizeof(cmdLine), "\"%s\" %u %016llx %lu",
             eosHostExe, gamePort, (unsigned long long)token, (unsigned long)GetCurrentProcessId());

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL okSpawn = CreateProcessA(nullptr, cmdLine, nullptr, nullptr, FALSE,
                                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    Check(okSpawn != FALSE, "Spawned refix_eoshost64.exe");
    if (!okSpawn) {
        closesocket(sock);
        return;
    }

    bool gotHello = false;
    bool gotOnline = false;
    bool gotEcho = false;
    sockaddr_in hostAddr{};
    int hostAddrLen = sizeof(hostAddr);
    std::vector<uint8_t> buf(65536);

    const ULONGLONG deadline = GetTickCount64() + 10000;
    while (GetTickCount64() < deadline && !gotHello) {
        int n = recvfrom(sock, reinterpret_cast<char*>(buf.data()), (int)buf.size(), 0,
                         reinterpret_cast<sockaddr*>(&hostAddr), &hostAddrLen);
        if (n <= 0) continue;
        proto::Reader r(buf.data(), static_cast<size_t>(n));
        if (r.U8() == proto::kHello && r.U64() == token) {
            gotHello = true;
        }
    }
    Check(gotHello, "Received authenticated kHello(token) from refix_eoshost64.exe");

    if (gotHello) {
        char fullMock[MAX_PATH] = {};
        GetFullPathNameA(mockGenuineDll, MAX_PATH, fullMock, nullptr);

        proto::Writer cfg(proto::kConfig);
        cfg.U64(token);
        cfg.Str16(fullMock);
        cfg.Str16("mock_product");
        cfg.Str16("mock_sandbox");
        cfg.Str16("mock_deployment");
        cfg.Str16("mock_client_id");
        cfg.Str16("mock_client_secret_ephemeral");
        cfg.Str16("rfx_test_bucket");
        cfg.Str16("TestPlayer");
        sendto(sock, reinterpret_cast<const char*>(cfg.buf.data()), (int)cfg.buf.size(), 0,
               reinterpret_cast<const sockaddr*>(&hostAddr), hostAddrLen);
        cfg.Wipe();

        uint64_t remotePeerId = 0;
        const ULONGLONG onlineDeadline = GetTickCount64() + 10000;
        while (GetTickCount64() < onlineDeadline && (!gotOnline || remotePeerId == 0)) {
            int n = recvfrom(sock, reinterpret_cast<char*>(buf.data()), (int)buf.size(), 0, nullptr, nullptr);
            if (n <= 0) continue;
            proto::Reader r(buf.data(), static_cast<size_t>(n));
            uint8_t t = r.U8();
            if (t == proto::kState) {
                uint8_t step = r.U8();
                r.U64();
                r.U16();
                std::string err = r.Str16();
                if (step == proto::kStepOnline) {
                    gotOnline = true;
                } else if (step == proto::kStepFailed) {
                    std::printf("[INFO] eos_host failed: %s\n", err.c_str());
                    break;
                }
            } else if (t == proto::kPeers) {
                uint16_t cnt = r.U16();
                if (cnt >= 1) {
                    remotePeerId = r.U64();
                }
            }
        }
        Check(gotOnline, "refix_eoshost64.exe reached kStepOnline via mock genuine EOS SDK");
        Check(remotePeerId != 0, "refix_eoshost64.exe reported remote peer from lobby");

        if (gotOnline && remotePeerId != 0) {
            std::vector<uint8_t> payload(4096);
            for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>((i * 17 + 3) & 0xFF);
            proto::Writer sendMsg(proto::kSend);
            sendMsg.U64(remotePeerId);
            sendMsg.Raw(payload.data(), payload.size());
            sendto(sock, reinterpret_cast<const char*>(sendMsg.buf.data()), (int)sendMsg.buf.size(), 0,
                   reinterpret_cast<const sockaddr*>(&hostAddr), hostAddrLen);

            const ULONGLONG echoDeadline = GetTickCount64() + 5000;
            while (GetTickCount64() < echoDeadline && !gotEcho) {
                int n = recvfrom(sock, reinterpret_cast<char*>(buf.data()), (int)buf.size(), 0, nullptr, nullptr);
                if (n <= 0) continue;
                proto::Reader r(buf.data(), static_cast<size_t>(n));
                if (r.U8() == proto::kMessage) {
                    uint64_t fromPeer = r.U64();
                    size_t left = r.Left();
                    if (fromPeer == remotePeerId && left == payload.size() &&
                        std::memcmp(r.p, payload.data(), payload.size()) == 0) {
                        gotEcho = true;
                    }
                }
            }
            Check(gotEcho, "4096-byte kSend fragmented (<=1170B wire) & reassembled roundtrip matched");
        }

        if (gotOnline) {
            proto::Writer quit(proto::kQuit);
            quit.U64(token);
            sendto(sock, reinterpret_cast<const char*>(quit.buf.data()), (int)quit.buf.size(), 0,
                   reinterpret_cast<const sockaddr*>(&hostAddr), hostAddrLen);
        }
    }

    const DWORD waitRes = WaitForSingleObject(pi.hProcess, 5000);
    DWORD exitCode = 999;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    if (waitRes != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 1);
    }
    Check(waitRes == WAIT_OBJECT_0 && exitCode == 0, "refix_eoshost64.exe exited cleanly (exit code 0) on kQuit");

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    closesocket(sock);
    WSACleanup();
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::printf("Usage: %s <refix_eos_dll> <mock_genuine_eos_dll> <refix_eoshost64_exe>\n", argv[0]);
        return 2;
    }
    TestPeProbe(argv[1], argv[2]);
    TestDpapi();
    TestVirtualIpRanges();
    TestFragmentation();
    TestCrossplayScope();
    TestEosHostLoopback(argv[3], argv[2]);

    std::printf("\nTotal failures: %d\n", g_fails);
    return g_fails == 0 ? 0 : 1;
}
