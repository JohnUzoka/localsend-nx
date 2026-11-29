#include "core/discovery.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "core/http.hpp"
#include "core/util.hpp"

namespace ls
{

namespace
{
    constexpr int WORKERS        = 4;
    constexpr int SCAN_BATCH     = 32;
    constexpr int SCAN_TIMEOUT   = 700; // ms per batch of connects
    constexpr int REGISTER_LIMIT = 3000;

    void sleepFor(int milliseconds) { std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds)); }
} // namespace

Discovery::Discovery(Identity& identity)
    : identity_(identity)
{
}

Discovery::~Discovery() { stop(); }

void Discovery::start()
{
    if (running_)
        return;
    running_ = true;
    for (int i = 0; i < WORKERS; i++)
        workers_.emplace_back([this] { work(); });

    const uint16_t port = settings().port;
    socket_             = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (socket_ < 0)
    {
        std::lock_guard<std::mutex> guard(lock_);
        problem_ = "Multicast is unavailable; use Scan.";
        return;
    }
    const int yes = 1;
    ::setsockopt(socket_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#ifdef SO_REUSEPORT
    ::setsockopt(socket_, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(yes));
#endif
    sockaddr_in address {};
    address.sin_family      = AF_INET;
    address.sin_port        = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(socket_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
        log("discovery: bind failed: %s", std::strerror(errno));

    ip_mreq membership {};
    ::inet_pton(AF_INET, MULTICAST_GROUP, &membership.imr_multiaddr);
    const std::string local = localIp();
    if (local.empty() || ::inet_pton(AF_INET, local.c_str(), &membership.imr_interface) != 1)
        membership.imr_interface.s_addr = htonl(INADDR_ANY);
    if (::setsockopt(socket_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &membership, sizeof(membership)) != 0)
    {
        log("discovery: joining %s failed: %s", MULTICAST_GROUP, std::strerror(errno));
        std::lock_guard<std::mutex> guard(lock_);
        problem_ = "This network did not let LocalSend listen for devices; use Scan.";
    }
    ::setsockopt(socket_, IPPROTO_IP, IP_MULTICAST_IF, &membership.imr_interface, sizeof(membership.imr_interface));
    // Short receive timeout, so stop() is noticed.
    timeval timeout { 0, 500 * 1000 };
    ::setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

    listener_ = std::thread([this] { listen(); });
    log("discovery: listening on %s:%u (local address %s)", MULTICAST_GROUP, unsigned(port), local.c_str());
}

void Discovery::stop()
{
    if (!running_)
        return;
    running_ = false;
    tasksChanged_.notify_all();
    if (listener_.joinable())
        listener_.join();
    if (scanner_.joinable())
        scanner_.join();
    for (auto& worker : workers_)
        worker.join();
    workers_.clear();
    if (socket_ >= 0)
        ::close(socket_);
    socket_ = -1;
}

void Discovery::post(std::function<void()> task)
{
    {
        std::lock_guard<std::mutex> guard(lock_);
        tasks_.push_back(std::move(task));
    }
    tasksChanged_.notify_one();
}

void Discovery::work()
{
    for (;;)
    {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> guard(lock_);
            tasksChanged_.wait(guard, [this] { return !running_ || !tasks_.empty(); });
            if (!running_)
                return;
            task = std::move(tasks_.front());
            tasks_.pop_front();
        }
        task();
    }
}

void Discovery::listen()
{
    std::string buffer(65536, '\0');
    while (running_)
    {
        sockaddr_in from {};
        socklen_t size        = sizeof(from);
        const ssize_t received = ::recvfrom(socket_, &buffer[0], buffer.size(), 0, reinterpret_cast<sockaddr*>(&from), &size);
        if (received <= 0)
            continue;
        const auto json = nlohmann::json::parse(buffer.begin(), buffer.begin() + received, nullptr, false);
        Device device;
        if (!parseDevice(json, device) || device.fingerprint == self(identity_).fingerprint)
            continue;
        char ip[INET_ADDRSTRLEN] = {};
        ::inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
        device.ip = ip;
        add(device);
        // Version 2 has "announce", version 1 "announcement"; false marks a legacy answer to an announcement.
        const auto flag = [&json](const char* key, bool fallback) {
            const auto found = json.find(key);
            return found != json.end() && found->is_boolean() ? found->get<bool>() : fallback;
        };
        if (flag("announce", flag("announcement", true)))
            post([this, device] { answer(device); });
    }
}

void Discovery::answer(const Device& announcer)
{
    if (registerWith(announcer.ip, announcer.port, announcer.https, announcer.https ? announcer.fingerprint : ""))
        return;
    // Older apps also take an answer by multicast.
    nlohmann::json message  = deviceJson(self(identity_), true);
    message["announce"]     = false;
    message["announcement"] = false;
    sendDatagram(message);
}

bool Discovery::registerWith(const std::string& ip, uint16_t port, bool https, const std::string& pin)
{
    http::Target target { ip, port, https, pin };
    const auto response = http::request(identity_, target, "POST", "/api/localsend/v2/register",
        deviceJson(self(identity_), true).dump(), REGISTER_LIMIT);
    if (response.status != 200)
        return false;
    Device device;
    device.ip    = ip;
    device.port  = port;
    device.https = https;
    if (!parseDevice(nlohmann::json::parse(response.body, nullptr, false), device))
        return false;
    // Over HTTPS the certificate says who it is, whatever the body claims.
    if (https && !response.peerFingerprint.empty())
        device.fingerprint = response.peerFingerprint;
    if (device.fingerprint == self(identity_).fingerprint)
        return true;
    add(device);
    return true;
}

void Discovery::sendDatagram(const nlohmann::json& message)
{
    if (socket_ < 0)
        return;
    sockaddr_in group {};
    group.sin_family = AF_INET;
    group.sin_port   = htons(settings().port);
    ::inet_pton(AF_INET, MULTICAST_GROUP, &group.sin_addr);
    const std::string data = message.dump();
    if (::sendto(socket_, data.data(), data.size(), 0, reinterpret_cast<sockaddr*>(&group), sizeof(group)) < 0)
        log("discovery: sending failed: %s", std::strerror(errno));
}

void Discovery::announce()
{
    post([this] {
        nlohmann::json message  = deviceJson(self(identity_), true);
        message["announce"]     = true;
        message["announcement"] = true;
        for (int delay : { 100, 500, 2000 })
        {
            sleepFor(delay);
            if (!running_)
                return;
            sendDatagram(message);
        }
    });
}

void Discovery::scan()
{
    if (scanning_.exchange(true))
        return;
    if (scanner_.joinable())
        scanner_.join();
    scanner_ = std::thread([this] {
        runScan();
        scanning_ = false;
        if (onChanged)
            onChanged();
    });
}

void Discovery::runScan()
{
    const std::string local = localIp();
    const size_t lastDot    = local.rfind('.');
    if (lastDot == std::string::npos)
        return;
    const std::string prefix = local.substr(0, lastDot + 1);
    const uint16_t port      = settings().port;
    log("discovery: scanning %s0/24", prefix.c_str());

    for (int first = 1; first < 255 && running_; first += SCAN_BATCH)
    {
        // Start a batch of connects at once, then see which got through.
        std::vector<pollfd> sockets;
        std::vector<std::string> addresses;
        for (int host = first; host < first + SCAN_BATCH && host < 255; host++)
        {
            const std::string ip = prefix + std::to_string(host);
            if (ip == local)
                continue;
            sockaddr_in address {};
            address.sin_family = AF_INET;
            address.sin_port   = htons(port);
            ::inet_pton(AF_INET, ip.c_str(), &address.sin_addr);
            const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
            if (fd < 0)
                break;
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            const int result = ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address));
            if (result != 0 && errno != EINPROGRESS)
            {
                ::close(fd);
                continue;
            }
            sockets.push_back({ fd, POLLOUT, 0 });
            addresses.push_back(ip);
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(SCAN_TIMEOUT);
        std::vector<bool> open(sockets.size(), false);
        size_t pending = sockets.size();
        while (pending > 0)
        {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0 || ::poll(sockets.data(), sockets.size(), int(left)) <= 0)
                break;
            for (size_t i = 0; i < sockets.size(); i++)
            {
                if (sockets[i].fd < 0 || !sockets[i].revents)
                    continue;
                int error     = 0;
                socklen_t len = sizeof(error);
                ::getsockopt(sockets[i].fd, SOL_SOCKET, SO_ERROR, &error, &len);
                open[i] = error == 0 && (sockets[i].revents & POLLOUT);
                ::close(sockets[i].fd);
                sockets[i].fd = -1; // poll skips negative descriptors
                pending--;
            }
        }
        for (size_t i = 0; i < sockets.size(); i++)
        {
            if (sockets[i].fd >= 0)
                ::close(sockets[i].fd);
            if (open[i])
            {
                const std::string ip = addresses[i];
                post([this, ip, port] {
                    if (!registerWith(ip, port, true, ""))
                        registerWith(ip, port, false, "");
                });
            }
        }
    }
}

std::vector<Device> Discovery::devices()
{
    std::lock_guard<std::mutex> guard(lock_);
    return devices_;
}

void Discovery::add(const Device& device)
{
    {
        std::lock_guard<std::mutex> guard(lock_);
        devices_.erase(std::remove_if(devices_.begin(), devices_.end(),
                           [&](const Device& known) {
                               return known.fingerprint == device.fingerprint || (known.ip == device.ip && known.port == device.port);
                           }),
            devices_.end());
        devices_.insert(devices_.begin(), device);
    }
    if (onChanged)
        onChanged();
}

void Discovery::clear()
{
    {
        std::lock_guard<std::mutex> guard(lock_);
        devices_.clear();
    }
    if (onChanged)
        onChanged();
}

std::string Discovery::problem()
{
    std::lock_guard<std::mutex> guard(lock_);
    return problem_;
}

} // namespace ls
