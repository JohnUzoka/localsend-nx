#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>

#include "core/util.hpp"
#include "ui/app.hpp"

namespace ls::ui
{

namespace
{
    namespace p = palette;

    constexpr float RAIL    = 200;
    constexpr float BOTTOM  = Gfx::HEIGHT - 48; // above the footer
    constexpr float PADDING = 32;

    // --- Widgets ---------------------------------------------------------------------------------------------------

    enum class Style
    {
        Filled,
        Tonal,
        Outlined,
    };

    bool button(Ui& ui, const std::string& id, const Rect& r, const std::string& label, Style style, uint16_t glyph = 0)
    {
        Gfx& g             = ui.gfx;
        const bool clicked = ui.item(id, r);
        const bool focused = ui.focused(id);
        if (style == Style::Filled)
            g.fillRound(r, r.h / 2, p::primary);
        else if (style == Style::Tonal)
            g.fillRound(r, r.h / 2, focused ? p::cardHigh : p::secondaryContainer);
        else
        {
            if (focused)
                g.fillRound(r, r.h / 2, p::cardHigh);
            g.strokeRound(r, r.h / 2, 1.5f, p::outline);
        }
        const Color fg     = style == Style::Filled ? p::onPrimary : p::text;
        const float width  = g.textWidth(label, 18, true) + (glyph ? 30 : 0);
        float x            = r.x + (r.w - width) / 2;
        if (glyph)
        {
            g.icon(glyph, x + 11, r.y + r.h / 2, 22, fg);
            x += 30;
        }
        g.text(label, x, r.y + (r.h - g.lineHeight(18)) / 2, 18, fg, Align::Left, true);
        if (focused)
            ui.focusRing(r, r.h / 2);
        return clicked;
    }

    bool iconButton(Ui& ui, const std::string& id, float cx, float cy, uint16_t glyph)
    {
        const Rect r { cx - 24, cy - 24, 48, 48 };
        const bool clicked = ui.item(id, r);
        ui.gfx.fillCircle(cx, cy, 24, ui.focused(id) ? p::cardHigh : p::card);
        ui.gfx.icon(glyph, cx, cy, 26, p::text);
        if (ui.focused(id))
            ui.focusRing(r, 24);
        return clicked;
    }

    float chip(Gfx& g, float x, float y, const std::string& text)
    {
        const float w = g.textWidth(text, 16) + 24;
        g.strokeRound({ x, y, w, 30 }, 8, 1.5f, p::outline); // outlined, so it shows on any card colour
        g.text(text, x + 12, y + 4, 16, p::muted);
        return w;
    }

    void sectionTitle(Gfx& g, float x, float y, const std::string& text) { g.text(text, x, y, 22, p::text, Align::Left, true); }

    void toggle(Gfx& g, float x, float y, bool on)
    {
        const Rect track { x, y, 52, 32 };
        if (on)
            g.fillRound(track, 16, p::primary);
        else
        {
            g.fillRound(track, 16, p::cardHigh);
            g.strokeRound(track, 16, 2, p::outline);
        }
        g.fillCircle(on ? x + 36 : x + 16, y + 16, on ? 12 : 8, on ? p::onPrimary : p::outline);
    }

    void progressBar(Gfx& g, const Rect& r, float fraction)
    {
        fraction = std::max(0.0f, std::min(1.0f, fraction));
        g.fillRound(r, r.h / 2, p::cardHigh);
        if (fraction > 0)
            g.fillRound({ r.x, r.y, std::max(r.h, r.w * fraction), r.h }, r.h / 2, p::primary);
    }

    uint16_t deviceIcon(const Device& d)
    {
        if (d.deviceType == "mobile")
            return icon::mobile;
        if (d.deviceType == "web")
            return icon::web;
        if (d.deviceType == "headless")
            return icon::headless;
        if (d.deviceType == "server")
            return icon::server;
        return icon::desktop;
    }

    std::string shortIdOf(const std::string& ip)
    {
        const size_t dot = ip.rfind('.');
        return dot == std::string::npos ? ip : "#" + ip.substr(dot + 1);
    }

    std::string countFiles(size_t n) { return std::to_string(n) + (n == 1 ? " file" : " files"); }

    std::string albumFolder() { return settings().albumDir; }

    std::string& browseFolder()
    {
#ifdef __SWITCH__
        static std::string folder = "sdmc:/";
#else
        static std::string folder = albumFolder();
#endif
        return folder;
    }

    void editSetting(const std::string& title, const std::string& current, size_t length, bool numbers,
        const std::function<void(Settings&, const std::string&)>& apply, bool restart = false)
    {
        std::string value;
        if (!askText(title, current, length, value, numbers))
            return;
        Settings s = settings();
        apply(s, value);
        updateSettings(s);
        if (restart)
            App::get().restartNetwork();
        else if (App::get().ready())
            App::get().discovery().announce();
    }

    // --- Main page: the rail and the Receive, Send and Settings tabs -----------------------------------------------

