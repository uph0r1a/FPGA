#include "serial_port.hpp"

#include "platform.hpp"

#ifdef _WIN32
// ====================================================================================== Windows
#include <windows.h>

#include <stdexcept>

namespace cam
{

    namespace
    {

        std::string os_error(DWORD code = GetLastError())
        {
            char *text = nullptr;
            DWORD n = FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code,
                                     MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), reinterpret_cast<char *>(&text), 0, nullptr);
            std::string message = n ? std::string(text, n) : "error " + std::to_string(code);
            if (text)
                LocalFree(text);
            while (!message.empty() && (message.back() == '\n' || message.back() == '\r' || message.back() == ' '))
                message.pop_back();
            return message;
        }

        SOCKET connect_tcp(const std::string &host, const std::string &port)
        {
            net_start();
            addrinfo hints{};
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            addrinfo *found = nullptr;
            int rc = getaddrinfo(host.c_str(), port.c_str(), &hints, &found);
            if (rc != 0)
                throw std::runtime_error("cannot find host: " + os_error(static_cast<DWORD>(rc)));
            SOCKET s = INVALID_SOCKET;
            int last_error = 0;
            for (addrinfo *a = found; a != nullptr; a = a->ai_next)
            {
                s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
                if (s == INVALID_SOCKET)
                {
                    last_error = WSAGetLastError();
                    continue;
                }
                if (::connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen)) == 0)
                    break;
                last_error = WSAGetLastError();
                closesocket(s);
                s = INVALID_SOCKET;
            }
            freeaddrinfo(found);
            if (s == INVALID_SOCKET)
                throw std::runtime_error(os_error(static_cast<DWORD>(last_error)));
            BOOL one = TRUE;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof one); // send each byte at once
            return s;
        }

    } // namespace

    SerialPort *SerialPort::open(const std::string &port, int baud)
    {
        const std::string prefix = "socket://";
        if (port.compare(0, prefix.size(), prefix) == 0)
        {
            std::string hostport = port.substr(prefix.size());
            std::size_t colon = hostport.rfind(':');
            if (colon == std::string::npos)
                throw std::runtime_error("expected socket://host:port");
            SOCKET s = connect_tcp(hostport.substr(0, colon), hostport.substr(colon + 1));
            return new SerialPort(static_cast<std::intptr_t>(s), true);
        }

        static const int known[] = {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400};
        bool baud_ok = false;
        for (int b : known)
            baud_ok = baud_ok || b == baud;
        if (!baud_ok)
            throw std::runtime_error("unsupported baud rate " + std::to_string(baud));

        // "COM5" -> "\\.\COM5" (this form also works for COM10 and above)
        std::string name = port.compare(0, 2, "\\\\") == 0 ? port : "\\\\.\\" + port;
        HANDLE h = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            throw std::runtime_error(os_error());
        DCB dcb{};
        dcb.DCBlength = sizeof dcb;
        if (!GetCommState(h, &dcb))
        {
            std::string why = os_error();
            CloseHandle(h);
            throw std::runtime_error("not a serial port (" + why + ")");
        }
        dcb.BaudRate = static_cast<DWORD>(baud);
        dcb.ByteSize = 8; // 8 data bits, no parity, 1 stop bit, no flow control
        dcb.Parity = NOPARITY;
        dcb.StopBits = ONESTOPBIT;
        dcb.fBinary = TRUE;
        dcb.fParity = FALSE;
        dcb.fOutxCtsFlow = FALSE;
        dcb.fOutxDsrFlow = FALSE;
        dcb.fDtrControl = DTR_CONTROL_ENABLE;
        dcb.fRtsControl = RTS_CONTROL_DISABLE;
        dcb.fOutX = FALSE;
        dcb.fInX = FALSE;
        if (!SetCommState(h, &dcb))
        {
            std::string why = os_error();
            CloseHandle(h);
            throw std::runtime_error(why);
        }
        COMMTIMEOUTS timeouts{};
        timeouts.WriteTotalTimeoutConstant = 1000; // a stuck port becomes an error after 1 s instead of hanging the sender
        SetCommTimeouts(h, &timeouts);
        return new SerialPort(reinterpret_cast<std::intptr_t>(h), false);
    }

    SerialPort::~SerialPort()
    {
        if (is_socket_)
            closesocket(static_cast<SOCKET>(handle_));
        else
            CloseHandle(reinterpret_cast<HANDLE>(handle_));
    }

    void SerialPort::write_byte(std::uint8_t value)
    {
        if (is_socket_)
        {
            if (::send(static_cast<SOCKET>(handle_), reinterpret_cast<const char *>(&value), 1, 0) == 1)
                return;
            throw std::runtime_error("lost the connection to the serial port: " + os_error(static_cast<DWORD>(WSAGetLastError())));
        }
        DWORD written = 0;
        if (WriteFile(reinterpret_cast<HANDLE>(handle_), &value, 1, &written, nullptr) && written == 1)
            return;
        throw std::runtime_error("lost the connection to the serial port: " + os_error());
    }

    std::vector<std::string> list_serial_ports()
    {
        std::vector<std::string> lines;
        HKEY key;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &key) != ERROR_SUCCESS)
            return lines;
        for (DWORD i = 0;; i++)
        {
            char value_name[256], data[256];
            DWORD name_size = sizeof value_name, data_size = sizeof data - 1, type = 0;
            if (RegEnumValueA(key, i, value_name, &name_size, nullptr, &type, reinterpret_cast<BYTE *>(data), &data_size) != ERROR_SUCCESS)
                break;
            if (type != REG_SZ)
                continue;
            data[data_size] = '\0';
            lines.push_back(std::string(data) + " - serial port (" + value_name + ")");
        }
        RegCloseKey(key);
        return lines;
    }

    std::vector<std::string> list_cameras() { return {}; } // Windows: no cheap way to list them without DirectShow; --camera 0, 1, ... works

} // namespace cam

