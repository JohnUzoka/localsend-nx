#include "ui/app.hpp"

#include <sys/stat.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include "core/util.hpp"

namespace ls::ui
{

namespace
{
    constexpr float FOOTER = 48;

    const char* buttonGlyph(Button b)
    {
        switch (b)
        {
            case Button::A: return "A";
            case Button::B: return "B";
            case Button::X: return "X";
            case Button::Y: return "Y";
            case Button::L: return "L";
            case Button::R: return "R";
            case Button::Plus: return "+";
            case Button::Minus: return "−";
            default: return "";
        }
    }

    std::string countFiles(size_t count) { return std::to_string(count) + (count == 1 ? " file" : " files"); }
} // namespace

App& App::get()
{
    static App app;
    return app;
}

void App::post(std::function<void()> task)
{
    std::lock_guard<std::mutex> guard(tasksLock_);
    tasks_.push_back(std::move(task));
}

void App::push(std::unique_ptr<Page> page) { incoming_.push_back(std::move(page)); }

void App::toast(const std::string& text)
{
    toast_      = text;
    toastUntil_ = SDL_GetTicks() + 3500;
}

std::string App::shortId() const
{
    const size_t dot = localIp_.rfind('.');
    return dot == std::string::npos ? "" : "#" + localIp_.substr(dot + 1);
}

void App::setSelection(std::vector<std::string> files)
{
    selection_      = std::move(files);
    selectionBytes_ = 0;
    for (const std::string& path : selection_)
    {
        struct stat info;
        if (::stat(path.c_str(), &info) == 0)
            selectionBytes_ += uint64_t(info.st_size);
    }
    if (!selection_.empty())
        message.clear();
}

int App::run()
{
    applyTheme();
    std::string error;
    if (!ui_.init(error))
    {
        log("ui: %s", error.c_str());
        return 1;
    }
    start();
    pages_.push_back(mainPage());

    while (running_)
    {
        std::vector<Button> pressed;
        if (!ui_.poll(pressed))
            break;
        std::deque<std::function<void()>> tasks;
        {
            std::lock_guard<std::mutex> guard(tasksLock_);
            tasks.swap(tasks_);
        }
        for (auto& task : tasks)
            task();

        Page* top = pages_.back().get();
        for (Button b : pressed)
        {
            if (top->handle(ui_, b))
                continue;
            switch (b)
            {
                case Button::Up:
                case Button::Down:
                case Button::Left:
                case Button::Right: ui_.move(b, ui_.focusedGroup()); break;
                case Button::A: ui_.activateFocused(); break;
                case Button::B:
                    if (pages_.size() > 1)
                        top->closed = true;
                    break;
                case Button::Plus:
                    if (pages_.size() == 1)
                        running_ = false;
                    break;
                default: break;
            }
        }

        ui_.beginFrame();
        ui_.gfx.beginFrame();
        // Pages under an overlay are drawn but can't be focused.
        size_t first = pages_.size() - 1;
        while (first > 0 && pages_[first]->overlay())
            first--;
        for (size_t i = first; i < pages_.size(); i++)
        {
            if (i + 1 < pages_.size())
            {
                pages_[i]->draw(ui_);
                ui_.beginFrame();
                ui_.gfx.fillRect({ 0, 0, Gfx::WIDTH, Gfx::HEIGHT }, palette::scrim);
            }
            else
                pages_[i]->draw(ui_);
        }
        if (!toast_.empty() && SDL_GetTicks() < toastUntil_)
        {
            const float width = std::min(1000.0f, ui_.gfx.textWidth(toast_, 18) + 48);
            const Rect box { (Gfx::WIDTH - width) / 2, Gfx::HEIGHT - FOOTER - 72, width, 48 };
            ui_.gfx.fillRound(box, 24, palette::cardHigh);
            ui_.gfx.text(toast_, box.x + box.w / 2, box.y + 12, 18, palette::text, Align::Center, false, box.w - 32);
        }
        drawFooter(pages_.back()->hints());
        ui_.endFrame(1);
        ui_.gfx.endFrame();

        // Closed pages go and new ones come in between frames; each page gets its focus back.
        while (pages_.size() > 1 && pages_.back()->closed)
        {
            if (pages_.back().get() == askPage_)
                askPage_ = nullptr;
            pages_.pop_back();
            ui_.setFocus(pages_.back()->savedFocus);
        }
        for (auto& page : incoming_)
        {
            pages_.back()->savedFocus = ui_.focus();
            pages_.push_back(std::move(page));
            ui_.setFocus("");
        }
        incoming_.clear();
    }
    shutdown();
    ui_.shutdown();
    return 0;
}

void App::drawFooter(const std::vector<Hint>& hints)
{
    Gfx& g = ui_.gfx;
    g.fillRect({ 0, Gfx::HEIGHT - FOOTER, Gfx::WIDTH, FOOTER }, palette::rail);
    g.fillRect({ 0, Gfx::HEIGHT - FOOTER, Gfx::WIDTH, 1 }, palette::cardHigh);
    float x = Gfx::WIDTH - 32;
    for (auto it = hints.rbegin(); it != hints.rend(); ++it)
    {
        const float labelWidth = g.textWidth(it->label, 18);
        x -= labelWidth;
        g.text(it->label, x, Gfx::HEIGHT - FOOTER + 12, 18, palette::text);
        x -= 34;
        g.fillCircle(x + 13, Gfx::HEIGHT - FOOTER / 2, 13, palette::text);
        g.text(buttonGlyph(it->button), x + 13, Gfx::HEIGHT - FOOTER + 13, 16, palette::background, Align::Center, true);
        x -= 28;
    }
    if (!ready_ && setupProblem_.empty())
        g.text("Setting up encryption…", 32, Gfx::HEIGHT - FOOTER + 12, 18, palette::muted);
}

void App::start()
{
    std::string error;
    if (!setWebCertificates(resourceDir() + "certs/cacert.pem", error))
        log("updates: %s", error.c_str());
    if (settings().checkUpdates)
        checkForUpdates(true);
    setup_ = std::thread([this] {
        std::string error;
        const bool ok = identity_.loadOrCreate(dataDir(), error);
        post([this, ok, error] {
            if (!ok)
            {
                setupProblem_ = "Encryption could not be set up: " + error;
                return;
            }
            ready_ = true;
            startNetwork();
        });
    });
}

void App::shutdown()
{
    stopUpdate_ = true;
    if (updateThread_.joinable())
        updateThread_.join();
    if (setup_.joinable())
        setup_.join();
    pages_.clear(); // a send in progress stops here
    server_.reset();
    discovery_.reset();
}

void App::applyTheme()
{
    const std::string theme = settings().theme;
    palette::apply(theme == "dark" || (theme != "light" && palette::systemIsDark()));
}

void App::checkForUpdates(bool quiet)
{
    if (update_.state == Update::State::Checking || update_.state == Update::State::Downloading ||
        update_.state == Update::State::Installed)
        return;
    if (updateThread_.joinable())
        updateThread_.join();
    update_.state = Update::State::Checking;
    updateThread_ = std::thread([this, quiet] {
        update::Release release;
        std::string error;
        const bool found = update::latest(release, error);
        post([this, quiet, found, release, error] {
            update_.release = release;
            update_.message = error;
            if (!found)
                update_.state = Update::State::Failed;
            else if (update::compareVersions(release.tag, LOCALSEND_SWITCH_VERSION) > 0)
            {
                update_.state = Update::State::Available;
                toast("LocalSend " + release.tag + " is available: Settings › Updates.");
            }
            else
                update_.state = Update::State::UpToDate;
            if (!quiet && update_.state == Update::State::UpToDate)
                toast("LocalSend is up to date.");
        });
    });
}

void App::installUpdate()
{
    if (update_.state != Update::State::Available || selfPath_.empty())
        return;
    if (updateThread_.joinable())
        updateThread_.join();
    update_.state = Update::State::Downloading;
    updateDone_   = 0;
    updateTotal_  = update_.release.size;
    setBusy(true);
    updateThread_ = std::thread([this, release = update_.release] {
        std::string error;
        const bool ok = update::download(release, selfPath_ + ".download", [this](uint64_t done, uint64_t total) {
            updateDone_  = done;
            updateTotal_ = total;
            return !stopUpdate_.load();
        }, error);
        post([this, ok, error] { finishUpdate(ok, error); });
    });
}

void App::finishUpdate(bool ok, const std::string& error)
{
    setBusy(false);
    const std::string fresh = selfPath_ + ".download", old = selfPath_ + ".old";
    std::string problem     = error;
    if (ok)
    {
        // The running .nro stays open while its romfs is mounted, and the console won't rename an open file. The
        // fonts and certificates are already in memory, so the romfs can go for the swap. FAT can't rename over a
        // file: the old one moves aside first.
#ifdef __SWITCH__
        romfsExit();
#endif
        std::remove(old.c_str());
        if (std::rename(selfPath_.c_str(), old.c_str()) != 0)
            problem = "Couldn't move the old version aside.";
        else if (std::rename(fresh.c_str(), selfPath_.c_str()) != 0)
        {
            problem = "Couldn't put the new version in place.";
            std::rename(old.c_str(), selfPath_.c_str());
        }
        else
            std::remove(old.c_str());
#ifdef __SWITCH__
        romfsInit();
#endif
    }
    if (!problem.empty())
    {
        std::remove(fresh.c_str());
        update_.state   = Update::State::Failed;
        update_.message = problem;
        return;
    }
    update_.state = Update::State::Installed;
}

void App::restart()
{
#ifdef __SWITCH__
    // The homebrew loader starts this path next; without one (an installed forwarder), start it again by hand.
    if (envHasNextLoad())
        envSetNextLoad(selfPath_.c_str(), selfPath_.c_str());
#endif
    running_ = false;
}

void App::restartNetwork()
{
    if (!ready_)
        return;
    // The server reports registrations to discovery: it goes first.
    server_.reset();
    discovery_.reset();
    receive_ = Receive();
    startNetwork();
}

void App::startNetwork()
{
    localIp_   = localIp();
    discovery_ = std::make_unique<Discovery>(identity_);

    ServerEvents events;
    events.askAccept = [this](const Device& sender, const std::vector<FileMeta>& files, std::function<void(bool)> answer) {
        post([this, sender, files, answer] {
            if (askPage_)
            {
                answer(false);
                return;
            }
            auto page = acceptDialog(sender, files, answer);
            askPage_  = page.get();
            push(std::move(page));
        });
    };
    events.askWithdrawn = [this] {
        post([this] {
            if (askPage_)
            {
                askPage_->closed = true;
                toast("The sender withdrew the request.");
            }
        });
    };
    events.message = [this](const Device& sender, const std::string& text) {
        post([this, sender, text] { push(messageDialog(sender.alias + " sent a message", text)); });
    };
    events.receiveStarted = [this](const Device& sender, size_t files, uint64_t bytes) {
        post([this, sender, files, bytes] {
            receive_        = Receive();
            receive_.active = true;
            receive_.sender = sender;
            receive_.files  = files;
            receive_.total  = bytes;
            setBusy(true);
            push(receivePage());
        });
    };
    events.receiveProgress = [this](uint64_t received, uint64_t total) {
        post([this, received, total] {
            receive_.received = received;
            receive_.total    = total;
        });
    };
    events.receiveFinished = [this](const std::vector<std::string>& saved, const std::string& problem) {
        post([this, saved, problem] {
            if (receive_.active)
                setBusy(false);
            receive_.active   = false;
            receive_.finished = true;
            if (problem.empty())
                receive_.result = "Received " + countFiles(saved.size()) + ", saved in " + settings().saveDir + ".";
            else
                receive_.result = problem + (saved.empty() ? "" : " " + countFiles(saved.size()) + " saved in " + settings().saveDir + ".");
        });
    };

    server_ = std::make_unique<Server>(identity_, *discovery_, std::move(events));
    server_->start();
    discovery_->start();
    discovery_->announce();
}

std::string App::networkProblem() const
{
    if (!setupProblem_.empty())
        return setupProblem_;
    if (!ready_)
        return "";
    if (localIp_.empty())
        return "Not connected to a network.";
    if (!server_->error().empty())
        return server_->error();
    return discovery_->problem();
}

void App::cancelReceive()
{
    if (server_)
        server_->cancelReceive();
}

void App::setBusy(bool busy)
{
    busy_ += busy ? 1 : -1;
#ifdef __SWITCH__
    appletSetMediaPlaybackState(busy_ > 0);
    appletSetAutoSleepDisabled(busy_ > 0);
#endif
}

} // namespace ls::ui