    class MainPage : public Page
    {
      public:
        void draw(Ui& ui) override
        {
            Gfx& g = ui.gfx;
            g.fillRect({ 0, 0, RAIL, BOTTOM }, p::rail);
            g.logo(RAIL / 2, 62, 30, ui.time() * 8, p::primary);
            g.text("LocalSend", RAIL / 2, 104, 20, p::text, Align::Center, true);

            ui.group(0);
            static const char* names[] = { "Receive", "Send", "Settings" };
            static const uint16_t glyphs[] = { icon::receive, icon::send, icon::settings };
            bool enter = false;
            for (int i = 0; i < 3; i++)
            {
                const Rect r { 16, 168 + float(i) * 72, RAIL - 32, 56 };
                const std::string id = "rail." + std::to_string(i);
                if (ui.item(id, r))
                    enter = true;
                if (ui.focused(id))
                    tab = i;
                if (tab == i)
                    g.fillRound(r, 28, p::secondaryContainer);
                g.icon(glyphs[i], r.x + 32, r.y + r.h / 2, 26, tab == i ? p::primary : p::muted);
                g.text(names[i], r.x + 58, r.y + 15, 19, tab == i ? p::text : p::muted, Align::Left, tab == i);
                if (i == 2 && App::get().update().state == App::Update::State::Available)
                    g.fillCircle(r.x + 44, r.y + 16, 5, p::error); // an update is waiting
                if (ui.focused(id))
                    ui.focusRing(r, 28);
            }

            ui.group(1);
            if (tab == 0)
                drawReceive(ui);
            else if (tab == 1)
                drawSend(ui);
            else
                drawSettings(ui);

            if (ui.focusedGroup() == 1)
                lastContent[tab] = ui.focus();
            if (enter)
                enterContent(ui);
        }

        bool handle(Ui& ui, Button b) override
        {
            const int group = ui.focusedGroup();
            switch (b)
            {
                case Button::L:
                case Button::R:
                    tab = (tab + (b == Button::R ? 1 : 2)) % 3;
                    ui.setFocus("rail." + std::to_string(tab));
                    return true;
                case Button::Left:
                    if (group == 1 && !ui.move(b, 1))
                        ui.setFocus("rail." + std::to_string(tab));
                    return true;
                case Button::Right:
                    if (group == 0)
                        enterContent(ui);
                    else
                        ui.move(b, 1);
                    return true;
                case Button::Up:
                case Button::Down: ui.move(b, std::max(group, 0)); return true;
                case Button::Y:
                    if (tab == 1)
                        search(true);
                    return tab == 1;
                default: return false;
            }
        }

        std::vector<Hint> hints() const override
        {
            if (tab == 1)
                return { { Button::Y, "Scan network" }, { Button::A, "OK" }, { Button::Plus, "Exit" } };
            return { { Button::L, "" }, { Button::R, "Switch tab" }, { Button::A, "OK" }, { Button::Plus, "Exit" } };
        }

      private:
        void enterContent(Ui& ui)
        {
            if (lastContent[tab].empty() || (ui.setFocus(lastContent[tab]), ui.focusedGroup() != 1))
                ui.focusFirst(1);
        }

        static void search(bool scan)
        {
            App& app = App::get();
            if (!app.ready())
                return;
            app.discovery().clear();
            app.discovery().announce();
            if (scan)
                app.discovery().scan();
        }

        void drawReceive(Ui& ui)
        {
            Gfx& g          = ui.gfx;
            App& app        = App::get();
            const Settings s = settings();
            const float cx  = RAIL + (Gfx::WIDTH - RAIL) / 2;
            g.logo(cx, 200, 112, ui.time() * 10, p::primary);
            g.text(s.alias, cx, 336, 44, p::text, Align::Center, true, 900);

            std::vector<std::string> chips;
            if (!app.shortId().empty())
                chips.push_back(app.shortId());
            chips.push_back(s.https ? "Encrypted" : "Not encrypted");
            if (s.port != DEFAULT_PORT)
                chips.push_back("Port " + std::to_string(s.port));
            float total = 0;
            for (const auto& c : chips)
                total += g.textWidth(c, 16) + 24 + 8;
            float x = cx - (total - 8) / 2;
            for (const auto& c : chips)
                x += chip(g, x, 408, c) + 8;

            g.text("Quick Save", cx, 466, 18, p::muted, Align::Center);
            const Rect off { cx - 124, 498, 120, 44 }, on { cx + 4, 498, 120, 44 };
            for (const auto& [r, value, id] : { std::tuple { off, false, "quick.off" }, std::tuple { on, true, "quick.on" } })
            {
                const bool chosen = s.autoAccept == value;
                if (ui.item(id, r) && !chosen)
                {
                    Settings changed   = s;
                    changed.autoAccept = value;
                    updateSettings(changed);
                }
                g.fillRound(r, 22, chosen ? p::secondaryContainer : p::card);
                g.strokeRound(r, 22, 1.5f, p::outline);
                const std::string label = value ? "On" : "Off";
                const float w           = g.textWidth(label, 18, true) + (chosen ? 28 : 0);
                float lx                = r.x + (r.w - w) / 2;
                if (chosen)
                {
                    g.icon(icon::check, lx + 10, r.y + 22, 20, p::text);
                    lx += 28;
                }
                g.text(label, lx, r.y + 10, 18, p::text, Align::Left, true);
                if (ui.focused(id))
                    ui.focusRing(r, 22);
            }

            std::string note = app.networkProblem();
            Color color      = p::error;
            if (note.empty())
            {
                color = p::muted;
                if (!app.ready())
                    note = "Setting up encryption; the first start takes a few seconds…";
                else if (!app.receive().result.empty())
                    note = app.receive().result;
                else
                    note = "Open LocalSend on your phone or computer and pick " + s.alias + ".";
            }
            float y = 572;
            for (const auto& line : g.wrap(note, 18, 860, 3))
            {
                g.text(line, cx, y, 18, color, Align::Center);
                y += g.lineHeight(18);
            }
        }

