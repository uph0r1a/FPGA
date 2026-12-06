// Shared pieces of the camera programs (sender, tune_thresholds, test_sender).
// What sender, tune_thresholds and the tests share: the byte format, the level thresholds,
// LevelHold (steadies the levels), ZoneMeter (how much is moving in each half of the picture) and Output
// (sends the byte to the serial port, or prints it).
#pragma once

#include <array>
#include <functional>
#include <iosfwd>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/video/background_segm.hpp>
#include <opencv2/videoio.hpp>

#include "serial_port.hpp"

namespace cam
{

    constexpr double SEND_PERIOD = 0.5; // seconds between bytes (the FPGA watchdog expects a byte every few seconds)
    constexpr int WARMUP_FRAMES = 30;   // frames used by the background model to learn the empty scene
    constexpr double ALPHA = 0.3;       // smoothing: higher = reacts faster, lower = steadier
    // How fast the background model absorbs what it sees, per frame, after the warm-up, and how much of the model must
    // agree before something counts as background. Both are set so that a car stopped at the light stays "traffic" for
    // about 50 s at 30 fps (measured with a synthetic stopped car). OpenCV's defaults (automatic rate, ratio 0.9)
    // made it vanish after about 4 s, and the busiest road would then have been shown as empty.
    constexpr double LEARNING_RATE = 0.0005;
    constexpr double BACKGROUND_RATIO = 0.5;
    // If this fraction of the WHOLE picture is "moving" for this many frames in a row, it is not traffic: the light
    // changed (a cloud, a lamp switched on, the camera's auto-exposure). The background is then learned again.
    constexpr double GLOBAL_CHANGE_FRACTION = 0.6;
    constexpr int GLOBAL_CHANGE_FRAMES = 5;
    constexpr double CALIBRATION_SETTLE_SECONDS = 1.0; // readings this long after a change are ignored: the smoothing needs a moment to catch up

    // The special modes the byte can carry besides the two levels (see README, "The byte").
    struct Flags
    {
        bool emergency = false;    // bit 7: an emergency vehicle needs a road
        bool emergency_ew = false; // bit 6: ... and it is the EW road (false = NS). Only sent together with `emergency`.
        bool night = false;        // bit 5: night mode (flashing)
        bool ped = false;          // bit 4: the pedestrian button is held down
        bool operator==(const Flags &o) const { return emergency == o.emergency && emergency_ew == o.emergency_ew && night == o.night && ped == o.ped; }
    };

    // Two 2-bit levels and the flags -> one byte.
    //   bit 7 emergency, bit 6 emergency road (0 NS / 1 EW), bit 5 night, bit 4 pedestrian button,
    //   bits [3:2] = NS level, bits [1:0] = EW level.
    // Bit 6 is only ever set together with bit 7: the FPGA throws away bytes that break that rule.
    int pack(int ns, int ew, const Flags &flags = Flags{});

    // How long a pedestrian-button press is held in the byte stream (the FPGA reacts to the rising edge; several bytes per press are normal).
    constexpr double PED_HOLD_SECONDS = 1.2;

    // The operator's switches: night mode, emergency vehicle (which road), pedestrian button. Thread-safe (a keyboard thread
    // sets them, the sending loop reads them). Time is passed in, so tests can control it.
    class Controls
    {
    public:
        void set_night(bool on);
        void toggle_night();
        void set_emergency(int road);    // -1 = none, 0 = NS, 1 = EW
        void toggle_emergency(int road); // same road again = switch off
        void press_ped(double now);      // the button counts as held for PED_HOLD_SECONDS from `now`
        Flags flags(double now) const;
        std::string describe(double now) const; // e.g. "night, emergency NS" (empty when nothing is on)

    private:
        mutable std::mutex mutex_;
        bool night_ = false;
        int emergency_ = -1;
        double ped_until_ = -1.0;
    };

    // One typed command of the keyboard (fake) mode:  "3 1" = levels,  "ped",  "night on|off",  "em ns|ew|off".
    // Returns false (and a help text in `message`) if the line is not understood. Changes `levels` and/or `controls`.
    bool apply_command(const std::string &line, std::array<int, 2> &levels, Controls &controls, double now, std::string &message);

    // Night mode from the picture: it is night when the camera image has been dark for a while, day again when it has been bright for a
    // while. The two limits are different (hysteresis) and the state only flips after the brightness stayed beyond the limit for the whole
    // time, so a hand over the lens, headlights or a passing shadow do not switch it. Time is passed in, so tests can control it.
    class NightDetector
    {
    public:
        static constexpr double DARK_BELOW = 40.0; // mean grey level 0-255 (0 = black)
        static constexpr double BRIGHT_ABOVE = 70.0;
        static constexpr double HOLD_SECONDS = 10.0;
        bool update(double brightness, double now); // returns the night state after this reading
        bool night() const { return night_; }

    private:
        bool night_ = false;
        double since_ = -1.0; // start of the current run of "beyond the limit" readings, -1 = none
    };
    double mean_brightness(const cv::Mat &frame); // average grey level of a picture, 0-255

    // Night schedule for sender --night HH:MM-HH:MM (local time). A window may cross midnight (22:00-06:00).
    struct NightWindow
    {
        int start_minute = 0; // minutes after midnight
        int end_minute = 0;
    };
    bool parse_night_window(const std::string &text, NightWindow &out);
    bool in_night_window(const NightWindow &w, int minute_of_day);

    // Fraction of moving pixels (0..1) -> level 0..3 (how many thresholds it reaches).
    int to_level(double fraction, const std::vector<double> &thresholds);

