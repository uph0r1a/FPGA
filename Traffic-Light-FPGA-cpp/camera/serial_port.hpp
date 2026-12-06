// A very small serial port: just "open" and "write one byte".
//   "/dev/ttyACM1", "/dev/ttyUSB0" ...   a real serial port (Linux, macOS)
//   "COM5"                               a real serial port (Windows; COM10 and up work too)
//   "socket://localhost:7777"            a TCP connection (this is how the virtual board is reached)
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cam
{

    class SerialPort
    {
    public:
        // Throws std::runtime_error (with the reason) if it cannot be opened.
        static SerialPort *open(const std::string &port, int baud);
        ~SerialPort();
        SerialPort(const SerialPort &) = delete;
        SerialPort &operator=(const SerialPort &) = delete;

        void write_byte(std::uint8_t value); // throws std::runtime_error if the port is gone

    private:
        SerialPort(std::intptr_t handle, bool is_socket) : handle_(handle), is_socket_(is_socket) {}
        std::intptr_t handle_; // a file descriptor (Linux, macOS), or a HANDLE / SOCKET (Windows)
        bool is_socket_;
    };

    // Serial ports found on this computer, as "device - description" lines.
    std::vector<std::string> list_serial_ports();

    // Cameras found on this computer (Linux: /dev/videoN), as "--camera N : name" lines. Empty on macOS and Windows (try --camera 0, 1, ...).
    std::vector<std::string> list_cameras();

} // namespace cam
