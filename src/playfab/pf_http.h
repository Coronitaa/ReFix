#pragma once
#include <cstdint>
#include <string>

struct sockaddr;
struct sockaddr_storage;

namespace refix::playfab::http {

// Early-safe CRYPTO/ROOT CA setup (no Winsock/threads/SteamHost required).
void InstallCryptoHooks();
bool Install(uint64_t steamId, const std::string& personaName);
void Shutdown();
bool IsActive();
bool IsHttpsReady();

// Translates a Winsock connect destination targeting virtual PlayFab IP (127.81.0.1:443)
// to the in-process loopback HTTPS responder (127.0.0.1:<port>).
bool TranslateConnectEndpoint(const sockaddr* inAddr, sockaddr_storage& outAddr, int& outLen);
bool IsPlayFabVirtualAddr(const sockaddr* addr);
bool IsPlayFabHost(const char* host);
const char* VirtualIpString();
const wchar_t* VirtualIpWideString();
void* PlayFabHostEnt();

// Canonical PlayFab Title Player Entity ID derived from a SteamID64 (16-char uppercase hex, <= 20 chars).
std::string EntityIdFromSteamId(uint64_t steamId);
uint64_t SteamIdFromEntityId(const char* entityId);

} // namespace refix::playfab::http
