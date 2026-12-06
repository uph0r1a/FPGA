// The few operating-system differences the camera programs have, in one place (Linux, macOS, Windows).
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <string>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace cam
{

    inline void sleep_micros(long micros) { std::this_thread::sleep_for(std::chrono::microseconds(micros)); }

    inline int process_id()
    {
#ifdef _WIN32
        return static_cast<int>(GetCurrentProcessId());
#else
        return static_cast<int>(getpid());
#endif
    }

    // A file name for a scratch file in the system's temp folder (/tmp on Linux, %TEMP% on Windows).
    inline std::string temp_file(const std::string &name) { return (std::filesystem::temp_directory_path() / name).string(); }

    // True if a preview window can be opened. Linux without a display (SSH, a server) would make OpenCV'"'"'s Qt abort the whole
    // program, which cannot be caught, so the sender asks first. Windows and macOS always have a screen.
    inline bool has_display()
    {
#if defined(_WIN32) || defined(__APPLE__)
        return true;
#else
        const char *x = std::getenv("DISPLAY");
        const char *w = std::getenv("WAYLAND_DISPLAY");
        return (x && *x) || (w && *w);
#endif
    }

    // Local time of day as minutes after midnight.
    inline int local_minute_of_day()
    {
        std::time_t t = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &t);
#else
        localtime_r(&t, &local);
#endif
        return local.tm_hour * 60 + local.tm_min;
    }

// Sockets (used by socket://host:port and by the tests). On Windows the socket library must be started once.
#ifdef _WIN32
    using socket_handle = SOCKET;
    inline void net_start()
    {
        static const bool once = []
        { WSADATA data; return WSAStartup(MAKEWORD(2, 2), &data) == 0; }();
        (void)once;
    }
    inline void close_socket(socket_handle s) { closesocket(s); }
    inline bool wait_readable(socket_handle s, int timeout_ms)
    {
        WSAPOLLFD p{s, POLLRDNORM, 0};
        return WSAPoll(&p, 1, timeout_ms) > 0 && (p.revents & POLLRDNORM);
    }
#else
    using socket_handle = int;
    inline void net_start() {}
    inline void close_socket(socket_handle s) { ::close(s); }
    inline bool wait_readable(socket_handle s, int timeout_ms)
    {
        pollfd p{s, POLLIN, 0};
        return poll(&p, 1, timeout_ms) > 0 && (p.revents & POLLIN);
    }
#endif

} // namespace cam