        void drawSend(Ui& ui)
        {
            Gfx& g         = ui.gfx;
            App& app       = App::get();
            const float x0 = RAIL + PADDING, w = Gfx::WIDTH - x0 - 40;

            sectionTitle(g, x0, 24, "Selection");
            static const char* names[] = { "File", "Media", "Text" };
            static const uint16_t glyphs[] = { icon::file, icon::media, icon::text };
            for (int i = 0; i < 3; i++)
            {
                const Rect r { x0 + float(i) * 152, 64, 136, 112 };
                const std::string id = std::string("pick.") + names[i];
                const bool clicked   = ui.item(id, r);
                g.fillRound(r, 16, ui.focused(id) ? p::cardHigh : p::card);
                g.icon(glyphs[i], r.x + r.w / 2, r.y + 44, 40, p::primary);
                g.text(names[i], r.x + r.w / 2, r.y + 76, 18, p::text, Align::Center);
                if (ui.focused(id))
                    ui.focusRing(r, 16);
                if (!clicked)
                    continue;
                if (i == 0)
                    app.push(pickerPage(browseFolder()));
                else if (i == 1)
                    app.push(pickerPage(albumFolder()));
                else
                {
                    std::string text;
                    if (askText("Message", app.message, 255, text) && !text.empty())
                    {
                        app.setSelection({});
                        app.message = text;
                    }
                }
            }

            // What will be sent.
            const Rect summary { x0 + 3 * 152, 64, w - 3 * 152, 112 };
            g.fillRound(summary, 16, p::card);
            if (!app.message.empty() || !app.selection().empty())
            {
                const bool isText = !app.message.empty();
                g.icon(isText ? icon::text : icon::file, summary.x + 36, summary.y + 36, 30, p::primary);
                const std::string title = isText ? "Message" : countFiles(app.selection().size()) + "  ·  " + formatBytes(app.selectionBytes());
                g.text(title, summary.x + 64, summary.y + 20, 19, p::text, Align::Left, true, summary.w - 200);
                std::string detail = isText ? app.message : "";
                for (size_t i = 0; !isText && i < app.selection().size(); i++)
                    detail += (i ? ", " : "") + baseName(app.selection()[i]);
                g.text(detail, summary.x + 64, summary.y + 56, 17, p::muted, Align::Left, false, summary.w - 200);
                if (button(ui, "send.clear", { summary.x + summary.w - 124, summary.y + 34, 108, 44 }, "Clear", Style::Outlined))
                {
                    app.setSelection({});
                    app.message.clear();
                }
            }
            else
            {
                g.text("Nothing selected", summary.x + 28, summary.y + 26, 19, p::text, Align::Left, true);
                g.text("Pick files or write a message, then a device.", summary.x + 28, summary.y + 60, 17, p::muted);
            }

            // Nearby devices
            sectionTitle(g, x0, 204, "Nearby devices");
            if (app.ready() && app.discovery().scanning())
                g.text("Scanning the network…", x0 + g.textWidth("Nearby devices", 22, true) + 20, 207, 17, p::muted);
            if (iconButton(ui, "send.scan", x0 + w - 24, 216, icon::scan))
                search(true);
            if (iconButton(ui, "send.refresh", x0 + w - 84, 216, icon::refresh))
                search(false);

            const Rect view { x0 - 8, 252, w + 16, BOTTOM - 252 };
            const std::vector<Device> devices = app.ready() ? app.discovery().devices() : std::vector<Device> {};
            if (devices.empty())
            {
                g.text(app.ready() ? "No devices found" : "Starting…", view.x + view.w / 2, 330, 22, p::text, Align::Center, true);
                float y = 372;
                for (const auto& line : g.wrap("Open LocalSend on the other device, on the same network. Not showing up? "
                                               "Press Y to scan the network.",
                         18, 700))
                {
                    g.text(line, view.x + view.w / 2, y, 18, p::muted, Align::Center);
                    y += g.lineHeight(18);
                }
                return;
            }
            scroll -= ui.drag(view);
            g.clip(view);
            ui.scrollRegion(1);
            for (size_t i = 0; i < devices.size(); i++)
            {
                const Device& d = devices[i];
                const Rect r { x0, view.y + 8 + float(i) * 96 - scroll, w, 84 };
                const std::string id = "device." + d.fingerprint + d.ip;
                const bool clicked   = ui.item(id, r);
                if (r.y + r.h < view.y || r.y > view.y + view.h)
                    continue;
                g.fillRound(r, 16, ui.focused(id) ? p::cardHigh : p::card);
                g.fillCircle(r.x + 46, r.y + 42, 28, p::secondaryContainer);
                g.icon(deviceIcon(d), r.x + 46, r.y + 42, 30, p::primary);
                g.text(d.alias, r.x + 90, r.y + 12, 22, p::text, Align::Left, true, r.w - 160);
                float cx = r.x + 90;
                cx += chip(g, cx, r.y + 44, shortIdOf(d.ip)) + 8;
                chip(g, cx, r.y + 44, d.deviceModel.empty() ? d.deviceType : d.deviceModel);
                g.icon(d.https ? icon::lock : icon::lockOpen, r.x + r.w - 36, r.y + 42, 22, p::muted);
                if (ui.focused(id))
                    ui.focusRing(r, 16);
                if (clicked)
                {
                    if (app.selection().empty() && app.message.empty())
                        app.toast("Pick files or write a message first.");
                    else
                        app.push(sendPage(d, app.selection(), app.selection().empty() ? app.message : ""));
                }
            }
            ui.scrollRegion(0);
            g.unclip();
            ui.keepFocusVisible(1, scroll, view, float(devices.size()) * 96 + 16);
        }

