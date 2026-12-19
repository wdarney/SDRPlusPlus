#pragma once
#include <string>

class ConfigManager;

namespace morfeus {
    void draw(const std::string& radio, ConfigManager& config);
    void release(const std::string& radio);
    void shutdown();
}
