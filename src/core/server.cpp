#include "core/server.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/sha256.h>

#include "core/discovery.hpp"
#include "core/util.hpp"

namespace ls
{

namespace
{
    using Clock = std::chrono::steady_clock;

    constexpr int MAX_CONNECTIONS    = 16;
    constexpr int STALL_SECONDS      = 60;
    constexpr int ASK_LIMIT_SECONDS  = 600;
    constexpr const char* API        = "/api/localsend/v2/";

    std::string errorJson(const std::string& message) { return nlohmann::json { { "message", message } }.dump(); }

    // A received file's name as a safe path under the save folder: folders are kept, "..", "." and characters the SD
    // card's FAT can't hold are not.
    std::string safeRelativePath(const std::string& name)
    {
        std::string result, part;
        const auto flush = [&] {
            if (!part.empty() && part != "." && part != "..")
                result += (result.empty() ? "" : "/") + part;
            part.clear();
        };
        for (char c : name)
        {
            if (c == '/' || c == '\\')
                flush();
            else if (std::strchr(":*?\"<>|", c) || (unsigned char)c < 32)
                part += '_';
            else
                part += c;
        }
        flush();
        return result.empty() ? "file" : result;
    }
} // namespace

struct Server::Session
{
    struct File
    {
        FileMeta meta;
        std::string token;
        bool started = false;
        bool done    = false;
        bool failed  = false;
    };

