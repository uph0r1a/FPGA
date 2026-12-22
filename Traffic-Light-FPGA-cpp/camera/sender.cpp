// Camera -> "how busy is each direction" -> one byte over serial -> FPGA.
//
// Byte format (must match the FPGA side, see camera_common.hpp pack()):
//     bits [3:2] = NS busy level (0-3)      bits [1:0] = EW busy level (0-3)
//     bit 7 emergency vehicle, bit 6 its road (1 = EW), bit 5 night mode, bit 4 pedestrian button
//
// The frame is split in two: LEFT half = North-South (NS), RIGHT half = East-West (EW).
// "Busy" = fraction of pixels that are moving (OpenCV background subtraction).
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <ctime>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "platform.hpp"

#include <opencv2/highgui.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include "camera_common.hpp"

using namespace cam;

static const char *USAGE =
    "Usage: sender [options]\n"
    "  --port DEVICE           where to send the bytes: socket://localhost:7777 (the virtual board), or a serial port path such as the /dev/pts/N the virtual board prints\n"
    "  --baud N                baud rate (default 115200)\n"
    "  --dry-run               print the byte instead of sending it\n"
    "  --list-ports            show serial ports and exit\n"
    "  --fake                  no camera: type the levels by hand, e.g.  3 1  = NS 3, EW 1\n"
    "  --camera N              camera index (default 0 = laptop camera)\n"
    "  --list-cameras          show the cameras found (Linux) and exit\n"
    "  --learning-rate R       how fast stopped cars fade into the background, per frame (default 0.0005 = a stopped car stays traffic for about 50 s at 30 fps;\n"
    "                          0 = never, bigger = faster)\n"
    "  --video FILE            use a video file instead of the camera\n"
    "  --thresholds T1 T2 T3   moving-pixel fractions for levels 1, 2, 3 (default 0.01 0.04 0.10)\n"
    "  --hold SECONDS          steady the levels: a level rises at once but falls only after the lower reading\n"
    "                          lasted this long (try 1.5 for live use)\n"
    "  --record FILE.avi       also save the camera picture to a video file (for tune_thresholds)\n"
    "  --calibrate             find the thresholds yourself: it asks for an EMPTY scene, then for BUSY traffic, then prints\n"
    "                          the --thresholds to use. Nothing is sent. (--calibrate-seconds N sets how long each part lasts, default 8)\n"
    "  --night HH:MM-HH:MM     night mode automatically in this time window (local time; may cross midnight, e.g. 22:00-06:00)\n"
    "  --night-auto            night mode when the picture has been dark for 10 s (mean grey below 40), day again after 10 s above 70\n"
    "  --no-window             do not open a preview window\n"
    "\n"
    "Special modes (also keys in the preview window): p = pedestrian button, n = night mode on/off,\n"
    "  1 = emergency vehicle on NS on/off, 2 = emergency vehicle on EW on/off, q = quit.\n"
    "  -h, --help              this text\n"
    "\n"
    "Examples:\n"
    "  sender --list-ports\n"
    "  sender --fake --dry-run                 # type \"3 1\" = NS 3, EW 1; nothing is sent. Also: ped, night on|off, em ns|ew|off\n"
    "  sender --fake --port socket://localhost:7777   # type levels, send to the virtual board\n"
    "  sender --dry-run                        # laptop camera, just print\n"
    "  sender --port socket://localhost:7777          # laptop camera -> virtual board\n"
    "  sender --video clip.avi --port socket://localhost:7777\n";

static volatile std::sig_atomic_t g_stop = 0; // set by Ctrl+C
static void on_sigint(int) { g_stop = 1; }

static double now_seconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ------------------------------------------------------------------------------------------ options
struct Options
{
    std::string port;
    int baud = 115200;
    bool dry_run = false;
    bool list_ports = false;
    bool fake = false;
    int camera = 0;
    bool list_cameras = false;
    double learning_rate = LEARNING_RATE;
    std::string video;
    std::vector<double> thresholds{0.01, 0.04, 0.10};
    double hold = 0.0;
    bool no_window = false;
    std::string record;
    bool calibrate = false;
    double calibrate_seconds = 8.0;
    bool has_night_window = false;
    bool night_auto = false;
    NightWindow night_window;
};

[[noreturn]] static void bad_usage(const std::string &why)
{
    std::cerr << "sender: " << why << "\n\n"
              << USAGE;
    std::exit(2);
}