        void drawSettings(Ui& ui)
        {
            Gfx& g           = ui.gfx;
            App& app         = App::get();
            const Settings s = settings();
            const float x0 = RAIL + PADDING, w = Gfx::WIDTH - x0 - 40;
            const Rect view { x0 - 8, 0, w + 16, BOTTOM };
            scroll2 -= ui.drag(view);
            g.clip(view);
            ui.scrollRegion(2);
            float y = 24 - scroll2;

            const auto row = [&](const std::string& id, const std::string& title, const std::string& value, int switchState) {
                const Rect r { x0, y, w, 64 };
                const bool clicked = ui.item(id, r);
                g.fillRound(r, 16, ui.focused(id) ? p::cardHigh : p::card);
                g.text(title, r.x + 24, r.y + 18, 20, p::text);
                if (switchState >= 0)
                    toggle(g, r.x + r.w - 76, r.y + 16, switchState == 1);
                else
                    g.text(value, r.x + r.w - 24, r.y + 20, 18, p::muted, Align::Right, false, r.w / 2);
                if (ui.focused(id))
                    ui.focusRing(r, 16);
                y += 76;
                return clicked;
            };
            const auto section = [&](const std::string& title) {
                g.text(title, x0 + 8, y + 8, 18, p::primary, Align::Left, true);
                y += 44;
            };

            section("General");
            if (row("set.alias", "Device name", s.alias, -1))
                editSetting("Device name", s.alias, 32, false, [](Settings& c, const std::string& v) {
                    if (!v.empty())
                        c.alias = v;
                });
            const std::string themeName = s.theme == "dark" ? "Dark" : s.theme == "light" ? "Light" : "Same as the console";
            if (row("set.theme", "Theme", themeName, -1))
            {
                Settings c = s;
                c.theme    = s.theme == "dark" ? "light" : s.theme == "light" ? "system" : "dark";
                updateSettings(c);
                app.applyTheme();
            }
            section("Receive");
            if (row("set.quick", "Quick Save (accept without asking)", "", s.autoAccept ? 1 : 0))
            {
                Settings c   = s;
                c.autoAccept = !c.autoAccept;
                updateSettings(c);
            }
            if (row("set.pin", "PIN", s.pin.empty() ? "Off" : std::string(s.pin.size(), '*'), -1))
                editSetting("PIN senders must enter (empty: none)", s.pin, 16, false,
                    [](Settings& c, const std::string& v) { c.pin = v; });
            if (row("set.dir", "Save to", s.saveDir, -1))
                editSetting("Folder for received files", s.saveDir, 200, false, [](Settings& c, const std::string& v) {
                    if (!v.empty())
                        c.saveDir = v;
                });
            section("Send");
            if (row("set.album", "Album folder (Media)", s.albumDir, -1))
                app.push(folderPage(s.albumDir, [](const std::string& folder) {
                    Settings c = settings();
                    c.albumDir = folder;
                    updateSettings(c);
                }));
            section("Network");
            if (row("set.https", "Encryption", "", s.https ? 1 : 0))
            {
                Settings c = s;
                c.https    = !c.https;
                updateSettings(c);
                app.restartNetwork();
            }
            if (row("set.port", "Port", std::to_string(s.port), -1))
                editSetting("Port (1024 to 65535)", std::to_string(s.port), 5, true,
                    [](Settings& c, const std::string& v) {
                        const long port = std::atol(v.c_str());
                        if (port >= 1024 && port <= 65535)
                            c.port = uint16_t(port);
                    },
                    true);
            section("Updates");
            if (row("set.check", "Check for updates at start", "", s.checkUpdates ? 1 : 0))
            {
                Settings c     = s;
                c.checkUpdates = !c.checkUpdates;
                updateSettings(c);
            }
            using State = App::Update::State;
            const auto& u = app.update();
            std::string status = "Check now";
            switch (u.state)
            {
                case State::Idle: break;
                case State::Checking: status = "Checking…"; break;
                case State::UpToDate: status = "Up to date"; break;
                case State::Available: status = u.release.tag + " available"; break;
                case State::Failed: status = u.message; break;
                case State::Downloading: status = "Downloading " + u.release.tag + "…"; break;
                case State::Installed: status = "Restart to finish"; break;
            }
            if (row("set.version", std::string("Version ") + LOCALSEND_SWITCH_VERSION, status, -1))
            {
                if (u.state == State::Available || u.state == State::Downloading || u.state == State::Installed)
                    app.push(updatePage());
                else
                    app.checkForUpdates(false);
            }

            section("About");
            const std::string about = std::string("LocalSend for Nintendo Switch ") + LOCALSEND_SWITCH_VERSION + ", protocol " +
                PROTOCOL_VERSION + ". This device: " + (app.localAddress().empty() ? "offline" : app.localAddress()) +
                (app.ready() ? ", fingerprint " + self(app.identity()).fingerprint.substr(0, 16) + "…" : "") +
                ". Settings and the encryption key are in " + dataDir() + ".";
            for (const auto& line : g.wrap(about, 17, w - 16))
            {
                g.text(line, x0 + 8, y, 17, p::muted);
                y += g.lineHeight(17);
            }
            y += 24;
            ui.scrollRegion(0);
            g.unclip();
            ui.keepFocusVisible(2, scroll2, view, y + scroll2);
        }

