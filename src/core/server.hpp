#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/http.hpp"
#include "core/protocol.hpp"

namespace ls
{

class Discovery;

// What the server tells the UI. Every callback runs on a network thread.
struct ServerEvents
{
    // A device asks to send `files`; call `answer` once (from any thread) to accept or decline.
    std::function<void(const Device& sender, const std::vector<FileMeta>& files, std::function<void(bool)> answer)> askAccept;
    // The sender gave up while the question was open.
    std::function<void()> askWithdrawn;
    // A text message.
    std::function<void(const Device& sender, const std::string& text)> message;
    std::function<void(const Device& sender, size_t files, uint64_t bytes)> receiveStarted;
    std::function<void(uint64_t received, uint64_t total)> receiveProgress;
    // `saved`: paths of the files that arrived complete. `problem` is empty when all of them did.
    std::function<void(const std::vector<std::string>& saved, const std::string& problem)> receiveFinished;
};

// The receiving side: the protocol's HTTP(S) server.
class Server
{
  public:
    Server(Identity& identity, Discovery& discovery, ServerEvents events);
    ~Server();

    // Listens on settings().port, over HTTPS when settings().https. False (see error()) when it can't.
    bool start();
    void stop();
    std::string error();

    // Stops the transfer being received.
    void cancelReceive();

  private:
    struct Session;

    void acceptLoop();
    void handle(int fd, std::string ip);
    void onRegister(Conn& conn, const std::string& body);
    void onPrepareUpload(Conn& conn, const std::map<std::string, std::string>& query, const std::string& body);
    void onUpload(Conn& conn, const std::map<std::string, std::string>& query, http::Body& body);
    void onCancel(Conn& conn, const std::map<std::string, std::string>& query);
    // Ends the session once every file is done (or at once with `problem`).
    void finishIfDone(const std::shared_ptr<Session>& session, const std::string& problem = "");
    void checkStalled();

    Identity& identity_;
    Discovery& discovery_;
    ServerEvents events_;

    std::atomic<bool> running_ { false };
    int socket_ = -1;
    std::thread acceptor_;
    // One thread per connection, joined once done (by the acceptor) or by stop(). Only the acceptor touches the
    // list while it runs.
    struct Worker
    {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::vector<Worker> workers_;
    std::mutex lock_;
    std::string error_;

    std::set<Conn*> active_; // every open connection, aborted by stop()
    // Only one transfer at a time, as in the official app.
    bool pending_ = false; // a prepare-upload is waiting for the user
    std::shared_ptr<Session> session_;
};

} // namespace ls
