#include "core/sender.hpp"

#include <chrono>
#include <cstdio>
#include <sys/stat.h>

#include "core/http.hpp"
#include "core/util.hpp"

namespace ls
{

namespace
{
    // Waiting for the receiver's user to answer.
    constexpr int ANSWER_LIMIT = 10 * 60 * 1000;
} // namespace

SendJob::SendJob(Identity& identity, Device target, std::vector<std::string> files, std::string text, SendEvents events)
    : identity_(identity)
    , target_(std::move(target))
    , paths_(std::move(files))
    , text_(std::move(text))
    , events_(std::move(events))
{
    thread_ = std::thread([this] { run(); });
}

SendJob::~SendJob()
{
    cancel();
    if (thread_.joinable())
        thread_.join();
}

void SendJob::cancel()
{
    cancel_.cancel();
    std::lock_guard<std::mutex> guard(pinLock_);
    if (pinReply_)
    {
        std::lock_guard<std::mutex> replyGuard(pinReply_->lock);
        pinReply_->changed.notify_all();
    }
}

void SendJob::run()
{
    if (paths_.empty())
    {
        FileMeta message;
        message.id       = uuid4();
        message.fileName = message.id + ".txt";
        message.size     = text_.size();
        message.fileType = "text/plain";
        message.preview  = text_;
        files_.push_back(message);
    }
    for (const std::string& path : paths_)
    {
        struct stat info;
        if (::stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode))
        {
            events_.finished(false, "Can't read \"" + path + "\".");
            return;
        }
        FileMeta file;
        file.id       = uuid4();
        file.fileName = baseName(path);
        file.size     = uint64_t(info.st_size);
        file.fileType = mimeType(file.fileName);
        files_.push_back(file);
    }

    events_.status("Waiting for " + target_.alias + " to accept…");
    std::string sessionId, outcome;
    std::map<std::string, std::string> tokens;
    if (!prepare(sessionId, tokens, outcome))
    {
        events_.finished(false, outcome);
        return;
    }
    if (sessionId.empty())
    {
        // 204: the receiver needs nothing more (a text message, or files it already has).
        events_.finished(true, paths_.empty() ? "Message delivered." : "Nothing left to send.");
        return;
    }

    uint64_t total = 0;
    for (const FileMeta& file : files_)
        total += tokens.count(file.id) ? file.size : 0;
    uint64_t sent   = 0;
    size_t index    = 0;
    auto lastReport = std::chrono::steady_clock::now();
    events_.progress(0, total);
    for (size_t i = 0; i < files_.size(); i++)
    {
        const FileMeta& file = files_[i];
        const auto token     = tokens.find(file.id);
        if (token == tokens.end())
            continue; // the receiver skipped it
        index++;
        events_.status("Sending " + file.fileName + " (" + std::to_string(index) + "/" + std::to_string(tokens.size()) + ")");
        FILE* source = std::fopen(paths_[i].c_str(), "rb");
        if (!source)
        {
            cancelRemote(sessionId);
            events_.finished(false, "Can't read \"" + paths_[i] + "\".");
            return;
        }
        std::vector<char> readBuffer(512 * 1024);
        std::setvbuf(source, readBuffer.data(), _IOFBF, readBuffer.size());
        const std::string path = "/api/localsend/v2/upload?sessionId=" + urlEncode(sessionId) + "&fileId=" + urlEncode(file.id) +
            "&token=" + urlEncode(token->second);
        http::Target target { target_.ip, target_.port, target_.https, target_.https ? target_.fingerprint : "" };
        const auto response = http::upload(
            identity_, target, path, file.size,
            [source](char* out, size_t length) { return long(std::fread(out, 1, length, source)); },
            [&](uint64_t piece) {
                sent += piece;
                const auto now = std::chrono::steady_clock::now();
                if (now - lastReport > std::chrono::milliseconds(100))
                {
                    lastReport = now;
                    events_.progress(sent, total);
                }
            },
            &cancel_);
        std::fclose(source);
        if (cancel_.cancelled())
        {
            cancelRemote(sessionId);
            events_.finished(false, "Cancelled.");
            return;
        }
        if (response.status != 200)
        {
            cancelRemote(sessionId);
            events_.finished(false, "Sending " + file.fileName + " failed: " +
                    (response.status ? "the receiver answered " + std::to_string(response.status) : response.error) + ".");
            return;
        }
    }
    events_.progress(total, total);
    events_.finished(true, "Sent " + std::to_string(index) + (index == 1 ? " file" : " files") + " to " + target_.alias + ".");
}

