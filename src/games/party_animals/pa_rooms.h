#pragma once
#include <string>

namespace pa::rooms {

void Initialize();
bool Handle(const std::string& operation, const std::string& query, std::string& dataJson);

} // namespace pa::rooms