static Options parse_options(int argc, char **argv)
{
    Options o;
    auto need = [&](int &i, int count)
    {
        if (i + count >= argc)
            bad_usage(std::string(argv[i]) + " needs " + std::to_string(count) + " value(s)");
    };
    auto number = [&](const char *text)
    {
        try
        {
            std::size_t used = 0;
            double v = std::stod(text, &used);
            if (used != std::string(text).size())
                throw std::invalid_argument("x");
            return v;
        }
        catch (const std::exception &)
        {
            bad_usage(std::string("not a number: ") + text);
        }
    };
    for (int i = 1; i < argc; i++)
    {
        std::string a = argv[i];
        if (a == "-h" || a == "--help")
        {
            std::cout << USAGE;
            std::exit(0);
        }
        else if (a == "--port")
        {
            need(i, 1);
            o.port = argv[++i];
        }
        else if (a == "--baud")
        {
            need(i, 1);
            double v = number(argv[++i]);
            if (v < 50 || v > 4000000 || v != static_cast<int>(v))
                bad_usage("--baud must be a whole number between 50 and 4000000");
            o.baud = static_cast<int>(v);
        }
        else if (a == "--dry-run")
            o.dry_run = true;
        else if (a == "--list-ports")
            o.list_ports = true;
        else if (a == "--fake")
            o.fake = true;
        else if (a == "--camera")
        {
            need(i, 1);
            double v = number(argv[++i]);
            if (v < 0 || v > 1000 || v != static_cast<int>(v))
                bad_usage("--camera must be a whole number from 0 up (see --list-cameras)");
            o.camera = static_cast<int>(v);
        }
        else if (a == "--list-cameras")
            o.list_cameras = true;
        else if (a == "--learning-rate")
        {
            need(i, 1);
            o.learning_rate = number(argv[++i]);
            if (o.learning_rate < 0 || o.learning_rate > 1)
                bad_usage("--learning-rate must be between 0 and 1");
        }
        else if (a == "--video")
        {
            need(i, 1);
            o.video = argv[++i];
        }
        else if (a == "--thresholds")
        {
            need(i, 3);
            o.thresholds = {number(argv[i + 1]), number(argv[i + 2]), number(argv[i + 3])};
            for (double t : o.thresholds)
                if (!(t > 0 && t <= 1))
                    bad_usage("--thresholds are fractions of moving pixels: each must be above 0 and at most 1");
            i += 3;
        }
        else if (a == "--hold")
        {
            need(i, 1);
            o.hold = number(argv[++i]);
            if (o.hold < 0 || o.hold > 3600)
                bad_usage("--hold must be between 0 and 3600 seconds");
        }
        else if (a == "--night")
        {
            need(i, 1);
            if (!parse_night_window(argv[++i], o.night_window))
                bad_usage("--night must look like 22:00-06:00 (two different times)");
            o.has_night_window = true;
        }
        else if (a == "--night-auto")
            o.night_auto = true;
        else if (a == "--no-window")
            o.no_window = true;
        else if (a == "--record")
        {
            need(i, 1);
            o.record = argv[++i];
        }
        else if (a == "--calibrate")
            o.calibrate = true;
        else if (a == "--calibrate-seconds")
        {
            need(i, 1);
            o.calibrate_seconds = number(argv[++i]);
            if (o.calibrate_seconds < 1)
                bad_usage("--calibrate-seconds must be at least 1");
        }
        else
            bad_usage("unknown option " + a);
    }
    return o;
}

// ------------------------------------------------------------------------------------------ special modes
// The switches (night / emergency / pedestrian button) plus the optional night schedule, in one place.
static std::atomic<bool> g_dark_night{false}; // set by run_camera from the picture brightness (--night-auto)

static Flags current_flags(const Options &o, const Controls &controls, double now)
{
    Flags f = controls.flags(now);
    if (o.night_auto && g_dark_night)
        f.night = true;
    if (o.has_night_window)
    {
        if (in_night_window(o.night_window, local_minute_of_day()))
            f.night = true;
    }
    return f;
}

// ------------------------------------------------------------------------------------------ preview window
static const char *PREVIEW_TITLE = "camera (p pedestrian, n night, 1/2 emergency NS/EW, q quit)";

