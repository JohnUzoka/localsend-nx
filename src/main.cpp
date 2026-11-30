#include <cstdio>
#include <cstdlib>
#include <mutex>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include "core/protocol.hpp"
#include "core/util.hpp"
#include "ui/app.hpp"

#ifdef __SWITCH__
extern "C" void userAppInit()
{
    // Room for a few parallel transfers: bigger TCP buffers than libnx's defaults, and a BSD session per thread
    // that may block in a socket call at once.
    SocketInitConfig config = *socketGetDefaultInitConfig();
    config.tcp_tx_buf_size     = 0x20000;
    config.tcp_rx_buf_size     = 0x20000;
    config.tcp_tx_buf_max_size = 0x80000;
    config.tcp_rx_buf_max_size = 0x80000;
    config.num_bsd_sessions    = 12;
    socketInitialize(&config);
    romfsInit();
    plInitialize(PlServiceType_User);
    nifmInitialize(NifmServiceType_User);
}

extern "C" void userAppExit()
{
    nifmExit();
    plExit();
    romfsExit();
    socketExit();
}
#endif

int main(int argc, char** argv)
{
    ls::loadSettings();
    // The log goes next to the settings, kept from the last start only.
    ls::makeDirs(ls::dataDir());
    static FILE* logFile = std::fopen((ls::dataDir() + "/log.txt").c_str(), "w");
    static std::mutex logLock;
    ls::logSink = [](const std::string& line) {
        std::lock_guard<std::mutex> guard(logLock);
        std::fprintf(stderr, "%s\n", line.c_str());
        if (logFile)
        {
            std::fprintf(logFile, "%s\n", line.c_str());
            std::fflush(logFile);
        }
    };
    // The homebrew loader passes the .nro's own path: an update replaces that file.
    const std::string self = argc > 0 && argv[0] ? argv[0] : "";
    if (self.rfind("sdmc:/", 0) == 0 && self.size() > 4 && ls::toLower(self.substr(self.size() - 4)) == ".nro")
        ls::ui::App::get().setSelfPath(self);
    const int code = ls::ui::App::get().run();
    if (logFile)
        std::fclose(logFile);
    return code;
}