#else
// ====================================================================================== Linux, macOS
#include <fcntl.h>
#include <glob.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace cam
{

    namespace
    {

        std::string os_error() { return std::strerror(errno); }

        speed_t baud_constant(int baud)
        {
            switch (baud)
            {
            case 1200:
                return B1200;
            case 2400:
                return B2400;
            case 4800:
                return B4800;
            case 9600:
                return B9600;
            case 19200:
                return B19200;
            case 38400:
                return B38400;
            case 57600:
                return B57600;
            case 115200:
                return B115200;
            case 230400:
                return B230400;
            default:
                throw std::runtime_error("unsupported baud rate " + std::to_string(baud));
            }
        }

        int connect_tcp(const std::string &host, const std::string &port)
        {
            addrinfo hints{};
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            addrinfo *found = nullptr;
            int rc = getaddrinfo(host.c_str(), port.c_str(), &hints, &found);
            if (rc != 0)
                throw std::runtime_error(std::string("cannot find host: ") + gai_strerror(rc));
            int fd = -1;
            int last_errno = 0;
            for (addrinfo *a = found; a != nullptr; a = a->ai_next)
            {
                fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
                if (fd < 0)
                {
                    last_errno = errno;
                    continue;
                }
                if (::connect(fd, a->ai_addr, a->ai_addrlen) == 0)
                    break;
                last_errno = errno;
                ::close(fd);
                fd = -1;
            }
            freeaddrinfo(found);
            if (fd < 0)
                throw std::runtime_error(std::strerror(last_errno));
            int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); // send each byte at once
            return fd;
        }

    } // namespace

    SerialPort *SerialPort::open(const std::string &port, int baud)
    {
        const std::string prefix = "socket://";
        if (port.compare(0, prefix.size(), prefix) == 0)
        {
            std::string hostport = port.substr(prefix.size());
            std::size_t colon = hostport.rfind(':');
            if (colon == std::string::npos)
                throw std::runtime_error("expected socket://host:port");
            int fd = connect_tcp(hostport.substr(0, colon), hostport.substr(colon + 1));
            return new SerialPort(fd, true);
        }

        speed_t speed = baud_constant(baud);
        int fd = ::open(port.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd < 0)
            throw std::runtime_error(os_error());
        termios tio{};
        if (tcgetattr(fd, &tio) != 0)
        {
            std::string why = os_error();
            ::close(fd);
            throw std::runtime_error("not a serial port (" + why + ")");
        }
        cfmakeraw(&tio); // 8 data bits, no parity, no translation of any byte
        tio.c_cflag |= (CLOCAL | CREAD);
        tio.c_cflag &= ~(CSTOPB | CRTSCTS); // 1 stop bit, no hardware flow control
        cfsetispeed(&tio, speed);
        cfsetospeed(&tio, speed);
        if (tcsetattr(fd, TCSANOW, &tio) != 0)
        {
            std::string why = os_error();
            ::close(fd);
            throw std::runtime_error(why);
        }
        return new SerialPort(fd, false);
    }

    SerialPort::~SerialPort()
    {
        if (handle_ >= 0)
            ::close(static_cast<int>(handle_));
    }

    void SerialPort::write_byte(std::uint8_t value)
    {
        int busy_ms = 0; // how long the port has refused the byte; a stuck port must become an error, not a hang (Windows does the same, 1 s)
        for (;;)
        {
            int fd = static_cast<int>(handle_);
            ssize_t n = is_socket_ ? ::send(fd, &value, 1, MSG_NOSIGNAL) : ::write(fd, &value, 1);
            if (n == 1)
                return;
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && busy_ms < 1000)
            {
                sleep_micros(1000);
                busy_ms++;
                continue;
            } // port busy for a moment: try again
            throw std::runtime_error("lost the connection to the serial port: " + os_error());
        }
    }

    std::vector<std::string> list_serial_ports()
    {
        std::vector<std::string> lines;
        const char *patterns[] = {"/dev/ttyACM*", "/dev/ttyUSB*", "/dev/cu.usbmodem*", "/dev/cu.usbserial*"};
        for (const char *pattern : patterns)
        {
            glob_t g{};
            if (glob(pattern, 0, nullptr, &g) == 0)
            {
                for (std::size_t i = 0; i < g.gl_pathc; i++)
                {
                    std::string device = g.gl_pathv[i];
                    std::string description = "serial port";
                    std::string name = device.substr(device.rfind('/') + 1);
                    std::ifstream product("/sys/class/tty/" + name + "/device/../product"); // Linux: the USB product name
                    std::string text;
                    if (product && std::getline(product, text) && !text.empty())
                        description = text;
                    lines.push_back(device + " - " + description);
                }
            }
            globfree(&g);
        }
        return lines;
    }

    std::vector<std::string> list_cameras()
    {
        std::vector<std::string> lines;
        glob_t g{};
        if (glob("/dev/video*", 0, nullptr, &g) == 0)
        {
            for (std::size_t i = 0; i < g.gl_pathc; i++)
            {
                std::string device = g.gl_pathv[i];
                std::string name = device.substr(device.rfind('/') + 1); // "video0"
                std::string number = name.substr(5);
                bool all_digits = !number.empty() && number.find_first_not_of("0123456789") == std::string::npos;
                if (!all_digits)
                    continue;
                std::string description = "camera";
                std::ifstream product("/sys/class/video4linux/" + name + "/name");
                std::string text;
                if (product && std::getline(product, text) && !text.empty())
                    description = text;
                lines.push_back("--camera " + number + " : " + description + " (" + device + ")");
            }
        }
        globfree(&g);
        return lines;
    }

} // namespace cam

#endif // _WIN32