// True once the user has closed the preview window with its X button. Call it right after cv::waitKey(): that is where OpenCV
// processes the close. With the Qt backend the reading is 0 for ONE frame only (the next imshow would open a new window), so a single
// reading is enough. Not looked at during the first frames, because some window systems report "not visible" before the first redraw.
static bool preview_closed(int frames_shown)
{
    if (frames_shown < 5)
        return false;
    double visible = 1.0;
    try
    {
        visible = cv::getWindowProperty(PREVIEW_TITLE, cv::WND_PROP_VISIBLE);
    }
    catch (const cv::Exception &)
    {
        visible = 0.0;
    } // the window no longer exists
    return visible < 1.0;
}

// ------------------------------------------------------------------------------------------ fake mode
// No camera: type 'ns ew' (0-3 each), or ped / night on|off / em ns|ew|off, and press Enter.
// The last values are re-sent every 0.5 s.
static std::mutex g_fake_mutex;
static std::array<int, 2> g_fake_levels{0, 0};

static void fake_reader(Controls &controls)
{
    std::string line;
    while (std::getline(std::cin, line))
    {
        std::array<int, 2> levels;
        {
            std::lock_guard<std::mutex> lock(g_fake_mutex);
            levels = g_fake_levels;
        }
        std::string message;
        bool ok = apply_command(line, levels, controls, now_seconds(), message);
        if (ok)
        {
            std::lock_guard<std::mutex> lock(g_fake_mutex);
            g_fake_levels = levels;
        }
        if (!message.empty())
            std::cout << message << std::endl;
    }
    std::cout << "Input ended. Still sending the last values; press Ctrl+C to stop." << std::endl;
}

static void run_fake(Output &out, const Options &o, Controls &controls)
{
    std::thread(fake_reader, std::ref(controls)).detach();
    std::cout << "Fake mode: type 'ns ew' (e.g. 3 1), ped, night on|off, em ns|ew|off, then Enter (Ctrl+C to quit)." << std::endl;
    while (!g_stop)
    {
        std::array<int, 2> levels;
        {
            std::lock_guard<std::mutex> lock(g_fake_mutex);
            levels = g_fake_levels;
        }
        double now = now_seconds();
        out.send(levels[0], levels[1], current_flags(o, controls, now));
        double until = now + SEND_PERIOD;
        while (!g_stop && now_seconds() < until)
            sleep_micros(10000); // sleep in small steps so Ctrl+C is noticed quickly
    }
}

