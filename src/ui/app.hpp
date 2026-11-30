#pragma once

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/discovery.hpp"
#include "core/sender.hpp"
#include "core/server.hpp"
#include "core/update.hpp"
#include "ui/ui.hpp"

namespace ls::ui
{

// Everything the screens show, owned by the UI thread. Network threads report through post().
class App
{
  public:
    static App& get();

    int run();
    // Runs `task` on the UI thread at the start of the next frame (from any thread).
    void post(std::function<void()> task);
    void push(std::unique_ptr<Page> page);
    void toast(const std::string& text);

    Ui& ui() { return ui_; }
    bool ready() const { return ready_; }
    Identity& identity() { return identity_; }
    Discovery& discovery() { return *discovery_; }
    const std::string& localAddress() const { return localIp_; }
    // "#137": the last part of this device's address, as LocalSend shows it.
    std::string shortId() const;
    std::string networkProblem() const;
    // Starts receiving and discovery again (new port, encryption turned on or off).
    void restartNetwork();
    // Keeps the console from dimming or sleeping while transfers run.
    void setBusy(bool busy);

    struct Receive
    {
        bool active = false;
        Device sender;
        size_t files      = 0;
        uint64_t received = 0;
        uint64_t total    = 0;
        bool finished     = false;
        std::string result;
    };
    const Receive& receive() const { return receive_; }
    void cancelReceive();

    // What the Send tab sends: files, or a text message.
    const std::vector<std::string>& selection() const { return selection_; }
    uint64_t selectionBytes() const { return selectionBytes_; }
    void setSelection(std::vector<std::string> files);
    std::string message;

    // Dark or light colours from settings().theme.
    void applyTheme();

    // This app's updates from GitHub.
    struct Update
    {
        enum class State
        {
            Idle,
            Checking,
            UpToDate,
            Available,
            Failed,
            Downloading,
            Installed,
        } state = State::Idle;
        update::Release release;
        std::string message; // why it failed
    };
    const Update& update() const { return update_; }
    // Bytes of the update downloaded so far, and its size.
    uint64_t updateDone() const { return updateDone_; }
    uint64_t updateTotal() const { return updateTotal_; }
    void checkForUpdates(bool quiet);
    // Downloads the available release and puts it in place of the running .nro.
    void installUpdate();
    // Whether this copy can replace itself: the Switch build, started from an .nro on the SD card.
    bool canInstallUpdate() const { return !selfPath_.empty(); }
    void setSelfPath(const std::string& path) { selfPath_ = path; }
    // Leaves, and has the homebrew loader start the new .nro when it can.
    void restart();
    void quit() { running_ = false; }

  private:
    App() = default;
    void start();
    void startNetwork();
    void shutdown();
    void drawFooter(const std::vector<Hint>& hints);
    void finishUpdate(bool ok, const std::string& error);

    Ui ui_;
    std::vector<std::unique_ptr<Page>> pages_;
    std::vector<std::unique_ptr<Page>> incoming_;
    std::mutex tasksLock_;
    std::deque<std::function<void()>> tasks_;
    std::string toast_;
    Uint32 toastUntil_ = 0;

    std::thread setup_;
    bool ready_ = false;
    std::string setupProblem_;
    std::string localIp_;
    Identity identity_;
    std::unique_ptr<Discovery> discovery_;
    std::unique_ptr<Server> server_;
    Receive receive_;
    Page* askPage_ = nullptr;
    int busy_      = 0;
    std::vector<std::string> selection_;
    uint64_t selectionBytes_ = 0;

    bool running_ = true;
    std::string selfPath_;
    Update update_;
    std::thread updateThread_;
    std::atomic<bool> stopUpdate_ { false };
    std::atomic<uint64_t> updateDone_ { 0 }, updateTotal_ { 0 };
};

// Pages (pages.cpp)
std::unique_ptr<Page> mainPage();
std::unique_ptr<Page> pickerPage(const std::string& folder);
// Browses folders from `start`; `choose` gets the one the user picks.
std::unique_ptr<Page> folderPage(const std::string& start, std::function<void(const std::string&)> choose);
std::unique_ptr<Page> sendPage(const Device& target, std::vector<std::string> files, std::string text);
std::unique_ptr<Page> receivePage();
// `answer` is called once, with the user's choice.
std::unique_ptr<Page> acceptDialog(const Device& sender, std::vector<FileMeta> files, std::function<void(bool)> answer);
std::unique_ptr<Page> messageDialog(const std::string& title, const std::string& text);
std::unique_ptr<Page> updatePage();

} // namespace ls::ui
