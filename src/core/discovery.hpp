#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/protocol.hpp"

namespace ls
{

// Finds other LocalSend devices: UDP multicast announcements (answered with an HTTP register request, as the
// official app does), and on request an HTTP scan of the local /24 for networks that drop multicast.
class Discovery
{
  public:
    explicit Discovery(Identity& identity);
    ~Discovery();

    void start();
    void stop();

    // Sends this device's announcement (three times, as datagrams get lost) in the background.
    void announce();
    // Asks every address of the local /24 in the background.
    void scan();
    bool scanning() const { return scanning_; }

    // Known devices, newest first.
    std::vector<Device> devices();
    // A device that registered with this one's server.
    void add(const Device& device);
    void clear();
    // A note for the UI when multicast could not be set up.
    std::string problem();

    // Called on any thread when the device list changed.
    std::function<void()> onChanged;

  private:
    void listen();
    void answer(const Device& announcer);
    bool registerWith(const std::string& ip, uint16_t port, bool https, const std::string& pin);
    void sendDatagram(const nlohmann::json& message);
    void runScan();
    void post(std::function<void()> task);
    void work();

    Identity& identity_;
    std::atomic<bool> running_ { false };
    std::atomic<bool> scanning_ { false };
    int socket_ = -1;
    std::thread listener_;
    std::thread scanner_;

    std::mutex lock_;
    std::vector<Device> devices_;
    std::string problem_;

    // A few workers for register requests, so slow devices don't hold up the rest.
    std::vector<std::thread> workers_;
    std::deque<std::function<void()>> tasks_;
    std::condition_variable tasksChanged_;
};

} // namespace ls