// ------------------------------------------------------------------------------------------ camera mode
static void run_camera(Output &out, const Options &o, Controls &controls, std::vector<double> thresholds, bool show)
{
    // Shared with the reading thread of a live camera: if that thread is stuck in a frozen camera when this function ends,
    // the capture object must stay alive (it is never destroyed; the program ends right afterwards).
    std::shared_ptr<cv::VideoCapture> cap_holder = std::make_shared<cv::VideoCapture>();
    cv::VideoCapture &cap = *cap_holder;
    bool is_file = !o.video.empty();
    if (is_file)
        cap.open(o.video);
    else
        cap.open(o.camera);
    if (!cap.isOpened())
    {
        std::string source = is_file ? o.video : std::to_string(o.camera);
        throw std::runtime_error("Could not open video source: " + source);
    }
    double fps = cap.get(cv::CAP_PROP_FPS);
    if (fps <= 0)
        fps = 30.0;

    ZoneMeter meter(o.learning_rate);
    NightDetector night_detector;
    int relearns_reported = 0;
    LevelHold holder(o.hold);
    double last_send = 0.0;
    std::array<int, 2> levels{0, 0};
    Recorder recorder(o.record, is_file, fps, std::cout); // only does something with --record
    Calibration calibration(o.calibrate_seconds, std::cout);

    if (!o.calibrate)
    {
        char settings[200];
        std::snprintf(settings, sizeof settings, "Settings: thresholds %g %g %g, hold %g s, learning rate %g, source %s", thresholds[0], thresholds[1],
                      thresholds[2], o.hold, o.learning_rate, is_file ? o.video.c_str() : ("camera " + std::to_string(o.camera)).c_str());
        std::cout << settings << std::endl;
        if (show)
            std::cout << "Keys in the picture window: p pedestrian button, n night mode, 1 / 2 emergency vehicle on NS / EW, q quit (or close the window)." << std::endl;
    }

    // A live camera is read on its own thread, so a frozen camera cannot freeze this loop (Ctrl+C keeps working).
    // A video file never blocks and is read directly, one frame at a time, at its own speed.
    std::unique_ptr<FrameSource> live;
    if (!is_file)
        live.reset(new FrameSource([cap_holder](cv::Mat &f)
                                   { return cap_holder->read(f); }));
    double last_frame_time = now_seconds();
    bool said_frozen = false;

    double next_frame_time = now_seconds(); // for playing video files at their own speed
    int frames_shown = 0;                   // frames drawn in the preview window
    while (!g_stop)
    {
        cv::Mat frame;
        if (is_file)
        {
            if (!cap.read(frame) || frame.empty())
            {
                std::cout << "End of the video. No more bytes are sent, so the board's watchdog takes over after 3 s." << std::endl;
                break;
            }
        }
        else
        {
            FrameSource::Result got = live->next(frame, 0.2);
            if (got == FrameSource::Result::Ended)
                throw std::runtime_error("The camera stopped delivering frames (unplugged?). Nothing is sent any more, so the board falls back to fixed timing after 3 s.");
            if (got == FrameSource::Result::TimedOut)
            {
                if (!said_frozen && now_seconds() - last_frame_time >= 2.0)
                {
                    std::cout << "No picture from the camera for 2 s (frozen?). Nothing is sent meanwhile, so the board falls back to fixed timing after 3 s. Still waiting; Ctrl+C stops." << std::endl;
                    said_frozen = true;
                }
                if (show)
                    cv::waitKey(1); // keep the preview window alive
                continue;
            }
            if (said_frozen)
                std::cout << "The camera delivers pictures again." << std::endl;
            said_frozen = false;
            last_frame_time = now_seconds();
        }

        recorder.add(frame, now_seconds());

        ZoneMeter::Result r = meter.update(frame);
        if (o.night_auto)
        {
            bool was_night = night_detector.night();
            if (night_detector.update(mean_brightness(frame), now_seconds()) != was_night)
                std::cout << (night_detector.night() ? "The picture is dark: night mode on." : "The picture is bright again: night mode off.") << std::endl;
            g_dark_night = night_detector.night();
        }

        if (meter.relearn_count() > relearns_reported)
        {
            relearns_reported = meter.relearn_count();
            std::cout << "The whole picture changed at once (light change?). Learning the background again; the levels stay as they were meanwhile." << std::endl;
        }
        if (meter.warming_up())
        {
            if (meter.relearn_count() == 0)
                levels = {1, 1}; // start-up: still learning the empty scene; announce the same level the board uses as its fallback, so nothing changes when real readings start
            // after a lighting change: keep the last levels until the new background is learned
        }
        else
        {
            levels = holder.update({to_level(meter.smooth[0], thresholds), to_level(meter.smooth[1], thresholds)}, now_seconds());
        }

        double now = now_seconds();
        if (o.calibrate)
        {
            if (calibration.update(meter, now))
            {
                calibration.print_result();
                break;
            }
        }
        else if (now - last_send >= SEND_PERIOD)
        {
            out.send(levels[0], levels[1], current_flags(o, controls, now));
            last_send = now;
        }

        if (show)
        {
            cv::Mat view = r.small.clone();
            cv::line(view, cv::Point(r.half, 0), cv::Point(r.half, view.rows), cv::Scalar(255, 255, 255), 1);
            cv::putText(view, "NS " + std::to_string(levels[0]), cv::Point(10, 20), cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(0, 255, 0), 2);
            cv::putText(view, "EW " + std::to_string(levels[1]), cv::Point(r.half + 10, 20), cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(0, 255, 0), 2);
            char reading[32]; // the raw reading the level is made from (compare with --thresholds)
            std::snprintf(reading, sizeof reading, "moving %.3f", meter.smooth[0]);
            cv::putText(view, reading, cv::Point(10, view.rows - 10), cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(0, 255, 255), 1);
            std::snprintf(reading, sizeof reading, "moving %.3f", meter.smooth[1]);
            cv::putText(view, reading, cv::Point(r.half + 10, view.rows - 10), cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(0, 255, 255), 1);
            std::string modes = controls.describe(now);
            if ((o.has_night_window || o.night_auto) && current_flags(o, controls, now).night && !controls.flags(now).night)
                modes += (modes.empty() ? "" : ", ") + std::string(g_dark_night ? "night (dark picture)" : "night (schedule)");
            if (!modes.empty())
                cv::putText(view, modes, cv::Point(10, 42), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 165, 255), 1);
            cv::Mat mask_bgr, both;
            cv::cvtColor(r.mask, mask_bgr, cv::COLOR_GRAY2BGR);
            cv::hconcat(view, mask_bgr, both);
            cv::imshow(PREVIEW_TITLE, both);
            int key = cv::waitKey(1) & 0xFF;
            if (key == 'q')
                break;
            if (preview_closed(++frames_shown))
            {
                std::cout << "Preview window closed: stopping." << std::endl;
                break;
            }
            if (key == 'p')
            {
                controls.press_ped(now);
                std::cout << "Pedestrian button pressed." << std::endl;
            }
            if (key == 'n')
            {
                controls.toggle_night();
                std::cout << "Night mode toggled." << std::endl;
            }
            if (key == '1')
            {
                controls.toggle_emergency(0);
                std::cout << "Emergency vehicle on NS toggled." << std::endl;
            }
            if (key == '2')
            {
                controls.toggle_emergency(1);
                std::cout << "Emergency vehicle on EW toggled." << std::endl;
            }
        }
        if (is_file)
        { // play video files in real time (with or without the preview window)
            next_frame_time += 1.0 / fps;
            double wait = next_frame_time - now_seconds();
            if (wait > 0)
                sleep_micros(static_cast<long>(wait * 1e6));
        }
    }
    recorder.finish();
    // The preview window is NOT closed here with cv::destroyAllWindows(): on some Linux setups OpenCV's window
    // code crashes (SIGSEGV) when the window is closed. main() ends the program right after cleanup
    // instead, and the operating system closes the window.
}

