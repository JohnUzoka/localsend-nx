#include "core/update.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include <json.hpp>
#include <mbedtls/sha256.h>

#include "core/util.hpp"
#include "core/web.hpp"

namespace ls::update
{

namespace
{
    // "v1.2.3-beta.1" -> numbers {1, 2, 3} and suffix "beta.1".
    void split(std::string version, std::vector<long>& numbers, std::string& suffix)
    {
        if (!version.empty() && (version[0] == 'v' || version[0] == 'V'))
            version.erase(0, 1);
        const size_t dash = version.find('-');
        suffix            = dash == std::string::npos ? "" : version.substr(dash + 1);
        version           = version.substr(0, dash);
        size_t start      = 0;
        while (start <= version.size())
        {
            size_t dot = version.find('.', start);
            if (dot == std::string::npos)
                dot = version.size();
            numbers.push_back(std::atol(version.substr(start, dot - start).c_str()));
            start = dot + 1;
        }
    }
} // namespace

int compareVersions(const std::string& a, const std::string& b)
{
    std::vector<long> na, nb;
    std::string sa, sb;
    split(a, na, sa);
    split(b, nb, sb);
    for (size_t i = 0; i < std::max(na.size(), nb.size()); i++)
    {
        const long x = i < na.size() ? na[i] : 0, y = i < nb.size() ? nb[i] : 0;
        if (x != y)
            return x < y ? -1 : 1;
    }
    // A pre-release comes before its release.
    if (sa.empty() != sb.empty())
        return sa.empty() ? 1 : -1;
    return sa.compare(sb) < 0 ? -1 : sa == sb ? 0 : 1;
}

bool latest(Release& release, std::string& error)
{
    const auto response = web::get(std::string("https://api.github.com/repos/") + REPOSITORY + "/releases/latest");
    if (response.status == 404)
    {
        error = "No releases yet.";
        return false;
    }
    if (response.status != 200)
    {
        error = response.status ? "GitHub answered " + std::to_string(response.status) + "." : "Couldn't reach GitHub: " + response.error + ".";
        return false;
    }
    const auto json = nlohmann::json::parse(response.body, nullptr, false);
    if (!json.is_object() || !json.contains("tag_name") || !json["tag_name"].is_string() || !json.contains("assets") ||
        !json["assets"].is_array())
    {
        error = "GitHub sent an answer this version doesn't understand.";
        return false;
    }
    release     = Release();
    release.tag = json["tag_name"].get<std::string>();
    if (json.contains("body") && json["body"].is_string())
        release.notes = json["body"].get<std::string>();
    const nlohmann::json* chosen = nullptr;
    size_t nros                  = 0;
    for (const auto& asset : json["assets"])
    {
        if (!asset.is_object() || !asset.contains("name") || !asset["name"].is_string())
            continue;
        const std::string name = toLower(asset["name"].get<std::string>());
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".nro") != 0)
            continue;
        nros++;
        if (!chosen || name == "localsend.nro")
            chosen = &asset;
    }
    if (!chosen || (nros > 1 && toLower((*chosen)["name"].get<std::string>()) != "localsend.nro"))
    {
        error = release.tag + " has no localsend.nro.";
        return false;
    }
    if (chosen->contains("browser_download_url") && (*chosen)["browser_download_url"].is_string())
        release.url = (*chosen)["browser_download_url"].get<std::string>();
    if (chosen->contains("size") && (*chosen)["size"].is_number_unsigned())
        release.size = (*chosen)["size"].get<uint64_t>();
    // GitHub lists each asset's "digest" as "sha256:<hex>".
    if (chosen->contains("digest") && (*chosen)["digest"].is_string())
    {
        const std::string digest = (*chosen)["digest"].get<std::string>();
        if (digest.compare(0, 7, "sha256:") == 0)
            release.sha256 = toLower(digest.substr(7));
    }
    if (release.url.empty())
    {
        error = release.tag + " has no download address.";
        return false;
    }
    return true;
}

bool download(const Release& release, const std::string& path, const std::function<bool(uint64_t, uint64_t)>& progress,
    std::string& error)
{
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
    {
        error = "Couldn't write " + path + ".";
        return false;
    }
    mbedtls_sha256_context hash;
    mbedtls_sha256_init(&hash);
    mbedtls_sha256_starts_ret(&hash, 0);
    uint64_t done = 0;
    bool written  = true;
    const auto response = web::get(release.url, [&](const char* data, size_t length, uint64_t total) {
        if (std::fwrite(data, 1, length, file) != length)
        {
            written = false;
            return false;
        }
        mbedtls_sha256_update_ret(&hash, reinterpret_cast<const unsigned char*>(data), length);
        done += length;
        return progress(done, total ? total : release.size);
    });
    unsigned char digest[32];
    mbedtls_sha256_finish_ret(&hash, digest);
    mbedtls_sha256_free(&hash);
    written = std::fclose(file) == 0 && written;

    if (!written)
        error = "Couldn't write " + path + ".";
    else if (response.status != 200 || !response.error.empty())
        error = response.error == "cancelled" ? "Cancelled." :
                response.status ? "The download failed (" + std::to_string(response.status) + ")." :
                                  "The download failed: " + response.error + ".";
    else if (release.size && done != release.size)
        error = "The download is incomplete.";
    else if (!release.sha256.empty() && toLower(hex(digest, sizeof(digest))) != release.sha256)
        error = "The download is damaged (checksum mismatch).";
    if (!error.empty())
    {
        std::remove(path.c_str());
        return false;
    }
    return true;
}

} // namespace ls::update
