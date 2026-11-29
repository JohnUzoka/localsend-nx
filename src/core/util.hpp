#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace ls
{

// Where log lines go; the UI routes them into borealis' logger.
extern std::function<void(const std::string&)> logSink;
void log(const char* format, ...) __attribute__((format(printf, 1, 2)));

// Random bytes from mbedtls' CTR-DRBG (thread-safe).
void randomBytes(unsigned char* out, size_t length);
// mbedtls f_rng signature over randomBytes, for keys and TLS contexts.
int rng(void* unused, unsigned char* out, size_t length);

std::string hex(const unsigned char* data, size_t length); // uppercase
std::string randomHex(size_t bytes);
std::string uuid4();

std::string toLower(std::string text);
std::string urlEncode(const std::string& text);
std::string urlDecode(const std::string& text);
std::map<std::string, std::string> parseQuery(const std::string& query);

// MIME type by extension, "application/octet-stream" when unknown.
std::string mimeType(const std::string& fileName);
// "12.3 MB"
std::string formatBytes(uint64_t bytes);
// The last component of a path ("a/b/c.txt" -> "c.txt").
std::string baseName(const std::string& path);

// A name for this device until the user picks one: "Swift Banana".
std::string randomAlias();

// Files. Paths use '/'; on a Switch they start with "sdmc:/".
bool makeDirs(const std::string& path);
bool readFile(const std::string& path, std::string& content);
bool writeFile(const std::string& path, const std::string& content);
bool isDirectory(const std::string& path);
// `path` itself when nothing is there yet, else "name (1).ext", "name (2).ext", ...
std::string uniquePath(const std::string& path);

} // namespace ls