// ------------------------------------------------------------------------------------------ main
int main(int argc, char **argv)
{
    Options o = parse_options(argc, argv);

    if (o.list_cameras)
    {
        std::vector<std::string> cameras = list_cameras();
        if (cameras.empty())
            std::cout << "No cameras listed (the list only exists on Linux; on macOS and Windows try --camera 0, 1, ...).\n";
        for (const std::string &line : cameras)
            std::cout << line << "\n";
        return 0;
    }
    if (o.list_ports)
    {
        for (const std::string &line : list_serial_ports())
            std::cout << line << "\n";
        return 0;
    }
    if (o.fake && !o.video.empty())
        bad_usage("--fake and --video cannot be used together (--fake types the levels by hand, --video reads a clip)");
    if (o.fake && !o.record.empty())
        bad_usage("--record needs a camera or --video, not --fake");
    if (!o.fake && !o.no_window && !has_display())
    {
        std::cout << "No display found (SSH or a server?): running without the preview window, as with --no-window." << std::endl;
        o.no_window = true;
    }
    if (o.fake && o.night_auto)
        bad_usage("--night-auto needs a camera or --video (it measures the picture); with --fake type: night on");
    if (o.calibrate)
    {
        if (o.fake)
            bad_usage("--calibrate needs a camera or --video, not --fake");
        o.dry_run = true; // nothing is sent while calibrating
    }
    if (o.port.empty() && !o.dry_run)
    {
        std::cerr << "Give --port <device> (see --list-ports) or use --dry-run." << std::endl;
        return 1;
    }

    // Ctrl+C just sets a flag, so we can clean up and exit normally
#ifdef _WIN32
    std::signal(SIGINT, on_sigint);
#else
    struct sigaction sa{};
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr); // (no SA_RESTART: sleeping and reading are interrupted)
#endif

    int exit_code = 0;
    try
    {
        Output out(o.port, o.baud, o.dry_run, std::cout);
        Controls controls;
        if (o.fake)
        {
            std::cout << "Settings: keyboard mode, baud " << o.baud << std::endl;
            run_fake(out, o, controls);
        }
        else
        {
            std::vector<double> sorted = o.thresholds;
            std::sort(sorted.begin(), sorted.end());
            run_camera(out, o, controls, sorted, !o.no_window);
        }
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << std::endl;
        exit_code = 1;
    }
    // Everything is closed and flushed. Leave right away, without the normal program shutdown: it would tear down the
    // preview window (can crash, see run_camera) and could wait for a camera thread stuck in a frozen camera.
    std::cout.flush();
    std::cerr.flush();
    std::_Exit(exit_code);
}