        int tab = 0;
        float scroll = 0, scroll2 = 0;
        std::string lastContent[3];
    };

    // --- File picker -----------------------------------------------------------------------------------------------

    class PickerPage : public Page
    {
      public:
        explicit PickerPage(const std::string& folder)
            : picked(App::get().selection())
        {
            open(folder);
        }

        // Folder mode: only folders are listed, and X or "Use this folder" hands the open one to `choose`.
        PickerPage(const std::string& folder, std::function<void(const std::string&)> choose)
            : choose(std::move(choose))
        {
            open(isDirectory(folder) ? folder : rootFolder());
        }

        void draw(Ui& ui) override
        {
            Gfx& g = ui.gfx;
            if (!next.empty())
            {
                open(next);
                next.clear();
                ui.setFocus("");
            }
            g.text(choose ? "Pick a folder" : "Pick files", PADDING, 20, 28, p::text, Align::Left, true);
            g.text(choose ? folder : folder + "   ·   " + std::to_string(picked.size()) + " picked", PADDING, 62, 17, p::muted,
                Align::Left, false, 640);
            ui.group(1);
            float x = Gfx::WIDTH - PADDING;
            const auto top = [&](const std::string& id, const std::string& label, Style style) {
                const float w = g.textWidth(label, 18, true) + 48;
                x -= w;
                const bool clicked = button(ui, id, { x, 24, w, 48 }, label, style);
                x -= 12;
                return clicked;
            };
            if (top("picker.done", choose ? "Use this folder" : "Done", Style::Filled))
                finish();
            if (!choose && top("picker.album", "Album", Style::Tonal))
                next = albumFolder();
#ifdef __SWITCH__
            if (top("picker.sd", "SD card", Style::Tonal))
                next = "sdmc:/";
#endif

            const Rect view { 0, 96, Gfx::WIDTH, BOTTOM - 96 };
            scroll -= ui.drag(view);
            g.clip(view);
            ui.scrollRegion(1);
            if (entries.empty())
                g.text(choose ? "No folders here." : "Nothing here.", Gfx::WIDTH / 2, 300, 20, p::muted, Align::Center);
            for (size_t i = 0; i < entries.size(); i++)
            {
                const Entry& e = entries[i];
                const Rect r { PADDING, view.y + 8 + float(i) * 60 - scroll, Gfx::WIDTH - 2 * PADDING, 54 };
                const std::string path = join(e.name);
                const std::string id   = "entry." + e.name;
                const bool clicked     = ui.item(id, r);
                if (r.y + r.h < view.y || r.y > view.y + view.h)
                    continue;
                const bool isPicked = !e.folder && std::find(picked.begin(), picked.end(), path) != picked.end();
                g.fillRound(r, 14, ui.focused(id) ? p::cardHigh : p::card);
                g.icon(e.folder ? icon::folder : icon::file, r.x + 30, r.y + 27, 26, e.folder ? p::primary : p::muted);
                g.text(e.name, r.x + 60, r.y + 14, 19, p::text, Align::Left, false, r.w - 260);
                if (e.folder)
                    g.text("Folder", r.x + r.w - 24, r.y + 15, 17, p::muted, Align::Right);
                else
                {
                    g.text(formatBytes(e.size), r.x + r.w - 64, r.y + 15, 17, p::muted, Align::Right);
                    g.icon(isPicked ? icon::checkBox : icon::checkBoxBlank, r.x + r.w - 32, r.y + 27, 26, isPicked ? p::primary : p::muted);
                }
                if (ui.focused(id))
                    ui.focusRing(r, 14);
                if (clicked)
                {
                    if (e.folder)
                        next = path;
                    else if (isPicked)
                        picked.erase(std::find(picked.begin(), picked.end(), path));
                    else
                        picked.push_back(path);
                }
            }
            if (entries.size() >= MOST)
                g.text("Only the first " + std::to_string(MOST) + " entries are shown.", Gfx::WIDTH / 2,
                    view.y + 16 + float(entries.size()) * 60 - scroll, 17, p::muted, Align::Center);
            ui.scrollRegion(0);
            g.unclip();
            ui.keepFocusVisible(1, scroll, view, float(entries.size()) * 60 + 56);
            // Into the list first, not onto the buttons.
            if (ui.focus().empty() && !entries.empty())
                ui.setFocus("entry." + entries[0].name);
        }

        bool handle(Ui& ui, Button b) override
        {
            (void)ui;
            if (b == Button::B)
            {
                const std::string parent = parentOf(folder);
                if (parent.empty())
                    closed = true;
                else
                    next = parent;
                return true;
            }
            if (b == Button::X)
            {
                finish();
                return true;
            }
            if (b == Button::Y && !choose)
            {
                for (const Entry& e : entries)
                    if (!e.folder && std::find(picked.begin(), picked.end(), join(e.name)) == picked.end())
                        picked.push_back(join(e.name));
                return true;
            }
            return false;
        }