    std::string id;
    Device sender;
    std::map<std::string, File> files;
    uint64_t total = 0;
    std::atomic<uint64_t> received { 0 };
    std::atomic<bool> cancelled { false };
    std::set<Conn*> uploads;
    Clock::time_point lastActivity = Clock::now();
    std::vector<std::string> saved;
    bool finished = false;
};

Server::Server(Identity& identity, Discovery& discovery, ServerEvents events)
    : identity_(identity)
    , discovery_(discovery)
    , events_(std::move(events))
{
}

Server::~Server() { stop(); }

std::string Server::error()
{
    std::lock_guard<std::mutex> guard(lock_);
    return error_;
}

bool Server::start()
{
    if (running_)
        return true;
    const uint16_t port = settings().port;
    socket_             = ::socket(AF_INET, SOCK_STREAM, 0);
    const int yes       = 1;
    sockaddr_in address {};
    address.sin_family      = AF_INET;
    address.sin_port        = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (socket_ < 0 || ::setsockopt(socket_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) != 0 ||
        ::bind(socket_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || ::listen(socket_, 16) != 0)
    {
        std::lock_guard<std::mutex> guard(lock_);
        error_ = "Can't receive: port " + std::to_string(port) + " is unavailable (" + std::strerror(errno) + ").";
        log("server: %s", error_.c_str());
        if (socket_ >= 0)
            ::close(socket_);
        socket_ = -1;
        return false;
    }
    {
        std::lock_guard<std::mutex> guard(lock_);
        error_.clear();
    }
    running_  = true;
    acceptor_ = std::thread([this] { acceptLoop(); });
    log("server: listening on port %u (%s)", unsigned(port), settings().https ? "https" : "http");
    return true;
}

void Server::stop()
{
    if (!running_)
        return;
    running_ = false;
    if (acceptor_.joinable())
        acceptor_.join();
    {
        std::lock_guard<std::mutex> guard(lock_);
        for (Conn* conn : active_)
            conn->abort();
    }
    // The acceptor is gone, so the workers are this thread's alone.
    for (Worker& worker : workers_)
        worker.thread.join();
    workers_.clear();
    std::lock_guard<std::mutex> guard(lock_);
    session_.reset();
    pending_ = false;
}

void Server::acceptLoop()
{
    while (running_)
    {
        checkStalled();
        pollfd entry { socket_, POLLIN, 0 };
        if (::poll(&entry, 1, 500) <= 0)
            continue;
        sockaddr_in from {};
        socklen_t size = sizeof(from);
        const int fd   = ::accept(socket_, reinterpret_cast<sockaddr*>(&from), &size);
        if (fd < 0)
            continue;
        // Threads are joined, never detached: libnx's pthreads can't detach (std::thread::detach throws, which
        // terminates the app).
        workers_.erase(std::remove_if(workers_.begin(), workers_.end(),
                           [](Worker& worker) {
                               if (!*worker.done)
                                   return false;
                               worker.thread.join();
                               return true;
                           }),
            workers_.end());
        if (workers_.size() >= MAX_CONNECTIONS)
        {
            ::close(fd);
            continue;
        }
        char ip[INET_ADDRSTRLEN] = {};
        ::inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
        auto done = std::make_shared<std::atomic<bool>>(false);
        workers_.push_back({ std::thread([this, fd, address = std::string(ip), done] {
                                handle(fd, address);
                                *done = true;
                            }),
            done });
    }
    ::close(socket_);
    socket_ = -1;
}

void Server::handle(int fd, std::string ip)
{
    Conn conn(fd);
    conn.setPeerIp(ip);
    conn.setTimeout(15000);
    {
        std::lock_guard<std::mutex> guard(lock_);
        if (!running_)
            return;
        active_.insert(&conn);
    }
    struct Untrack
    {
        Server* server;
        Conn* conn;
        ~Untrack()
        {
            std::lock_guard<std::mutex> guard(server->lock_);
            server->active_.erase(conn);
        }
    } untrack { this, &conn };

    std::string tlsProblem;
    if (settings().https && !conn.startTls(identity_.serverConfig(), tlsProblem))
    {
        log("server: %s from %s", tlsProblem.c_str(), ip.c_str());
        return;
    }
    http::Reader reader(conn);
    http::Message request;
    if (!http::readHead(reader, true, request))
        return;
    http::Body body(reader, request);

    const std::string& path = request.path;
    if (path.compare(0, std::strlen(API), API) != 0)
    {
        http::writeResponse(conn, 404, "application/json", errorJson("Not found"));
        return;
    }
    const std::string route = path.substr(std::strlen(API));
    std::string content;
    if (route == "upload")
    {
        onUpload(conn, request.query, body);
        return;
    }
    if (!body.readAll(content, 16 * 1024 * 1024))
    {
        http::writeResponse(conn, 400, "application/json", errorJson("Invalid body"));
        return;
    }
    if (route == "register" && request.method == "POST")
        onRegister(conn, content);
    else if (route == "info")
        http::writeResponse(conn, 200, "application/json", deviceJson(self(identity_), false).dump());
    else if (route == "prepare-upload" && request.method == "POST")
        onPrepareUpload(conn, request.query, content);
    else if (route == "cancel" && request.method == "POST")
        onCancel(conn, request.query);
    else
        http::writeResponse(conn, 404, "application/json", errorJson("Not found"));
}

void Server::onRegister(Conn& conn, const std::string& body)
{
    Device device;
    if (!parseDevice(nlohmann::json::parse(body, nullptr, false), device))
    {
        http::writeResponse(conn, 400, "application/json", errorJson("Invalid body"));
        return;
    }
    device.ip = conn.peerIp();
    // Over TLS the client certificate proves the fingerprint; a claim it disagrees with is ignored. Older apps send
    // no certificate: their claim is all there is.
    const std::string proven = conn.peerFingerprint();
    const bool trusted       = proven.empty() || toLower(proven) == toLower(device.fingerprint);
    if (!proven.empty())
        device.fingerprint = proven;
    if (trusted && device.fingerprint != self(identity_).fingerprint)
        discovery_.add(device);
    http::writeResponse(conn, 200, "application/json", deviceJson(self(identity_), false).dump());
}

void Server::onPrepareUpload(Conn& conn, const std::map<std::string, std::string>& query, const std::string& body)
{
    const Settings current = settings();
    if (!current.pin.empty())
    {
        const auto pin = query.find("pin");
        if (pin == query.end() || pin->second != current.pin)
        {
            http::writeResponse(conn, 401, "application/json", errorJson(pin == query.end() ? "PIN required" : "Invalid PIN"));
            return;
        }
    }

    const auto json = nlohmann::json::parse(body, nullptr, false);
    Device sender;
    std::vector<FileMeta> files;
    if (!json.is_object() || !json.contains("info") || !parseDevice(json["info"], sender) || !json.contains("files") ||
        !json["files"].is_object() || json["files"].empty())
    {
        http::writeResponse(conn, 400, "application/json", errorJson("Invalid body"));
        return;
    }
    for (const auto& item : json["files"].items())
    {
        FileMeta file;
        if (!parseFile(item.value(), file))
        {
            http::writeResponse(conn, 400, "application/json", errorJson("Invalid body"));
            return;
        }
        files.push_back(file);
    }
    sender.ip                = conn.peerIp();
    const std::string proven = conn.peerFingerprint();
    if (!proven.empty())
    {
        if (toLower(proven) != toLower(sender.fingerprint))
        {
            http::writeResponse(conn, 403, "application/json", errorJson("Fingerprint does not match the certificate"));
            return;
        }
        sender.fingerprint = proven;
    }

    {
        std::lock_guard<std::mutex> guard(lock_);
        if (pending_ || session_)
        {
            http::writeResponse(conn, 409, "application/json", errorJson("Blocked by another session"));
            return;
        }
        pending_ = true;
    }
    const auto release = [this] {
        std::lock_guard<std::mutex> guard(lock_);
        pending_ = false;
    };

    // A text message comes as one text file whose preview is the text: shown, nothing to transfer.
    if (files.size() == 1 && files[0].fileType.compare(0, 5, "text/") == 0 && !files[0].preview.empty())
    {
        release();
        if (events_.message)
            events_.message(sender, files[0].preview);
        http::writeResponse(conn, 204);
        return;
    }

    bool accepted = current.autoAccept;
    if (!accepted)
    {
        struct Decision
        {
            std::mutex lock;
            std::condition_variable changed;
            int value = -1;
        };
        auto decision = std::make_shared<Decision>();
        events_.askAccept(sender, files, [decision](bool yes) {
            std::lock_guard<std::mutex> guard(decision->lock);
            if (decision->value == -1)
                decision->value = yes ? 1 : 0;
            decision->changed.notify_all();
        });
        const auto deadline = Clock::now() + std::chrono::seconds(ASK_LIMIT_SECONDS);
        std::unique_lock<std::mutex> guard(decision->lock);
        while (decision->value == -1)
        {
            decision->changed.wait_for(guard, std::chrono::milliseconds(250));
            // The sender only ever closes the connection while waiting: anything readable means it gave up.
            if (decision->value == -1 && (!running_ || conn.peerActive() || Clock::now() > deadline))
            {
                decision->value = 0;
                guard.unlock();
                release();
                if (events_.askWithdrawn)
                    events_.askWithdrawn();
                return;
            }
        }
        accepted = decision->value == 1;
    }
    if (!accepted)
    {
        release();
        http::writeResponse(conn, 403, "application/json", errorJson("Rejected"));
        return;
    }

    auto session    = std::make_shared<Session>();
    session->id     = uuid4();
    session->sender = sender;
    nlohmann::json tokens = nlohmann::json::object();
    for (const FileMeta& file : files)
    {
        Session::File entry;
        entry.meta  = file;
        entry.token = randomHex(16);
        tokens[file.id] = entry.token;
        session->total += file.size;
        session->files[file.id] = entry;
    }
    {
        std::lock_guard<std::mutex> guard(lock_);
        pending_ = false;
        session_ = session;
    }
    makeDirs(current.saveDir);
    if (events_.receiveStarted)
        events_.receiveStarted(sender, files.size(), session->total);
    http::writeResponse(conn, 200, "application/json", nlohmann::json { { "sessionId", session->id }, { "files", tokens } }.dump());
}

void Server::onUpload(Conn& conn, const std::map<std::string, std::string>& query, http::Body& body)
{
    const auto param = [&query](const char* name) {
        const auto found = query.find(name);
        return found == query.end() ? std::string() : found->second;
    };
    const std::string sessionId = param("sessionId"), fileId = param("fileId"), token = param("token");
    if (sessionId.empty() || fileId.empty() || token.empty())
    {
        http::writeResponse(conn, 400, "application/json", errorJson("Missing parameters"));
        return;
    }

    std::shared_ptr<Session> session;
    FileMeta meta;
    {
        std::lock_guard<std::mutex> guard(lock_);
        if (!session_ || session_->id != sessionId || session_->sender.ip != conn.peerIp())
        {
            http::writeResponse(conn, session_ ? 409 : 403, "application/json",
                errorJson(session_ ? "Blocked by another session" : "Invalid token or IP address"));
            return;
        }
        session                 = session_;
        const auto found        = session->files.find(fileId);
        if (found == session->files.end() || found->second.token != token || found->second.started)
        {
            http::writeResponse(conn, 403, "application/json", errorJson("Invalid token or IP address"));
            return;
        }
        found->second.started = true;
        meta                  = found->second.meta;
        session->uploads.insert(&conn);
        session->lastActivity = Clock::now();
    }

    const std::string folder = settings().saveDir;
    const std::string relative = safeRelativePath(meta.fileName);
    const std::string path   = uniquePath(folder + "/" + relative);
    makeDirs(path.substr(0, path.rfind('/')));
    FILE* file = std::fopen(path.c_str(), "wb");
    std::vector<char> buffer(256 * 1024);
    std::vector<char> fileBuffer(512 * 1024);
    if (file)
        std::setvbuf(file, fileBuffer.data(), _IOFBF, fileBuffer.size());

    mbedtls_sha256_context hash;
    mbedtls_sha256_init(&hash);
    mbedtls_sha256_starts_ret(&hash, 0);
    uint64_t written   = 0;
    bool ok            = file != nullptr;
    auto lastReport    = Clock::now();
    while (ok)
    {
        const long received = body.read(buffer.data(), buffer.size());
        if (received == 0)
            break;
        if (received < 0 || session->cancelled || std::fwrite(buffer.data(), 1, size_t(received), file) != size_t(received))
        {
            ok = false;
            break;
        }
        mbedtls_sha256_update_ret(&hash, reinterpret_cast<unsigned char*>(buffer.data()), size_t(received));
        written += uint64_t(received);
        session->received += uint64_t(received);
        if (Clock::now() - lastReport > std::chrono::milliseconds(100))
        {
            lastReport = Clock::now();
            {
                std::lock_guard<std::mutex> guard(lock_);
                session->lastActivity = lastReport;
            }
            if (events_.receiveProgress)
                events_.receiveProgress(session->received, session->total);
        }
    }
    if (file && std::fclose(file) != 0)
        ok = false;
    unsigned char digest[32];
    mbedtls_sha256_finish_ret(&hash, digest);
    mbedtls_sha256_free(&hash);

    int status = 200;
    std::string problem;
    if (!ok || written != meta.size)
    {
        status  = 500;
        problem = file ? "\"" + meta.fileName + "\" did not arrive complete." : "Could not write \"" + path + "\".";
    }
    else if (!meta.sha256.empty() && toLower(hex(digest, sizeof(digest))) != toLower(meta.sha256))
    {
        status  = 422;
        problem = "\"" + meta.fileName + "\" arrived damaged (checksum mismatch).";
    }
    if (status != 200)
        std::remove(path.c_str());
    {
        std::lock_guard<std::mutex> guard(lock_);
        session->uploads.erase(&conn);
        session->lastActivity = Clock::now();
        Session::File& entry  = session->files[fileId];
        entry.done            = status == 200;
        entry.failed          = status != 200;
        if (status == 200)
            session->saved.push_back(path);
    }
    if (events_.receiveProgress)
        events_.receiveProgress(session->received, session->total);
    if (status == 200)
        http::writeResponse(conn, 200);
    else
        http::writeResponse(conn, status, "application/json", errorJson(problem));
    finishIfDone(session, session->cancelled ? "" : problem);
}

void Server::onCancel(Conn& conn, const std::map<std::string, std::string>& query)
{
    const auto id = query.find("sessionId");
    std::shared_ptr<Session> session;
    {
        std::lock_guard<std::mutex> guard(lock_);
        if (session_ && id != query.end() && session_->id == id->second && session_->sender.ip == conn.peerIp())
            session = session_;
    }
    if (session)
    {
        session->cancelled = true;
        {
            std::lock_guard<std::mutex> guard(lock_);
            for (Conn* upload : session->uploads)
                upload->abort();
        }
        finishIfDone(session, "The sender cancelled.");
    }
    http::writeResponse(conn, 200);
}

void Server::cancelReceive()
{
    std::shared_ptr<Session> session;
    {
        std::lock_guard<std::mutex> guard(lock_);
        session = session_;
        if (!session)
            return;
        session->cancelled = true;
        for (Conn* upload : session->uploads)
            upload->abort();
    }
    finishIfDone(session, "Cancelled.");
}

void Server::finishIfDone(const std::shared_ptr<Session>& session, const std::string& problem)
{
    std::vector<std::string> saved;
    std::string summary = problem;
    {
        std::lock_guard<std::mutex> guard(lock_);
        if (session->finished)
            return;
        size_t failed = 0, open = 0;
        for (const auto& [id, file] : session->files)
        {
            failed += file.failed ? 1 : 0;
            open += file.done || file.failed ? 0 : 1;
        }
        if (summary.empty() && open > 0)
            return;
        if (summary.empty() && failed > 0)
            summary = std::to_string(failed) + (failed == 1 ? " file" : " files") + " did not arrive.";
        session->finished = true;
        if (session_ == session)
            session_.reset();
        saved = session->saved;
    }
    if (events_.receiveFinished)
        events_.receiveFinished(saved, summary);
}

void Server::checkStalled()
{
    std::shared_ptr<Session> stalled;
    {
        std::lock_guard<std::mutex> guard(lock_);
        if (session_ && session_->uploads.empty() && Clock::now() - session_->lastActivity > std::chrono::seconds(STALL_SECONDS))
            stalled = session_;
    }
    if (stalled)
        finishIfDone(stalled, "The sender stopped sending.");
}

} // namespace ls
