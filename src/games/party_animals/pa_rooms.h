#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pa::rooms {

void Initialize();
bool Handle(const std::string& operation, const std::string& query, std::string& dataJson);
bool GetOwnRoomConfig(std::string& outMode, std::string& outMapList, std::string& outRoomName);
void RecordKnownFriendSteamIds(const std::vector<std::string>& steamIds);
void SetOwnGameState(const std::string& state, const std::string& matchType,
                     const std::string& gameModeType, int curMapId, int startTime);
std::string GetFriendRoomInfoJson(const std::string& friendAccountId);
std::string GetFriendGameStatesJson();
std::string GetFriendAccountStateString(uint64_t steamId);

} // namespace pa::rooms