        std::vector<Hint> hints() const override
        {
            if (choose)
                return { { Button::X, "Use this folder" }, { Button::B, "Up" }, { Button::A, "Open" } };
            return { { Button::Y, "Pick all here" }, { Button::X, "Done" }, { Button::B, "Up" }, { Button::A, "Open / pick" } };
        }

      private:
        static constexpr size_t MOST = 1000;
        struct Entry
        {
            std::string name;
            bool folder   = false;
            uint64_t size = 0;
        };

        std::string join(const std::string& name) const
        {
            return folder + (!folder.empty() && folder.back() == '/' ? "" : "/") + name;
        }

        static std::string rootFolder()
        {
#ifdef __SWITCH__
            return "sdmc:/";
#else
            const char* home = std::getenv("HOME");
            return home ? home : "/";
#endif
        }

        // The folder above, "" at the top ("sdmc:/", "/").
        static std::string parentOf(std::string path)
        {
            while (path.size() > 1 && path.back() == '/' && path[path.size() - 2] != ':')
                path.pop_back();
            const size_t slash = path.rfind('/');
            if (slash == std::string::npos || slash + 1 == path.size())
                return "";
            const std::string parent = path.substr(0, slash + 1);
            return parent.size() > 1 && parent[parent.size() - 2] != ':' ? parent.substr(0, slash) : parent;
        }

        void open(const std::string& path)
        {
            folder = path;
            if (!choose)
                browseFolder() = path;
            scroll = 0;
            entries.clear();
            if (DIR* dir = ::opendir(path.c_str()))
            {
                while (dirent* item = ::readdir(dir))
                {
                    const std::string name = item->d_name;
                    if (name.empty() || name == "." || name == "..")
                        continue;
                    Entry e;
                    e.name = name;
                    struct stat info;
                    if (::stat(join(name).c_str(), &info) == 0)
                    {
                        e.folder = S_ISDIR(info.st_mode);
                        e.size   = e.folder ? 0 : uint64_t(info.st_size);
                    }
                    if (choose && !e.folder)
                        continue;
                    entries.push_back(e);
                    if (entries.size() >= MOST)
                        break;
                }
                ::closedir(dir);
            }
            std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
                return a.folder != b.folder ? a.folder : toLower(a.name) < toLower(b.name);
            });
        }

        void finish()
        {
            if (choose)
                choose(folder);
            else
                App::get().setSelection(picked);
            closed = true;
        }

