#pragma once
#include <string>
#include <utility>
#include <vector>

namespace pa::services {

struct ClientConfig {
    std::string gatewayRegion;
    std::vector<std::pair<std::string, std::string>> urls;
};

void Initialize();
ClientConfig LocalClientConfig(const std::string& requestedRegion = "");

} // namespace pa::services
