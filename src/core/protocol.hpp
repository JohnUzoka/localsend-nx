#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <json.hpp>

#include "core/net.hpp"

namespace ls
{

// Protocol version spoken (major.minor), as the official app's Rust core.
constexpr const char* PROTOCOL_VERSION = "2.2";
constexpr uint16_t DEFAULT_PORT        = 53317;
constexpr const char* MULTICAST_GROUP  = "224.0.0.167";

struct Settings
{
    std::string alias;
    uint16_t port = DEFAULT_PORT;
    // Encryption: HTTPS with this device's certificate, as the official app does by default.
    bool https = true;
    std::string saveDir;
    bool autoAccept = false;
    // Senders must give it when set.
    std::string pin;
    // Where the Send tab's Media card opens: the console's screenshots and videos by default.
    std::string albumDir;
    // Ask GitHub for a newer release at start.
    bool checkUpdates = true;
    // "system" (the console's theme), "dark" or "light".
    std::string theme = "system";
};

// Settings are read from network threads, so they are handed out as copies.
Settings settings();
void updateSettings(const Settings& changed);
void loadSettings();
// Where settings and the TLS identity are kept.
std::string dataDir();

struct Device
{
    std::string alias;
    std::string version;
    std::string deviceModel;
    std::string deviceType; // mobile | desktop | web | headless | server
    std::string fingerprint;
    std::string ip;
    uint16_t port = DEFAULT_PORT;
    bool https    = true;
    bool download = false;
};

// What the protocol sends about a device: a register body or announcement (`withAddress`: port and protocol too),
// or an info answer.
nlohmann::json deviceJson(const Device& device, bool withAddress);
// Fields missing from `json` keep their defaults; false when it isn't a device at all.
bool parseDevice(const nlohmann::json& json, Device& device);

struct FileMeta
{
    std::string id;
    std::string fileName;
    uint64_t size = 0;
    std::string fileType;
    std::string sha256;  // "" when not given
    std::string preview; // a text message's text
};

nlohmann::json fileJson(const FileMeta& file);
bool parseFile(const nlohmann::json& json, FileMeta& file);

// This device as peers see it. In HTTPS mode its fingerprint is the certificate's; in HTTP mode a random string made
// at start, as the protocol asks.
Device self(const Identity& identity);

} // namespace ls
