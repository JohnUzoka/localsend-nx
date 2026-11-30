#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

// HTTPS GETs to web servers (GitHub), with certificates checked: see setWebCertificates.
namespace ls::web
{

struct Result
{
    int status = 0; // 0: no answer, see error
    std::string body;
    std::string error;
};

// GET `url` (https only), following redirects. With a `sink`, a 200 body goes to it piece by piece (with the total
// size, 0 when unknown; return false to stop); otherwise it is kept in `body` (at most 4 MiB).
Result get(const std::string& url, const std::function<bool(const char*, size_t, uint64_t)>& sink = nullptr);

} // namespace ls::web
