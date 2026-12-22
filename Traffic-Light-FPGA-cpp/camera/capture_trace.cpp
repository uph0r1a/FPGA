// Runs the REAL sender (camera/bin/sender) against a pseudo serial port and records every byte it writes, with its time.
//
// No board needed. A pty ("pseudo terminal") behaves like a serial port: sender opens it exactly as it would open
// a real serial port, and this program plays the part of the other end of the cable and timestamps what arrives.
// The result is a text file, one line per byte:  <milliseconds> <hex byte>
// tb/tb_sender_replay.sv then plays that file into the simulated FPGA.
//
//     camera/bin/capture_trace fake  trace.txt                 keyboard mode, scripted key presses (~38 s)
//     camera/bin/capture_trace video trace.txt video.avi       camera mode on a video file (real time)
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

struct KeyPress
{
    double at;
    const char *line;
};
// What the "operator" types in fake mode: (seconds after start, line).
static const KeyPress FAKE_SCRIPT[] = {{0.3, "0 0"}, {3.0, "3 1"}, {8.0, "0 3"}, {13.0, "2 2"}, {18.0, "1 0"}, {23.0, "3 3"}, {28.0, "0 0"}, {33.0, "1 2"}};
static const double FAKE_STOP_AT = 38.0; // then Ctrl+C: the sender goes silent, the FPGA watchdog must take over

static double seconds_now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Record
{
    long long ms;
    unsigned char byte;
};

// Reads from the pty for `seconds`, adding every byte (with its time since t0) to `records`.
static void collect_bytes(int master, double t0, double seconds, std::vector<Record> &records)
{
    double until = seconds_now() + seconds;
    while (seconds_now() < until)
    {
        pollfd p{master, POLLIN, 0};
        if (poll(&p, 1, 50) > 0 && (p.revents & POLLIN))
        {
            unsigned char buffer[256];
            ssize_t n = read(master, buffer, sizeof buffer);
            double now = seconds_now();
            for (ssize_t i = 0; i < n; i++)
                records.push_back({static_cast<long long>((now - t0) * 1000), buffer[i]});
        }
    }
}

int main(int argc, char **argv)
{
    if (argc < 3 || (std::strcmp(argv[1], "fake") != 0 && std::strcmp(argv[1], "video") != 0) || (std::strcmp(argv[1], "video") == 0 && argc < 4))
    {
        std::fprintf(stderr, "Usage: capture_trace fake trace.txt\n       capture_trace video trace.txt video.avi\n");
        return 2;
    }
    bool fake = std::strcmp(argv[1], "fake") == 0;
    std::string out_path = argv[2];

    // the sender program sits next to this one (camera/bin)
    // (/proc exists on Linux only; on macOS fall back to the path this program was started with)
    char self[4096];
    ssize_t len = readlink("/proc/self/exe", self, sizeof self - 1);
    std::string me = len >= 0 ? std::string(self, static_cast<std::size_t>(len)) : std::string(argv[0]);
    std::size_t slash = me.rfind('/');
    std::string sender = (slash == std::string::npos ? std::string(".") : me.substr(0, slash)) + "/sender";

    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0)
    {
        std::perror("pty");
        return 1;
    }
    std::string port = ptsname(master);
    int slave = open(port.c_str(), O_RDWR | O_NOCTTY); // kept open so the pty stays alive
    termios raw{};
    tcgetattr(slave, &raw);
    cfmakeraw(&raw); // raw: no newline translation, would corrupt bytes like 0x0D
    tcsetattr(slave, TCSANOW, &raw);

    std::vector<std::string> args = {sender};
    if (fake)
    {
        args.push_back("--fake");
    }
    else
    {
        args.push_back("--video");
        args.push_back(argv[3]);
        args.push_back("--no-window");
    }
    args.push_back("--port");
    args.push_back(port);

    int stdin_pipe[2], stderr_pipe[2];
    if (pipe(stdin_pipe) != 0 || pipe(stderr_pipe) != 0)
    {
        std::perror("pipe");
        return 1;
    }
    pid_t pid = fork();
    if (pid == 0)
    {
        signal(SIGINT, SIG_DFL); // a background shell leaves SIGINT ignored, which would stop Ctrl+C from reaching the sender
        dup2(stdin_pipe[0], 0);
        int devnull = open("/dev/null", O_WRONLY);
        dup2(devnull, 1);
        dup2(stderr_pipe[1], 2);
        close(stdin_pipe[0]);
        close(stdin_pipe[1]);
        close(stderr_pipe[0]);
        close(stderr_pipe[1]);
        close(master);
        close(slave);
        std::vector<char *> cargs;
        for (std::string &a : args)
            cargs.push_back(const_cast<char *>(a.c_str()));
        cargs.push_back(nullptr);
        execv(cargs[0], cargs.data());
        std::fprintf(stderr, "could not start %s: %s\n", cargs[0], std::strerror(errno));
        _exit(127);
    }
    close(stdin_pipe[0]);
    close(stderr_pipe[1]);
    signal(SIGPIPE, SIG_IGN);

    std::vector<Record> records;
    double t0 = seconds_now();
    if (fake)
    {
        for (const KeyPress &k : FAKE_SCRIPT)
        {
            collect_bytes(master, t0, t0 + k.at - seconds_now(), records);
            std::string text = std::string(k.line) + "\n";
            if (write(stdin_pipe[1], text.data(), text.size()) < 0)
            {
            }
        }
        collect_bytes(master, t0, t0 + FAKE_STOP_AT - seconds_now(), records);
        kill(pid, SIGINT); // like pressing Ctrl+C
    }
    int status = 0;
    double give_up = seconds_now() + 120;
    while (waitpid(pid, &status, WNOHANG) == 0)
    { // keep reading until the sender ends
        collect_bytes(master, t0, 0.05, records);
        if (seconds_now() > give_up)
        {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            std::fprintf(stderr, "sender did not finish\n");
            return 1;
        }
    }
    collect_bytes(master, t0, 0.2, records);

    int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    if (code != 0)
    {
        char err[2048];
        ssize_t n = read(stderr_pipe[0], err, sizeof err - 1);
        err[n > 0 ? n : 0] = 0;
        std::fprintf(stderr, "sender failed (exit %d):\n%s\n", code, err);
        return 1;
    }
    if (records.empty())
    {
        std::fprintf(stderr, "no bytes captured\n");
        return 1;
    }

    FILE *f = std::fopen(out_path.c_str(), "w");
    if (!f)
    {
        std::perror(out_path.c_str());
        return 1;
    }
    bool seen[256] = {false};
    for (const Record &r : records)
    {
        std::fprintf(f, "%lld %02x\n", r.ms, r.byte);
        seen[r.byte] = true;
    }
    std::fclose(f);
    std::printf("captured %zu bytes over %.1f s, distinct values:", records.size(), records.back().ms / 1000.0);
    for (int v = 0; v < 256; v++)
        if (seen[v])
            std::printf(" 0x%02X", v);
    std::printf("\n");
    return 0;
}