    // The thresholds for levels 1, 2, 3 from readings taken while the scene was empty (idle) and while it was as busy as
    // it should ever count (busy). Used by tune_thresholds (from a clip) and by sender --calibrate (live).
    // floor_out / top_out receive the two numbers the thresholds are based on (for printing).
    std::vector<double> thresholds_from_readings(const std::vector<double> &idle, const std::vector<double> &busy, double &floor_out, double &top_out);

    // Steadies a level: it goes UP at once but only goes DOWN after the lower reading has lasted `hold` seconds.
    // With hold = 0 it passes the readings through unchanged.
    class LevelHold
    {
    public:
        explicit LevelHold(double hold);
        std::array<int, 2> update(const std::array<int, 2> &raw, double now);

    private:
        double hold_;
        std::array<int, 2> level_{0, 0};
        std::array<std::optional<double>, 2> below_since_; // when the reading first dropped below the current level
    };

    // Frame in, "how much is moving in each half" out. Shared by sender and tune_thresholds so both always
    // measure exactly the same way.
    class ZoneMeter
    {
    public:
        struct Result
        {
            cv::Mat small; // the frame, shrunk to 320x240
            cv::Mat mask;  // the motion mask (white = moving)
            int half;      // x of the split line
        };

        explicit ZoneMeter(double learning_rate = LEARNING_RATE);
        bool warming_up() const { return frame_no_ <= WARMUP_FRAMES; } // true while the background model is still learning
        int relearn_count() const { return relearn_count_; }           // how many times a lighting change made it start over
        Result update(const cv::Mat &frame);                           // feed one camera frame; smooth is updated

        std::array<double, 2> smooth{0.0, 0.0}; // smoothed fraction of moving pixels: [NS (left half), EW (right half)]

    private:
        cv::Ptr<cv::BackgroundSubtractorMOG2> bg_;
        cv::Mat kernel_;
        int frame_no_ = 0;
        double learning_rate_;
        int global_change_frames_ = 0; // frames in a row with almost the whole picture "moving"
        int relearn_count_ = 0;
    };

    // sender --calibrate: asks for an EMPTY scene, then for BUSY traffic, and works out the thresholds from the readings.
    // `now` (seconds, any clock) is passed in so tests can drive it with made-up time.
    class Calibration
    {
    public:
        Calibration(double seconds, std::ostream &out) : seconds_(seconds), out_(out) {}
        bool update(const ZoneMeter &meter, double now); // call for every frame; true when finished
        void print_result() const;                       // prints the readings and the "Use: --thresholds ..." line
        bool has_result() const { return !idle_.empty() && !busy_.empty(); }
        std::vector<double> thresholds() const; // valid when has_result()

    private:
        enum Phase
        {
            LEARNED,
            EMPTY,
            BUSY
        };
        double seconds_;
        std::ostream &out_;
        Phase phase_ = LEARNED;
        double phase_start_ = 0;
        bool said_learning_ = false;
        std::vector<double> idle_, busy_;
    };

    // Reads frames of a LIVE camera on a background thread. Reading from a frozen camera (driver stuck, USB hiccup) can
    // block for a very long time; with this the main loop still wakes up every `timeout` seconds, so it can see Ctrl+C,
    // report the stall, and keep going. `read_frame` is called repeatedly on the thread: it fills the picture and returns
    // false when the camera is gone. If it never returns, the thread is simply left behind when the program ends.
    class FrameSource
    {
    public:
        enum class Result
        {
            GotFrame,
            TimedOut,
            Ended
        };
        explicit FrameSource(std::function<bool(cv::Mat &)> read_frame);
        ~FrameSource(); // does not wait for a blocked thread
        Result next(cv::Mat &frame, double timeout_seconds);

    private:
        struct Shared;
        std::shared_ptr<Shared> shared_;
    };

    // sender --record: saves the camera picture. A live camera often does not run at the frame rate it reports, and a clip
    // with the wrong rate plays too fast or too slow (which would spoil tune_thresholds). So for a live camera
    // (known_fps = false) the first 30 frames are kept in memory, the real frame rate is measured from the times
    // passed to add(), and only then is the file opened. An empty path makes everything a no-op.
    class Recorder
    {
    public:
        Recorder(const std::string &path, bool known_fps, double fps, std::ostream &out) : path_(path), fps_(fps), measure_(!known_fps), out_(out) {}
        ~Recorder();
        void add(const cv::Mat &frame, double now);
        void finish(); // a short run: use what was measured so far

    private:
        static constexpr std::size_t MEASURE_FRAMES = 30;
        void open(cv::Size size);
        void open_and_flush();
        std::string path_;
        double fps_;
        bool measure_;
        std::ostream &out_;
        cv::VideoWriter writer_;
        std::vector<cv::Mat> pending_;
        double first_time_ = 0, last_time_ = 0;
    };

    // Sends the byte to the serial port, or just prints it in dry-run mode.
    class Output
    {
    public:
        // Throws std::runtime_error with a friendly message if the port cannot be opened.
        Output(const std::string &port, int baud, bool dry_run, std::ostream &log);
        // If the connection is lost (board unplugged) this does NOT throw: it says so, drops the bytes and tries to
        // reconnect once a second, so the program keeps running and picks up again when the board is back.
        void send(int ns, int ew, const Flags &flags = Flags{});

    private:
        void try_to_reconnect();
        std::string port_;
        int baud_;
        bool dry_run_;
        double next_retry_ = 0; // steady-clock seconds; 0 = connected
        std::unique_ptr<SerialPort> serial_;
        std::ostream &log_;
        int last_printed_ = -1;
    };

    // Makes a small test video with known "traffic" (see synthetic_video.cpp). Also writes <path without extension>.truth.csv.
    void make_synthetic_video(const std::string &path);

} // namespace cam
