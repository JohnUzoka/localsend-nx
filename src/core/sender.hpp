#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/protocol.hpp"

namespace ls
{

// What a send tells the UI. Every callback runs on the send's thread.
struct SendEvents
{
    std::function<void(const std::string& status)> status;
    std::function<void(uint64_t sent, uint64_t total)> progress;
    // The receiver wants a PIN: call `answer` with it, or with "" to give up.
    std::function<void(bool wrongPin, std::function<void(std::string)> answer)> askPin;
    // `ok` false: `message` says why.
    std::function<void(bool ok, const std::string& message)> finished;
};

// Sends files, or a text message, to one device on its own thread.
class SendJob
{
  public:
    // `files`: paths of the files; `text`: a message instead, when `files` is empty.
    SendJob(Identity& identity, Device target, std::vector<std::string> files, std::string text, SendEvents events);
    ~SendJob();

    void cancel();

    struct PinReply
    {
        std::mutex lock;
        std::condition_variable changed;
        bool answered = false;
        std::string pin;
    };

  private:
    void run();
    bool prepare(std::string& sessionId, std::map<std::string, std::string>& tokens, std::string& outcome);
    void cancelRemote(const std::string& sessionId);

    Identity& identity_;
    Device target_;
    std::vector<std::string> paths_;
    std::string text_;
    SendEvents events_;
    std::vector<FileMeta> files_;
    CancelToken cancel_;
    std::mutex pinLock_;
    std::shared_ptr<PinReply> pinReply_; // while a PIN is asked for
    std::thread thread_;
};

} // namespace ls
