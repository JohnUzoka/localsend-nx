#include "core/util.hpp"

#include <sys/stat.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>

namespace ls
{

std::function<void(const std::string&)> logSink;

void log(const char* format, ...)
{
    char line[1024];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (logSink)
        logSink(line);
    else
        std::fprintf(stderr, "%s\n", line);
}

namespace
{
    // mbedtls is built without MBEDTLS_THREADING_C: one generator, one lock.
    struct Generator
    {
        std::mutex lock;
        mbedtls_entropy_context entropy;
        mbedtls_ctr_drbg_context drbg;
        bool seeded = false;

        Generator()
        {
            mbedtls_entropy_init(&entropy);
            mbedtls_ctr_drbg_init(&drbg);
            static const unsigned char personal[] = "localsend-switch";
            seeded = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, personal, sizeof(personal) - 1) == 0;
            if (!seeded)
                log("rng: seeding failed");
        }
    };

    Generator& generator()
    {
        static Generator instance;
        return instance;
    }
} // namespace

int rng(void*, unsigned char* out, size_t length)
{
    Generator& g = generator();
    std::lock_guard<std::mutex> guard(g.lock);
    if (!g.seeded)
        return MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
    // CTR-DRBG hands out at most MBEDTLS_CTR_DRBG_MAX_REQUEST bytes per call.
    while (length > 0)
    {
        const size_t part = length < MBEDTLS_CTR_DRBG_MAX_REQUEST ? length : MBEDTLS_CTR_DRBG_MAX_REQUEST;
        if (int error = mbedtls_ctr_drbg_random(&g.drbg, out, part))
            return error;
        out += part;
        length -= part;
    }
    return 0;
}

void randomBytes(unsigned char* out, size_t length) { rng(nullptr, out, length); }

std::string hex(const unsigned char* data, size_t length)
{
    static const char digits[] = "0123456789ABCDEF";
    std::string text(length * 2, '0');
    for (size_t i = 0; i < length; i++)
    {
        text[i * 2]     = digits[data[i] >> 4];
        text[i * 2 + 1] = digits[data[i] & 15];
    }
    return text;
}

std::string randomHex(size_t bytes)
{
    std::string buffer(bytes, '\0');
    randomBytes(reinterpret_cast<unsigned char*>(&buffer[0]), bytes);
    return hex(reinterpret_cast<const unsigned char*>(buffer.data()), bytes);
}

std::string uuid4()
{
    unsigned char b[16];
    randomBytes(b, sizeof(b));
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    const std::string h = toLower(hex(b, sizeof(b)));
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}

std::string toLower(std::string text)
{
    for (char& c : text)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return text;
}

std::string urlEncode(const std::string& text)
{
    static const char digits[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text)
    {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            out += char(c);
        else
        {
            out += '%';
            out += digits[c >> 4];
            out += digits[c & 15];
        }
    }
    return out;
}

std::string urlDecode(const std::string& text)
{
    const auto value = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    std::string out;
    for (size_t i = 0; i < text.size(); i++)
    {
        if (text[i] == '%' && i + 2 < text.size() && value(text[i + 1]) >= 0 && value(text[i + 2]) >= 0)
        {
            out += char(value(text[i + 1]) * 16 + value(text[i + 2]));
            i += 2;
        }
        else if (text[i] == '+')
            out += ' ';
        else
            out += text[i];
    }
    return out;
}

std::map<std::string, std::string> parseQuery(const std::string& query)
{
    std::map<std::string, std::string> params;
    size_t start = 0;
    while (start <= query.size())
    {
        size_t end = query.find('&', start);
        if (end == std::string::npos)
            end = query.size();
        const std::string pair = query.substr(start, end - start);
        if (!pair.empty())
        {
            const size_t eq = pair.find('=');
            if (eq == std::string::npos)
                params[urlDecode(pair)] = "";
            else
                params[urlDecode(pair.substr(0, eq))] = urlDecode(pair.substr(eq + 1));
        }
        start = end + 1;
    }
    return params;
}

