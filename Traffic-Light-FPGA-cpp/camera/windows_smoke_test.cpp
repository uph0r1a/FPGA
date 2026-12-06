// Windows self-test: camera\bin\windows_smoke_test.exe
// Checks the Windows-specific parts (serial_port.cpp, platform.hpp) without a camera and without a board: a real Winsock
// connection on this computer, the error messages for a missing COM port, and the list of COM ports.
// It lists your real COM ports too: with the Tang Nano 20K plugged in you should see its COM port here. Prints SMOKE OK at the end.
#include <cstdio>
#include <memory>
#include <thread>
#include "platform.hpp"
#include "serial_port.hpp"
using namespace cam;
static int fails = 0;
#define CHECK(c)                                             \
    do                                                       \
    {                                                        \
        if (!(c))                                            \
        {                                                    \
            std::printf("FAIL line %d: %s\n", __LINE__, #c); \
            fails++;                                         \
        }                                                    \
    } while (0)
int main()
{
    net_start();
    socket_handle l = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    CHECK(bind(l, (sockaddr *)&a, sizeof a) == 0);
    listen(l, 1);
    socklen_t n = sizeof a;
    getsockname(l, (sockaddr *)&a, &n);
    std::string port = "socket://localhost:" + std::to_string(ntohs(a.sin_port));
    std::unique_ptr<SerialPort> sp(SerialPort::open(port, 115200));
    socket_handle c = accept(l, nullptr, nullptr);
    for (int i = 0; i < 3; i++)
        sp->write_byte(static_cast<std::uint8_t>(0xE5 + i));
    CHECK(wait_readable(c, 2000));
    char buf[3] = {0};
    int got = 0;
    while (got < 3 && wait_readable(c, 1000))
    {
        int r = recv(c, buf + got, 3 - got, 0);
        if (r <= 0)
            break;
        got += r;
    }
    CHECK(got == 3);
    CHECK((unsigned char)buf[0] == 0xE5 && (unsigned char)buf[2] == 0xE7);
    close_socket(c);
    bool threw = false;
    for (int i = 0; i < 50 && !threw; i++)
    {
        try
        {
            sp->write_byte(1);
            sleep_micros(20000);
        }
        catch (const std::exception &e)
        {
            threw = true;
            std::printf("write after close: %s\n", e.what());
        }
    }
    CHECK(threw);
    try
    {
        SerialPort::open("COM99", 115200);
        CHECK(false);
    }
    catch (const std::exception &e)
    {
        std::printf("open COM99: %s\n", e.what());
    }
    try
    {
        SerialPort::open("socket://localhost:1", 115200);
        CHECK(false);
    }
    catch (const std::exception &e)
    {
        std::printf("connect refused: %s\n", e.what());
    }
    try
    {
        SerialPort::open("COM1", 12345);
        CHECK(false);
    }
    catch (const std::exception &e)
    {
        std::printf("bad baud: %s\n", e.what());
    }
    for (auto &s : list_serial_ports())
        std::printf("port: %s\n", s.c_str());
    int m = local_minute_of_day();
    CHECK(m >= 0 && m < 1440);
    std::string t = temp_file("x.avi");
    std::printf("temp: %s\n", t.c_str());
    CHECK(t.size() > 5);
    CHECK(process_id() > 0);
    std::printf(fails ? "SMOKE FAIL\n" : "SMOKE OK\n");
    return fails;
}
