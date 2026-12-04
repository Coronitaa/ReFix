#pragma once
#include <cstdint>
#include <string>

namespace refix::playfab {

// Initializes PlayFab REST/HTTP + PlayFabMultiplayerWin.dll + PartyWin.dll hooks if applicable.
// No-op when OfficialPlayFab / OfficialServers is active or when no PlayFab binaries are present.
void Initialize();
void Shutdown();
bool IsActive();

// Shared REST /Lobby/* handlers backed by the same in-memory + LanCore lobby registry.
std::string HandleRestFindLobbies(const std::string& reqBody);
std::string HandleRestGetLobby(const std::string& reqBody);

} // namespace refix::playfab