std::string mimeType(const std::string& fileName)
{
    static const std::map<std::string, std::string> types = {
        { "jpg", "image/jpeg" }, { "jpeg", "image/jpeg" }, { "png", "image/png" }, { "gif", "image/gif" },
        { "webp", "image/webp" }, { "bmp", "image/bmp" }, { "heic", "image/heic" }, { "svg", "image/svg+xml" },
        { "mp4", "video/mp4" }, { "mov", "video/quicktime" }, { "mkv", "video/x-matroska" }, { "webm", "video/webm" },
        { "avi", "video/x-msvideo" }, { "mp3", "audio/mpeg" }, { "ogg", "audio/ogg" }, { "wav", "audio/wav" },
        { "flac", "audio/flac" }, { "m4a", "audio/mp4" }, { "txt", "text/plain" }, { "md", "text/markdown" },
        { "json", "application/json" }, { "xml", "application/xml" }, { "html", "text/html" }, { "csv", "text/csv" },
        { "pdf", "application/pdf" }, { "zip", "application/zip" }, { "7z", "application/x-7z-compressed" },
        { "rar", "application/vnd.rar" }, { "gz", "application/gzip" }, { "tar", "application/x-tar" },
        { "apk", "application/vnd.android.package-archive" }, { "nro", "application/octet-stream" },
        { "nsp", "application/octet-stream" }, { "xci", "application/octet-stream" },
    };
    const size_t dot = fileName.rfind('.');
    if (dot == std::string::npos)
        return "application/octet-stream";
    const auto found = types.find(toLower(fileName.substr(dot + 1)));
    return found == types.end() ? "application/octet-stream" : found->second;
}

std::string formatBytes(uint64_t bytes)
{
    static const char* units[] = { "B", "KB", "MB", "GB", "TB" };
    double value = double(bytes);
    int unit     = 0;
    while (value >= 1024 && unit < 4)
    {
        value /= 1024;
        unit++;
    }
    char text[32];
    std::snprintf(text, sizeof(text), unit == 0 ? "%.0f %s" : "%.1f %s", value, units[unit]);
    return text;
}

std::string baseName(const std::string& path)
{
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string randomAlias()
{
    static const char* adjectives[] = { "Adorable", "Brave", "Calm", "Clever", "Cool", "Cute", "Eager", "Fancy", "Fast",
        "Happy", "Lucky", "Nice", "Quick", "Shiny", "Smart", "Sunny", "Swift", "Witty" };
    static const char* fruits[] = { "Apple", "Banana", "Cherry", "Grape", "Kiwi", "Lemon", "Mango", "Melon", "Orange",
        "Papaya", "Peach", "Pear", "Plum", "Strawberry" };
    unsigned char pick[2];
    randomBytes(pick, sizeof(pick));
    return std::string(adjectives[pick[0] % (sizeof(adjectives) / sizeof(*adjectives))]) + " " +
        fruits[pick[1] % (sizeof(fruits) / sizeof(*fruits))];
}

bool isDirectory(const std::string& path)
{
    struct stat info;
    return ::stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

bool makeDirs(const std::string& path)
{
    if (path.empty() || isDirectory(path))
        return true;
    // Every prefix ending before a '/', skipping the device ("sdmc:") and the root.
    for (size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1))
    {
        const std::string part = path.substr(0, slash);
        if (!part.empty() && part.back() != ':' && !isDirectory(part))
            ::mkdir(part.c_str(), 0777);
    }
    ::mkdir(path.c_str(), 0777);
    return isDirectory(path);
}

bool readFile(const std::string& path, std::string& content)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    content.clear();
    char buffer[8192];
    size_t read;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
        content.append(buffer, read);
    const bool ok = !std::ferror(file);
    std::fclose(file);
    return ok;
}

bool writeFile(const std::string& path, const std::string& content)
{
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
        return false;
    const bool written = std::fwrite(content.data(), 1, content.size(), file) == content.size();
    return std::fclose(file) == 0 && written;
}

std::string uniquePath(const std::string& path)
{
    struct stat info;
    if (::stat(path.c_str(), &info) != 0)
        return path;
    const size_t slash = path.rfind('/');
    size_t dot         = path.rfind('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || dot == slash + 1)
        dot = path.size();
    for (int i = 1;; i++)
    {
        const std::string candidate = path.substr(0, dot) + " (" + std::to_string(i) + ")" + path.substr(dot);
        if (::stat(candidate.c_str(), &info) != 0)
            return candidate;
    }
}

} // namespace ls
