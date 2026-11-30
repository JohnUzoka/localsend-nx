#include "core/protocol.hpp"

#include <cstdlib>

#include "core/util.hpp"

namespace ls
{

namespace
{
    std::mutex settingsLock;
    Settings current;

    std::string text(const nlohmann::json& json, const char* key)
    {
        const auto found = json.find(key);
        return found != json.end() && found->is_string() ? found->get<std::string>() : "";
    }

    std::string defaultSaveDir()
    {
#ifdef __SWITCH__
        return "sdmc:/LocalSend";
#else
        return dataDir() + "/received";
#endif
    }

    std::string defaultAlbumDir()
    {
#ifdef __SWITCH__
        return "sdmc:/Nintendo/Album";
#else
        const char* home = std::getenv("HOME");
        return home ? home : "/";
#endif
    }

    nlohmann::json settingsJson(const Settings& s)
    {
        return { { "alias", s.alias }, { "port", s.port }, { "https", s.https }, { "saveDir", s.saveDir },
            { "albumDir", s.albumDir }, { "autoAccept", s.autoAccept }, { "pin", s.pin },
            { "checkUpdates", s.checkUpdates }, { "theme", s.theme } };
    }
} // namespace

std::string dataDir()
{
#ifdef __SWITCH__
    return "sdmc:/config/localsend";
#else
    if (const char* dir = std::getenv("LOCALSEND_SWITCH_DATA"))
        return dir;
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.config/localsend-switch";
#endif
}

Settings settings()
{
    std::lock_guard<std::mutex> guard(settingsLock);
    return current;
}

void updateSettings(const Settings& changed)
{
    std::lock_guard<std::mutex> guard(settingsLock);
    current = changed;
    makeDirs(dataDir());
    if (!writeFile(dataDir() + "/settings.json", settingsJson(current).dump(2)))
        log("settings: could not save");
}

void loadSettings()
{
    Settings loaded;
    std::string content;
    if (readFile(dataDir() + "/settings.json", content))
    {
        const auto json = nlohmann::json::parse(content, nullptr, false);
        if (json.is_object())
        {
            try
            {
                loaded.alias        = text(json, "alias");
                loaded.port         = json.value("port", DEFAULT_PORT);
                loaded.https        = json.value("https", true);
                loaded.saveDir      = text(json, "saveDir");
                loaded.autoAccept   = json.value("autoAccept", false);
                loaded.pin          = text(json, "pin");
                loaded.albumDir     = text(json, "albumDir");
                loaded.checkUpdates = json.value("checkUpdates", true);
                if (!text(json, "theme").empty())
                    loaded.theme = text(json, "theme");
            }
            catch (const nlohmann::json::exception& error)
            {
                log("settings: %s", error.what());
            }
        }
    }
    const bool fresh = loaded.alias.empty() || loaded.saveDir.empty() || loaded.port == 0;
    if (loaded.alias.empty())
        loaded.alias = randomAlias();
    if (loaded.saveDir.empty())
        loaded.saveDir = defaultSaveDir();
    if (loaded.port == 0)
        loaded.port = DEFAULT_PORT;
    if (loaded.albumDir.empty())
        loaded.albumDir = defaultAlbumDir();
    if (fresh)
        updateSettings(loaded);
    else
    {
        std::lock_guard<std::mutex> guard(settingsLock);
        current = loaded;
    }
}

nlohmann::json deviceJson(const Device& device, bool withAddress)
{
    nlohmann::json json = {
        { "alias", device.alias },
        { "version", device.version },
        { "deviceModel", device.deviceModel },
        { "deviceType", device.deviceType },
        { "fingerprint", device.fingerprint },
        { "download", device.download },
    };
    if (withAddress)
    {
        json["port"]     = device.port;
        json["protocol"] = device.https ? "https" : "http";
    }
    return json;
}

bool parseDevice(const nlohmann::json& json, Device& device)
{
    if (!json.is_object() || text(json, "alias").empty())
        return false;
    device.alias       = text(json, "alias");
    device.version     = text(json, "version");
    device.deviceModel = text(json, "deviceModel");
    device.deviceType  = toLower(text(json, "deviceType"));
    if (device.deviceType.empty())
        device.deviceType = "desktop";
    if (!text(json, "fingerprint").empty())
        device.fingerprint = text(json, "fingerprint");
    const auto port = json.find("port");
    if (port != json.end() && port->is_number_unsigned())
        device.port = port->get<uint16_t>();
    if (!text(json, "protocol").empty())
        device.https = text(json, "protocol") == "https";
    const auto download = json.find("download");
    device.download     = download != json.end() && download->is_boolean() && download->get<bool>();
    return true;
}

nlohmann::json fileJson(const FileMeta& file)
{
    nlohmann::json json = {
        { "id", file.id },
        { "fileName", file.fileName },
        { "size", file.size },
        { "fileType", file.fileType },
    };
    json["sha256"]  = file.sha256.empty() ? nlohmann::json(nullptr) : nlohmann::json(file.sha256);
    json["preview"] = file.preview.empty() ? nlohmann::json(nullptr) : nlohmann::json(file.preview);
    return json;
}

bool parseFile(const nlohmann::json& json, FileMeta& file)
{
    if (!json.is_object())
        return false;
    file.id       = text(json, "id");
    file.fileName = text(json, "fileName");
    file.fileType = text(json, "fileType");
    file.sha256   = text(json, "sha256");
    file.preview  = text(json, "preview");
    const auto size = json.find("size");
    if (size == json.end() || !size->is_number_unsigned() || file.id.empty() || file.fileName.empty())
        return false;
    file.size = size->get<uint64_t>();
    return true;
}

Device self(const Identity& identity)
{
    static const std::string httpToken = randomHex(32);
    const Settings s = settings();
    Device device;
    device.alias       = s.alias;
    device.version     = PROTOCOL_VERSION;
    device.deviceModel = "Nintendo Switch";
    device.deviceType  = "mobile";
    device.fingerprint = s.https ? identity.fingerprint() : httpToken;
    device.port        = s.port;
    device.https       = s.https;
    return device;
}

} // namespace ls