        std::string folder, next;
        std::vector<Entry> entries;
        std::vector<std::string> picked;
        std::function<void(const std::string&)> choose;
        float scroll = 0;
    };

    // --- Transfers -------------------------------------------------------------------------------------------------

    // The transfer screen both directions share: the device, a status line, progress and one button.
    struct TransferView
    {
        std::string title, status;
        Device device;
        uint64_t done = 0, total = 0;
        bool finished = false, ok = false;
        // Speed over the last couple of seconds.
        std::deque<std::pair<Uint32, uint64_t>> samples;

        // True when the button was pressed.
        bool draw(Ui& ui)
        {
            Gfx& g         = ui.gfx;
            const float cx = Gfx::WIDTH / 2;
            const Uint32 now = SDL_GetTicks();
            samples.push_back({ now, done });
            while (samples.size() > 2 && now - samples.front().first > 2000)
                samples.pop_front();

            g.logo(cx, 150, 72, finished ? 0 : ui.time() * 120, finished && !ok ? p::error : p::primary);
            g.text(title, cx, 250, 30, p::text, Align::Center, true, 1100);
            g.text((device.deviceModel.empty() ? device.deviceType : device.deviceModel) + "  ·  " + device.ip, cx, 298, 18,
                p::muted, Align::Center);
            float y = 352;
            for (const auto& line : g.wrap(status, 20, 900, 3))
            {
                g.text(line, cx, y, 20, finished && !ok ? p::error : p::text, Align::Center);
                y += g.lineHeight(20);
            }
            progressBar(g, { cx - 400, 446, 800, 12 }, total ? float(double(done) / double(total)) : (finished && ok ? 1 : 0));
            std::string bytes = formatBytes(done) + " of " + formatBytes(total);
            if (!finished && samples.size() > 1 && now > samples.front().first)
            {
                const double seconds = double(now - samples.front().first) / 1000;
                bytes += "   ·   " + formatBytes(uint64_t(double(done - samples.front().second) / seconds)) + "/s";
            }
            g.text(bytes, cx, 470, 17, p::muted, Align::Center);
            ui.group(1);
            return button(ui, "transfer.button", { cx - 100, 528, 200, 52 }, finished ? "Done" : "Cancel",
                finished ? Style::Filled : Style::Outlined, finished ? icon::check : icon::close);
        }
    };

    class SendPage : public Page
    {
      public:
        SendPage(const Device& target, std::vector<std::string> files, std::string text)
        {
            view.title  = (files.empty() ? "Sending a message to " : "Sending to ") + target.alias;
            view.status = "Connecting…";
            view.device = target;
            App::get().setBusy(true);
            auto alive = this->alive;
            SendEvents events;
            events.status = [this, alive](const std::string& status) {
                App::get().post([this, alive, status] {
                    if (*alive)
                        view.status = status;
                });
            };
            events.progress = [this, alive](uint64_t sent, uint64_t total) {
                App::get().post([this, alive, sent, total] {
                    if (*alive)
                    {
                        view.done  = sent;
                        view.total = total;
                    }
                });
            };
            events.askPin = [alive, name = target.alias](bool wrong, std::function<void(std::string)> answer) {
                App::get().post([alive, name, wrong, answer] {
                    std::string pin;
                    if (*alive && askText(wrong ? "Wrong PIN, try again" : "PIN shown on " + name, "", 32, pin))
                        answer(pin);
                    else
                        answer("");
                });
            };
            events.finished = [this, alive](bool ok, const std::string& message) {
                App::get().post([this, alive, ok, message] {
                    if (!*alive)
                        return;
                    view.finished = true;
                    view.ok       = ok;
                    view.status   = message;
                    view.title    = (ok ? "Sent to " : "Not sent to ") + view.device.alias;
                    App::get().setBusy(false);
                });
            };
            job = std::make_unique<SendJob>(App::get().identity(), target, std::move(files), std::move(text), std::move(events));
        }

        ~SendPage() override
        {
            *alive = false;
            job.reset(); // cancels a transfer still running and waits for it
            if (!view.finished)
                App::get().setBusy(false);
        }

        void draw(Ui& ui) override
        {
            if (view.draw(ui))
                buttonPressed();
        }

        bool handle(Ui& ui, Button b) override
        {
            (void)ui;
            if (b != Button::B)
                return false;
            closed = true; // the destructor cancels
            return true;
        }

        std::vector<Hint> hints() const override
        {
            return { { Button::B, view.finished ? "Back" : "Cancel" }, { Button::A, "OK" } };
        }

      private:
        void buttonPressed()
        {
            if (view.finished)
                closed = true;
            else
                job->cancel();
        }

        TransferView view;
        std::unique_ptr<SendJob> job;
        std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    };

    class ReceivePage : public Page
    {
      public:
        void draw(Ui& ui) override
        {
            const auto& r = App::get().receive();
            view.title    = (r.finished ? "Received from " : "Receiving from ") + r.sender.alias;
            view.device   = r.sender;
            view.done     = r.received;
            view.total    = r.total;
            view.finished = r.finished;
            view.ok       = r.finished && r.result.rfind("Received", 0) == 0;
            view.status   = r.finished ? r.result : countFiles(r.files) + " to " + settings().saveDir;
            if (view.draw(ui))
            {
                if (r.finished)
                    closed = true;
                else
                    App::get().cancelReceive();
            }
        }

        bool handle(Ui& ui, Button b) override
        {
            (void)ui;
            if (b != Button::B)
                return false;
            if (!App::get().receive().finished)
                App::get().cancelReceive();
            closed = true;
            return true;
        }

        std::vector<Hint> hints() const override
        {
            return { { Button::B, App::get().receive().finished ? "Back" : "Cancel" }, { Button::A, "OK" } };
        }

      private:
        TransferView view;
    };

    // --- Dialogs ---------------------------------------------------------------------------------------------------

    Rect dialogCard(Gfx& g, float width, float height)
    {
        const Rect r { (Gfx::WIDTH - width) / 2, (BOTTOM - height) / 2, width, height };
        g.fillRound(r, 28, p::card);
        return r;
    }

    class AcceptDialog : public Page
    {
      public:
        AcceptDialog(const Device& sender, std::vector<FileMeta> files, std::function<void(bool)> answer)
            : sender(sender)
            , files(std::move(files))
            , answer(std::move(answer))
        {
            for (const FileMeta& f : this->files)
                bytes += f.size;
        }
        ~AcceptDialog() override { reply(false); } // withdrawn or closed: nothing was chosen

        bool overlay() const override { return true; }

        void draw(Ui& ui) override
        {
            Gfx& g        = ui.gfx;
            const size_t shown = std::min<size_t>(files.size(), 5);
            const Rect r  = dialogCard(g, 680, 300 + float(shown) * 30);
            g.fillCircle(r.x + 64, r.y + 64, 32, p::secondaryContainer);
            g.icon(deviceIcon(sender), r.x + 64, r.y + 64, 34, p::primary);
            g.text(sender.alias, r.x + 112, r.y + 34, 26, p::text, Align::Left, true, r.w - 140);
            g.text((sender.deviceModel.empty() ? sender.deviceType : sender.deviceModel) + "  ·  " + shortIdOf(sender.ip),
                r.x + 112, r.y + 72, 17, p::muted);
            g.text("wants to send you " + countFiles(files.size()) + " (" + formatBytes(bytes) + ")", r.x + 40, r.y + 122, 20, p::text);
            float y = r.y + 164;
            for (size_t i = 0; i < shown; i++)
            {
                g.icon(icon::file, r.x + 52, y + 12, 20, p::muted);
                g.text(files[i].fileName, r.x + 74, y, 18, p::muted, Align::Left, false, r.w - 120);
                y += 30;
            }
            if (files.size() > shown)
                g.text("…and " + std::to_string(files.size() - shown) + " more", r.x + 74, y, 18, p::muted);
            ui.group(1);
            const float by = r.y + r.h - 76;
            if (button(ui, "accept.no", { r.x + r.w - 384, by, 160, 52 }, "Decline", Style::Outlined))
                reply(false);
            if (button(ui, "accept.yes", { r.x + r.w - 208, by, 168, 52 }, "Accept", Style::Filled, icon::check))
                reply(true);
            if (ui.focus().empty())
                ui.setFocus("accept.yes");
        }

        bool handle(Ui& ui, Button b) override
        {
            (void)ui;
            if (b != Button::B)
                return false;
            reply(false);
            return true;
        }

        std::vector<Hint> hints() const override { return { { Button::B, "Decline" }, { Button::A, "OK" } }; }

      private:
        void reply(bool yes)
        {
            if (answer)
                answer(yes);
            answer = nullptr;
            closed = true;
        }

        Device sender;
        std::vector<FileMeta> files;
        std::function<void(bool)> answer;
        uint64_t bytes = 0;
    };

    class MessageDialog : public Page
    {
      public:
        MessageDialog(std::string title, std::string text)
            : title(std::move(title))
            , text(std::move(text))
        {
        }
        bool overlay() const override { return true; }

        void draw(Ui& ui) override
        {
            Gfx& g          = ui.gfx;
            const auto lines = g.wrap(text, 20, 680, 12);
            const Rect r    = dialogCard(g, 760, 200 + float(lines.size()) * g.lineHeight(20));
            g.text(title, r.x + 40, r.y + 32, 24, p::text, Align::Left, true, r.w - 80);
            float y = r.y + 84;
            for (const auto& line : lines)
            {
                g.text(line, r.x + 40, y, 20, p::text);
                y += g.lineHeight(20);
            }
            ui.group(1);
            if (button(ui, "message.close", { r.x + r.w - 180, r.y + r.h - 76, 140, 52 }, "Close", Style::Filled))
                closed = true;
            if (ui.focus().empty())
                ui.setFocus("message.close");
        }

        std::vector<Hint> hints() const override { return { { Button::B, "Close" }, { Button::A, "OK" } }; }

      private:
        std::string title, text;
    };

    // A newer release: its notes, then download, put in place and restart.
    class UpdatePage : public Page
    {
      public:
        void draw(Ui& ui) override
        {
            using State = App::Update::State;
            Gfx& g         = ui.gfx;
            App& app       = App::get();
            const auto& u  = app.update();
            const float cx = Gfx::WIDTH / 2;
            g.logo(cx, 96, 52, u.state == State::Downloading ? ui.time() * 120 : 0, p::primary);
            g.text("LocalSend " + u.release.tag, cx, 166, 30, p::text, Align::Center, true);
            g.text(std::string("You have ") + LOCALSEND_SWITCH_VERSION, cx, 210, 18, p::muted, Align::Center);

            const Rect notes { cx - 440, 252, 880, 220 };
            g.fillRound(notes, 20, p::card);
            float y = notes.y + 20;
            for (const auto& line : g.wrap(u.release.notes.empty() ? "No release notes." : u.release.notes, 18, notes.w - 48, 7))
            {
                g.text(line, notes.x + 24, y, 18, p::text);
                y += g.lineHeight(18);
            }

            ui.group(1);
            const Rect action { cx - 110, 548, 220, 52 };
            switch (u.state)
            {
                case State::Available:
                    if (app.canInstallUpdate())
                    {
                        if (button(ui, "update.install", action, "Update", Style::Filled, icon::check))
                            app.installUpdate();
                    }
                    else
                        g.text("Get " + std::string(update::ASSET) + " from github.com/" + std::string(update::REPOSITORY) + "/releases.", cx, 500,
                            18, p::muted, Align::Center);
                    break;
                case State::Downloading:
                {
                    const uint64_t done = app.updateDone(), total = app.updateTotal();
                    progressBar(g, { cx - 400, 500, 800, 12 }, total ? float(double(done) / double(total)) : 0);
                    g.text(formatBytes(done) + " of " + formatBytes(total), cx, 524, 17, p::muted, Align::Center);
                    break;
                }
                case State::Installed:
                    g.text("Installed. LocalSend starts again with the new version.", cx, 500, 18, p::text, Align::Center);
                    if (button(ui, "update.restart", action, "Restart now", Style::Filled, icon::refresh))
                        app.restart();
                    break;
                case State::Failed:
                    g.text(u.message, cx, 500, 18, p::error, Align::Center, false, 1000);
                    if (button(ui, "update.retry", action, "Try again", Style::Outlined, icon::refresh))
                        app.checkForUpdates(false);
                    break;
                default: break;
            }
        }

        std::vector<Hint> hints() const override { return { { Button::B, "Back" }, { Button::A, "OK" } }; }
    };
} // namespace

std::unique_ptr<Page> mainPage() { return std::make_unique<MainPage>(); }
std::unique_ptr<Page> pickerPage(const std::string& folder) { return std::make_unique<PickerPage>(folder); }
std::unique_ptr<Page> folderPage(const std::string& start, std::function<void(const std::string&)> choose)
{
    return std::make_unique<PickerPage>(start, std::move(choose));
}
std::unique_ptr<Page> sendPage(const Device& target, std::vector<std::string> files, std::string text)
{
    return std::make_unique<SendPage>(target, std::move(files), std::move(text));
}
std::unique_ptr<Page> receivePage() { return std::make_unique<ReceivePage>(); }
std::unique_ptr<Page> acceptDialog(const Device& sender, std::vector<FileMeta> files, std::function<void(bool)> answer)
{
    return std::make_unique<AcceptDialog>(sender, std::move(files), std::move(answer));
}
std::unique_ptr<Page> messageDialog(const std::string& title, const std::string& text)
{
    return std::make_unique<MessageDialog>(title, text);
}
std::unique_ptr<Page> updatePage() { return std::make_unique<UpdatePage>(); }

} // namespace ls::ui
