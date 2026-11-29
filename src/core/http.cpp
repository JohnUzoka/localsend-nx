#include "core/http.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/util.hpp"

namespace ls::http
{

namespace
{
    constexpr size_t READ_SIZE = 64 * 1024;

    const char* reason(int status)
    {
        switch (status)
        {
            case 200: return "OK";
            case 204: return "No Content";
            case 400: return "Bad Request";
            case 401: return "Unauthorized";
            case 403: return "Forbidden";
            case 404: return "Not Found";
            case 409: return "Conflict";
            case 422: return "Unprocessable Entity";
            case 429: return "Too Many Requests";
            case 500: return "Internal Server Error";
            default: return "Unknown";
        }
    }

    std::string trim(const std::string& text)
    {
        size_t start = 0, end = text.size();
        while (start < end && (text[start] == ' ' || text[start] == '\t'))
            start++;
        while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t'))
            end--;
        return text.substr(start, end - start);
    }

    std::string requestHead(const Target& target, const std::string& method, const std::string& pathAndQuery,
        const std::string& contentType, uint64_t length)
    {
        std::string head = method + " " + pathAndQuery + " HTTP/1.1\r\n";
        head += "Host: " + target.ip + ":" + std::to_string(target.port) + "\r\n";
        head += "User-Agent: LocalSend-Switch\r\n";
        head += "Connection: close\r\n";
        if (!contentType.empty())
            head += "Content-Type: " + contentType + "\r\n";
        head += "Content-Length: " + std::to_string(length) + "\r\n\r\n";
        return head;
    }

    void readResponse(Conn& conn, Response& response)
    {
        Reader reader(conn);
        Message message;
        if (!readHead(reader, false, message))
        {
            response.error = "no answer";
            return;
        }
        Body body(reader, message);
        if (!body.readAll(response.body, 1024 * 1024))
        {
            response.error = "the answer was cut off";
            return;
        }
        response.status = message.status;
    }

    std::unique_ptr<Conn> open(Identity& identity, const Target& target, int timeoutMs, CancelToken* cancel, Response& response)
    {
        if (cancel && cancel->cancelled())
        {
            response.error = "cancelled";
            return nullptr;
        }
        auto conn = connectTo(identity, target.ip, target.port, target.https, target.pin, std::min(timeoutMs, 5000), response.error);
        if (conn)
            conn->setTimeout(timeoutMs);
        if (conn)
            response.peerFingerprint = conn->peerFingerprint();
        if (conn && cancel)
            cancel->attach(conn.get());
        return conn;
    }

