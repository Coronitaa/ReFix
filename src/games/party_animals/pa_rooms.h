#pragma once
#include <string>

namespace pa::rooms {

void Initialize();
bool Handle(const std::string& operation, const std::string& query, std::string& dataJson);
bool GetOwnRoomConfig(std::string& outMode, std::string& outMapList, std::string& outRoomName);

} // namespace pa::rooms
