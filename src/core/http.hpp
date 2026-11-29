#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>

#include "core/net.hpp"

// Just enough HTTP/1.1 for LocalSend: one request per connection ("Connection: close" both ways), bodies with
// Content-Length or chunked (the official app streams uploads chunked).
namespace ls::http
{

// Buffered reading from a connection: the bytes past a message's head stay here for its body.
class Reader
{
  public:
    explicit Reader(Conn& conn)
        : conn_(conn)
    {
    }
    long read(char* out, size_t length);
    // A line without its CRLF; false at the end, on an error or past `limit` bytes.
    bool readLine(std::string& line, size_t limit = 8192);

  private:
    bool fill();
    Conn& conn_;
    std::string buffer_;
    size_t position_ = 0;
};

struct Message
{
    // Requests
    std::string method;
    std::string path;
    std::map<std::string, std::string> query;
    // Responses
    int status = 0;
    // Names in lower case.
    std::map<std::string, std::string> headers;
};

bool readHead(Reader& reader, bool request, Message& message);

class Body
{
  public:
    Body(Reader& reader, const Message& message);
    // >0 bytes; 0 at the end; <0 on an error.
    long read(char* out, size_t length);
    // The whole body, failing past `limit` bytes.
    bool readAll(std::string& out, size_t limit);
    // -1 when chunked.
    int64_t contentLength() const { return chunked_ ? -1 : int64_t(remaining_); }

  private:
    Reader& reader_;
    bool chunked_       = false;
    bool done_          = false;
    uint64_t remaining_ = 0; // of the body, or of the current chunk
};

bool writeResponse(Conn& conn, int status, const std::string& contentType = "", const std::string& body = "");

struct Target
{
    std::string ip;
    uint16_t port = 53317;
    bool https    = true;
    // The certificate fingerprint the server must have; "" accepts any (discovery).
    std::string pin;
};

struct Response
{
    int status = 0; // 0: no answer, see error
    std::string body;
    std::string error;
    // The server's certificate fingerprint over HTTPS.
    std::string peerFingerprint;
};

// A request with a small body held in memory.
Response request(Identity& identity, const Target& target, const std::string& method, const std::string& pathAndQuery,
    const std::string& body, int timeoutMs, CancelToken* cancel = nullptr);

// A request whose body is `size` bytes read from `source` (returning <0 on an error), reporting each piece sent to
// `progress`.
Response upload(Identity& identity, const Target& target, const std::string& pathAndQuery, uint64_t size,
    const std::function<long(char*, size_t)>& source, const std::function<void(uint64_t)>& progress, CancelToken* cancel);

} // namespace ls::http