    void close(CancelToken* cancel, Response& response)
    {
        if (!cancel)
            return;
        cancel->attach(nullptr);
        if (cancel->cancelled())
        {
            response.status = 0;
            response.error  = "cancelled";
        }
    }
} // namespace

bool Reader::fill()
{
    if (position_ >= buffer_.size())
    {
        buffer_.clear();
        position_ = 0;
    }
    const size_t old = buffer_.size();
    buffer_.resize(old + READ_SIZE);
    const long received = conn_.read(&buffer_[old], READ_SIZE);
    buffer_.resize(old + (received > 0 ? size_t(received) : 0));
    return received > 0;
}

long Reader::read(char* out, size_t length)
{
    if (position_ < buffer_.size())
    {
        const size_t part = std::min(length, buffer_.size() - position_);
        std::memcpy(out, buffer_.data() + position_, part);
        position_ += part;
        return long(part);
    }
    // Nothing buffered: straight from the connection.
    return conn_.read(out, length);
}

bool Reader::readLine(std::string& line, size_t limit)
{
    for (;;)
    {
        const size_t end = buffer_.find("\r\n", position_);
        if (end != std::string::npos)
        {
            line = buffer_.substr(position_, end - position_);
            position_ = end + 2;
            return true;
        }
        if (buffer_.size() - position_ > limit || !fill())
            return false;
    }
}

bool readHead(Reader& reader, bool request, Message& message)
{
    std::string line;
    if (!reader.readLine(line))
        return false;
    if (request)
    {
        const size_t first = line.find(' ');
        const size_t last  = line.rfind(' ');
        if (first == std::string::npos || last == first)
            return false;
        message.method           = line.substr(0, first);
        const std::string target = line.substr(first + 1, last - first - 1);
        const size_t question    = target.find('?');
        message.path             = urlDecode(target.substr(0, question));
        if (question != std::string::npos)
            message.query = parseQuery(target.substr(question + 1));
    }
    else
    {
        // "HTTP/1.1 200 OK"
        const size_t space = line.find(' ');
        if (line.compare(0, 5, "HTTP/") != 0 || space == std::string::npos)
            return false;
        message.status = std::atoi(line.c_str() + space + 1);
        if (message.status < 100)
            return false;
    }
    for (int count = 0; count < 100; count++)
    {
        if (!reader.readLine(line))
            return false;
        if (line.empty())
            return true;
        const size_t colon = line.find(':');
        if (colon != std::string::npos)
            message.headers[toLower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }
    return false;
}

Body::Body(Reader& reader, const Message& message)
    : reader_(reader)
{
    const auto encoding = message.headers.find("transfer-encoding");
    const auto length   = message.headers.find("content-length");
    if (encoding != message.headers.end() && toLower(encoding->second).find("chunked") != std::string::npos)
        chunked_ = true;
    else if (length != message.headers.end())
        remaining_ = std::strtoull(length->second.c_str(), nullptr, 10);
    else if (message.status != 0 && message.status != 204)
        remaining_ = UINT64_MAX; // a response without a length runs to the end of the connection
    done_ = !chunked_ && remaining_ == 0;
}

long Body::read(char* out, size_t length)
{
    if (done_)
        return 0;
    if (chunked_ && remaining_ == 0)
    {
        std::string line;
        if (!reader_.readLine(line))
            return -1;
        remaining_ = std::strtoull(line.c_str(), nullptr, 16);
        if (remaining_ == 0)
        {
            // Trailers, then the empty line.
            while (reader_.readLine(line) && !line.empty())
                ;
            done_ = true;
            return 0;
        }
    }
    const size_t part   = size_t(std::min<uint64_t>(length, remaining_));
    const long received = reader_.read(out, part);
    if (received <= 0)
    {
        if (received == 0 && remaining_ == UINT64_MAX)
        {
            done_ = true;
            return 0;
        }
        return -1;
    }
    if (remaining_ != UINT64_MAX)
        remaining_ -= uint64_t(received);
    if (remaining_ == 0)
    {
        if (chunked_)
        {
            std::string crlf;
            if (!reader_.readLine(crlf))
                return -1;
        }
        else
            done_ = true;
    }
    return received;
}

bool Body::readAll(std::string& out, size_t limit)
{
    out.clear();
    char buffer[16 * 1024];
    for (;;)
    {
        const long received = read(buffer, sizeof(buffer));
        if (received == 0)
            return true;
        if (received < 0 || out.size() + size_t(received) > limit)
            return false;
        out.append(buffer, size_t(received));
    }
}

bool writeResponse(Conn& conn, int status, const std::string& contentType, const std::string& body)
{
    std::string head = "HTTP/1.1 " + std::to_string(status) + " " + reason(status) + "\r\n";
    head += "Connection: close\r\n";
    if (!contentType.empty())
        head += "Content-Type: " + contentType + "\r\n";
    head += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    return conn.writeAll(head + body);
}

Response request(Identity& identity, const Target& target, const std::string& method, const std::string& pathAndQuery,
    const std::string& body, int timeoutMs, CancelToken* cancel)
{
    Response response;
    auto conn = open(identity, target, timeoutMs, cancel, response);
    if (!conn)
        return response;
    const std::string message = requestHead(target, method, pathAndQuery, body.empty() ? "" : "application/json", body.size()) + body;
    if (conn->writeAll(message))
        readResponse(*conn, response);
    else
        response.error = "the connection broke";
    close(cancel, response);
    return response;
}

Response upload(Identity& identity, const Target& target, const std::string& pathAndQuery, uint64_t size,
    const std::function<long(char*, size_t)>& source, const std::function<void(uint64_t)>& progress, CancelToken* cancel)
{
    Response response;
    auto conn = open(identity, target, 5000, cancel, response);
    if (!conn)
        return response;
    conn->setTimeout(30000);
    bool sent = conn->writeAll(requestHead(target, "POST", pathAndQuery, "application/octet-stream", size));
    std::vector<char> buffer(256 * 1024);
    uint64_t left = size;
    while (sent && left > 0)
    {
        const long read = source(buffer.data(), size_t(std::min<uint64_t>(buffer.size(), left)));
        if (read <= 0)
        {
            response.error = "could not read the file";
            close(cancel, response);
            return response;
        }
        sent = conn->writeAll(buffer.data(), size_t(read));
        left -= uint64_t(read);
        if (sent)
            progress(uint64_t(read));
    }
    // A receiver that refuses the data may answer before reading it all, so its answer is read even when sending
    // broke off.
    readResponse(*conn, response);
    if (response.status == 0 && !sent)
        response.error = "the connection broke";
    close(cancel, response);
    return response;
}

} // namespace ls::http
