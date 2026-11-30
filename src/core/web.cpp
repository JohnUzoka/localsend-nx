#include "core/web.hpp"

#include <cstdlib>
#include <vector>

#include "core/http.hpp"
#include "core/net.hpp"
#include "core/util.hpp"

#ifndef LOCALSEND_SWITCH_VERSION
#define LOCALSEND_SWITCH_VERSION "dev"
#endif

namespace ls::web
{

namespace
{
    constexpr int REDIRECTS   = 5;
    constexpr size_t MOST_KEPT = 4 * 1024 * 1024;

    struct Url
    {
        std::string host, path;
        uint16_t port = 443;
    };

    bool parse(const std::string& url, Url& out)
    {
        const std::string scheme = "https://";
        if (url.compare(0, scheme.size(), scheme) != 0)
            return false;
        const size_t slash     = url.find('/', scheme.size());
        std::string authority  = url.substr(scheme.size(), slash == std::string::npos ? std::string::npos : slash - scheme.size());
        out.path               = slash == std::string::npos ? "/" : url.substr(slash);
        const size_t colon     = authority.find(':');
        if (colon != std::string::npos)
        {
            out.port  = uint16_t(std::atoi(authority.c_str() + colon + 1));
            authority = authority.substr(0, colon);
        }
        out.host = authority;
        return !out.host.empty();
    }
} // namespace

Result get(const std::string& url, const std::function<bool(const char*, size_t, uint64_t)>& sink)
{
    Result result;
    std::string current = url;
    for (int hop = 0; hop <= REDIRECTS; hop++)
    {
        Url target;
        if (!parse(current, target))
        {
            result.error = "not an https address: " + current;
            return result;
        }
        auto conn = connectHost(target.host, target.port, 10000, result.error);
        if (!conn)
            return result;
        conn->setTimeout(30000);
        const std::string request = "GET " + target.path + " HTTP/1.1\r\nHost: " + target.host +
            "\r\nUser-Agent: localsend-nx/" LOCALSEND_SWITCH_VERSION "\r\nAccept: */*\r\nConnection: close\r\n\r\n";
        if (!conn->writeAll(request))
        {
            result.error = "the connection broke";
            return result;
        }
        http::Reader reader(*conn);
        http::Message message;
        if (!http::readHead(reader, false, message))
        {
            result.error = "no answer from " + target.host;
            return result;
        }
        const auto location = message.headers.find("location");
        if (message.status >= 300 && message.status < 400 && location != message.headers.end())
        {
            current = location->second.compare(0, 1, "/") == 0 ? "https://" + target.host + location->second : location->second;
            continue;
        }
        result.status = message.status;
        http::Body body(reader, message);
        if (sink && message.status == 200)
        {
            const uint64_t total = body.contentLength() > 0 ? uint64_t(body.contentLength()) : 0;
            std::vector<char> buffer(256 * 1024);
            for (;;)
            {
                const long received = body.read(buffer.data(), buffer.size());
                if (received == 0)
                    return result;
                if (received < 0)
                {
                    result.error = "the download broke off";
                    return result;
                }
                if (!sink(buffer.data(), size_t(received), total))
                {
                    result.error = "cancelled";
                    return result;
                }
            }
        }
        if (!body.readAll(result.body, MOST_KEPT))
            result.error = "the answer was cut off";
        return result;
    }
    result.error = "too many redirects";
    return result;
}

} // namespace ls::web
