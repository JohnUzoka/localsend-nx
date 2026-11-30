#pragma once

#include <cstdint>
#include <functional>
#include <string>

// This app's own updates, from its GitHub releases.
namespace ls::update
{

constexpr const char* REPOSITORY = "JohnUzoka/localsend-nx";

struct Release
{
    std::string tag;   // "v0.3.0"
    std::string notes; // its description (Markdown)
    std::string url;   // the .nro to download
    std::string sha256;
    uint64_t size = 0;
};

// The newest release with a .nro (localsend.nro, or the release's only one). Blocking; false with `error` when there
// is none or GitHub can't be asked.
bool latest(Release& release, std::string& error);

// < 0, 0, > 0 as `a` is older than, the same as, or newer than `b`: "v1.2.10" > "1.2.9" > "1.2.9-beta.1".
int compareVersions(const std::string& a, const std::string& b);

// Downloads the release's .nro to `path`, checking size and SHA-256; `progress` returns false to stop. Blocking.
bool download(const Release& release, const std::string& path, const std::function<bool(uint64_t, uint64_t)>& progress,
    std::string& error);

} // namespace ls::update