bool SendJob::prepare(std::string& sessionId, std::map<std::string, std::string>& tokens, std::string& outcome)
{
    nlohmann::json files = nlohmann::json::object();
    for (const FileMeta& file : files_)
        files[file.id] = fileJson(file);
    const std::string body = nlohmann::json { { "info", deviceJson(self(identity_), true) }, { "files", files } }.dump();
    http::Target target { target_.ip, target_.port, target_.https, target_.https ? target_.fingerprint : "" };

    std::string pin;
    for (;;)
    {
        const std::string path = "/api/localsend/v2/prepare-upload" + (pin.empty() ? "" : "?pin=" + urlEncode(pin));
        const auto response    = http::request(identity_, target, "POST", path, body, ANSWER_LIMIT, &cancel_);
        if (cancel_.cancelled())
        {
            outcome = "Cancelled.";
            return false;
        }
        switch (response.status)
        {
            case 200:
            {
                const auto json = nlohmann::json::parse(response.body, nullptr, false);
                if (!json.is_object() || !json.contains("sessionId") || !json["sessionId"].is_string() ||
                    !json.contains("files") || !json["files"].is_object())
                {
                    outcome = target_.alias + " sent an answer LocalSend doesn't understand.";
                    return false;
                }
                sessionId = json["sessionId"].get<std::string>();
                for (const auto& item : json["files"].items())
                    if (item.value().is_string())
                        tokens[item.key()] = item.value().get<std::string>();
                return true;
            }
            case 204: return true;
            case 401:
            {
                // Ask the user, then wait for the answer (or a cancel).
                auto reply = std::make_shared<PinReply>();
                {
                    std::lock_guard<std::mutex> guard(pinLock_);
                    pinReply_ = reply;
                }
                // The callback keeps the reply alive, so it may come after this job is gone.
                events_.askPin(!pin.empty(), [reply](std::string given) {
                    std::lock_guard<std::mutex> guard(reply->lock);
                    reply->pin      = std::move(given);
                    reply->answered = true;
                    reply->changed.notify_all();
                });
                std::string answer;
                {
                    std::unique_lock<std::mutex> guard(reply->lock);
                    reply->changed.wait(guard, [&] { return reply->answered || cancel_.cancelled(); });
                    answer = reply->pin;
                }
                {
                    std::lock_guard<std::mutex> guard(pinLock_);
                    pinReply_.reset();
                }
                if (cancel_.cancelled() || answer.empty())
                {
                    outcome = "Cancelled.";
                    return false;
                }
                pin = answer;
                events_.status("Waiting for " + target_.alias + " to accept…");
                continue;
            }
            case 403: outcome = target_.alias + " declined."; return false;
            case 409: outcome = target_.alias + " is busy with another transfer."; return false;
            case 429: outcome = "Too many attempts; try again later."; return false;
            case 0: outcome = "Couldn't reach " + target_.alias + ": " + response.error + "."; return false;
            default: outcome = target_.alias + " answered " + std::to_string(response.status) + "."; return false;
        }
    }
}

void SendJob::cancelRemote(const std::string& sessionId)
{
    http::Target target { target_.ip, target_.port, target_.https, target_.https ? target_.fingerprint : "" };
    http::request(identity_, target, "POST", "/api/localsend/v2/cancel?sessionId=" + urlEncode(sessionId), "", 3000);
}

} // namespace ls
