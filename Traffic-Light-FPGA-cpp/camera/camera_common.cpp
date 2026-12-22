#include "camera_common.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <stdexcept>

#include <opencv2/imgproc.hpp>

namespace cam
{

    static double steady_seconds()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    int pack(int ns, int ew, const Flags &f)
    {
        int b = ((ns & 3) << 2) | (ew & 3);
        if (f.ped)
            b |= 0x10;
        if (f.night)
            b |= 0x20;
        if (f.emergency)
        {
            b |= 0x80;
            if (f.emergency_ew)
                b |= 0x40; // never set without bit 7: that combination is "garbage" to the FPGA
        }
        return b;
    }

    // ---------------------------------------------------------------------------------------- Controls
    void Controls::set_night(bool on)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        night_ = on;
    }
    void Controls::toggle_night()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        night_ = !night_;
    }
    void Controls::set_emergency(int road)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        emergency_ = (road == 0 || road == 1) ? road : -1;
    }
    void Controls::toggle_emergency(int road)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        emergency_ = (emergency_ == road) ? -1 : road;
    }
    void Controls::press_ped(double now)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ped_until_ = now + PED_HOLD_SECONDS;
    }

    Flags Controls::flags(double now) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        Flags f;
        f.night = night_;
        f.emergency = emergency_ >= 0;
        f.emergency_ew = emergency_ == 1;
        f.ped = now < ped_until_;
        return f;
    }

    std::string Controls::describe(double now) const
    {
        Flags f = flags(now);
        std::string text;
        auto add = [&](const std::string &what)
        { text += (text.empty() ? "" : ", ") + what; };
        if (f.emergency)
            add(f.emergency_ew ? "emergency EW" : "emergency NS");
        if (f.night)
            add("night");
        if (f.ped)
            add("pedestrian button");
        return text;
    }

    bool apply_command(const std::string &line, std::array<int, 2> &levels, Controls &controls, double now, std::string &message)
    {
        static const char *HELP = "Type: two numbers 0-3 (e.g. 3 1 = NS 3, EW 1), ped, night on|off, em ns|ew|off";
        std::vector<std::string> words;
        {
            std::string w;
            for (char c : line + " ")
            {
                if (c == ' ' || c == '\t' || c == '\r')
                {
                    if (!w.empty())
                        words.push_back(w);
                    w.clear();
                }
                else
                    w += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
        }
        message.clear();
        if (words.size() == 2 && words[0].size() == 1 && words[1].size() == 1 && words[0][0] >= '0' && words[0][0] <= '3' && words[1][0] >= '0' && words[1][0] <= '3')
        {
            levels = {words[0][0] - '0', words[1][0] - '0'};
            return true;
        }
        if (words.size() == 1 && (words[0] == "ped" || words[0] == "walk"))
        {
            controls.press_ped(now);
            message = "Pedestrian button pressed.";
            return true;
        }
        if (words.size() == 2 && words[0] == "night" && (words[1] == "on" || words[1] == "off"))
        {
            controls.set_night(words[1] == "on");
            message = std::string("Night mode ") + words[1] + ".";
            return true;
        }
        if (words.size() == 2 && (words[0] == "em" || words[0] == "emergency") && (words[1] == "ns" || words[1] == "ew" || words[1] == "off"))
        {
            controls.set_emergency(words[1] == "ns" ? 0 : words[1] == "ew" ? 1
                                                                           : -1);
            message = words[1] == "off" ? "Emergency vehicle gone." : "Emergency vehicle on " + std::string(words[1] == "ns" ? "NS" : "EW") + ".";
            return true;
        }
        message = HELP;
        return false;
    }

    bool NightDetector::update(double brightness, double now)
    {
        bool wants_flip = night_ ? brightness > BRIGHT_ABOVE : brightness < DARK_BELOW;
        if (!wants_flip)
            since_ = -1.0;
        else if (since_ < 0)
            since_ = now;
        if (wants_flip && now - since_ >= HOLD_SECONDS)
        {
            night_ = !night_;
            since_ = -1.0;
        }
        return night_;
    }

    double mean_brightness(const cv::Mat &frame)
    {
        if (frame.empty())
            return 0.0;
        cv::Mat grey;
        if (frame.channels() == 1)
            grey = frame;
        else
            cv::cvtColor(frame, grey, cv::COLOR_BGR2GRAY);
        return cv::mean(grey)[0];
    }

    bool parse_night_window(const std::string &text, NightWindow &out)
    {
        int h1, m1, h2, m2;
        char extra;
        if (std::sscanf(text.c_str(), "%d:%d-%d:%d%c", &h1, &m1, &h2, &m2, &extra) != 4)
            return false;
        if (h1 < 0 || h1 > 23 || h2 < 0 || h2 > 23 || m1 < 0 || m1 > 59 || m2 < 0 || m2 > 59)
            return false;
        out.start_minute = h1 * 60 + m1;
        out.end_minute = h2 * 60 + m2;
        return out.start_minute != out.end_minute;
    }

    bool in_night_window(const NightWindow &w, int minute)
    {
        if (w.start_minute < w.end_minute)
            return minute >= w.start_minute && minute < w.end_minute;
        return minute >= w.start_minute || minute < w.end_minute; // crosses midnight
    }

    int to_level(double fraction, const std::vector<double> &thresholds)
    {
        int level = 0;
        for (double t : thresholds)
        {
            if (fraction >= t)
                level++;
        }
        return level;
    }

    std::vector<double> thresholds_from_readings(const std::vector<double> &idle, const std::vector<double> &busy, double &floor_out, double &top_out)
    {
        const double MIN_T1 = 0.002; // smallest sensible first threshold (fraction of the zone that moves)
        floor_out = *std::max_element(idle.begin(), idle.end());
        std::vector<double> sorted = busy;
        std::sort(sorted.begin(), sorted.end());
        std::size_t n = sorted.size();
        top_out = (n % 2 == 1) ? sorted[n / 2] : (sorted[n / 2 - 1] + sorted[n / 2]) / 2.0; // the median
        double t1 = std::max(floor_out * 1.3, MIN_T1);                                      // just above the biggest "nothing is happening" reading
        double t3 = std::max(top_out * 0.7, t1 * 2.5);                                      // the top level starts a bit below a typical "very busy" reading
        double t2 = std::sqrt(std::max(t1, 1e-6) * std::max(t3, 1e-6));                     // level 2 in the middle (log scale)
        return {t1, t2, t3};
    }

    // ---------------------------------------------------------------------------------------- LevelHold
    LevelHold::LevelHold(double hold) : hold_(hold) {}

    std::array<int, 2> LevelHold::update(const std::array<int, 2> &raw, double now)
    {
        for (int i = 0; i < 2; i++)
        {
            if (raw[i] >= level_[i])
            {
                level_[i] = raw[i];
                below_since_[i].reset();
            }
            else
            {
                if (!below_since_[i])
                    below_since_[i] = now;
                if (now - *below_since_[i] >= hold_)
                {
                    level_[i] = raw[i];
                    below_since_[i].reset();
                }
            }
        }
        return level_;
    }

    // ---------------------------------------------------------------------------------------- ZoneMeter
    static cv::Ptr<cv::BackgroundSubtractorMOG2> new_background_model()
    {
        cv::Ptr<cv::BackgroundSubtractorMOG2> model = cv::createBackgroundSubtractorMOG2(200, 32, false); // history, variance threshold, no shadow detection
        model->setBackgroundRatio(BACKGROUND_RATIO);
        return model;
    }

    ZoneMeter::ZoneMeter(double learning_rate)
        : bg_(new_background_model()), kernel_(cv::Mat::ones(3, 3, CV_8U)), learning_rate_(learning_rate) {}

    ZoneMeter::Result ZoneMeter::update(const cv::Mat &frame)
    {
        frame_no_++;
        Result r;
        cv::resize(frame, r.small, cv::Size(320, 240)); // smaller = faster, less noise
        cv::Mat gray;
        if (r.small.channels() == 1)
            gray = r.small.clone(); // a grey camera
        else
            cv::cvtColor(r.small, gray, r.small.channels() == 4 ? cv::COLOR_BGRA2GRAY : cv::COLOR_BGR2GRAY);
        cv::GaussianBlur(gray, gray, cv::Size(5, 5), 0);
        cv::Mat foreground;
        bg_->apply(gray, foreground, warming_up() ? -1.0 : learning_rate_); // -1 = OpenCV's own fast rate while learning the empty scene
        cv::morphologyEx(foreground, r.mask, cv::MORPH_OPEN, kernel_);      // remove specks

        if (r.small.channels() != 3)
            cv::cvtColor(r.small, r.small, r.small.channels() == 4 ? cv::COLOR_BGRA2BGR : cv::COLOR_GRAY2BGR); // the preview draws in colour
        r.half = r.mask.cols / 2;
        cv::Mat zones[2] = {r.mask.colRange(0, r.half), r.mask.colRange(r.half, r.mask.cols)}; // NS, EW
        for (int i = 0; i < 2; i++)
        {
            double fraction = static_cast<double>(cv::countNonZero(zones[i])) / static_cast<double>(zones[i].total());
            smooth[i] = ALPHA * fraction + (1 - ALPHA) * smooth[i];
        }

        // The whole picture changed at once: not traffic, the light changed. Learn the background again.
        double whole = static_cast<double>(cv::countNonZero(r.mask)) / static_cast<double>(r.mask.total());
        if (!warming_up() && whole >= GLOBAL_CHANGE_FRACTION)
            global_change_frames_++;
        else
            global_change_frames_ = 0;
        if (global_change_frames_ >= GLOBAL_CHANGE_FRAMES)
        {
            bg_ = new_background_model();
            frame_no_ = 0;
            global_change_frames_ = 0;
            smooth = {0.0, 0.0};
            relearn_count_++;
        }
        return r;
    }

    // ---------------------------------------------------------------------------------------- Calibration
    bool Calibration::update(const ZoneMeter &meter, double now)
    {
        if (meter.warming_up())
        {
            if (!said_learning_)
            {
                out_ << "Learning the background: keep the camera view EMPTY and still..." << std::endl;
                said_learning_ = true;
            }
            return false;
        }
        if (phase_ == LEARNED)
        {
            out_ << "Recording the EMPTY scene for " << seconds_ << " s. Keep it empty." << std::endl;
            phase_ = EMPTY;
            phase_start_ = now;
        }
        if (phase_ == EMPTY)
        {
            if (now - phase_start_ >= CALIBRATION_SETTLE_SECONDS)
            { // just after the warm-up the readings are not steady yet
                idle_.push_back(meter.smooth[0]);
                idle_.push_back(meter.smooth[1]);
            }
            if (now - phase_start_ >= seconds_)
            {
                out_ << "NOW make traffic for " << seconds_ << " s: move things in BOTH halves, as busy as it should ever count." << std::endl;
                phase_ = BUSY;
                phase_start_ = now;
            }
        }
        else if (phase_ == BUSY)
        {
            if (now - phase_start_ >= CALIBRATION_SETTLE_SECONDS)
            {
                busy_.push_back(meter.smooth[0]);
                busy_.push_back(meter.smooth[1]);
            }
            if (now - phase_start_ >= seconds_)
                return true;
        }
        return false;
    }

    std::vector<double> Calibration::thresholds() const
    {
        if (!has_result())
            return {};
        double floor_value = 0, top = 0;
        return thresholds_from_readings(idle_, busy_, floor_value, top);
    }

    void Calibration::print_result() const
    {
        if (!has_result())
        {
            out_ << "Calibration did not get enough frames." << std::endl;
            return;
        }
        double floor_value = 0, top = 0;
        std::vector<double> t = thresholds_from_readings(idle_, busy_, floor_value, top);
        char line[200];
        std::snprintf(line, sizeof line, "empty scene: highest reading %.4f   |   busy scene: typical reading %.4f", floor_value, top);
        out_ << line << std::endl;
        if (top < floor_value * 2)
            out_ << "WARNING: the busy and empty readings are close together. Improve the light or camera angle, or move more things." << std::endl;
        std::snprintf(line, sizeof line, "Use:  --thresholds %.5f %.5f %.5f", t[0], t[1], t[2]);
        out_ << line << std::endl;
    }

    // ---------------------------------------------------------------------------------------- FrameSource
    // If the main loop is slower than the camera, only the newest few pictures are kept (like a camera driver does):
    // the controller must act on what is happening NOW, not on a backlog.
    static const std::size_t MAX_WAITING_FRAMES = 8;

    struct FrameSource::Shared
    {
        std::mutex lock;
        std::condition_variable changed;
        std::deque<cv::Mat> frames; // oldest first
        bool ended = false;
        bool stop = false;
    };

    FrameSource::FrameSource(std::function<bool(cv::Mat &)> read_frame) : shared_(std::make_shared<Shared>())
    {
        std::shared_ptr<Shared> shared = shared_; // the thread keeps its own copy: it may outlive this object
        std::thread([shared, read_frame]()
                    {
        for (;;) {
            cv::Mat frame;
            bool ok = read_frame(frame) && !frame.empty();
            std::lock_guard<std::mutex> guard(shared->lock);
            if (shared->stop) return;
            if (!ok) shared->ended = true;
            else {
                shared->frames.push_back(frame);
                if (shared->frames.size() > MAX_WAITING_FRAMES) shared->frames.pop_front();
            }
            shared->changed.notify_all();
            if (!ok) return;
        } })
            .detach();
    }

    FrameSource::~FrameSource()
    {
        std::lock_guard<std::mutex> guard(shared_->lock);
        shared_->stop = true;
    }

    FrameSource::Result FrameSource::next(cv::Mat &frame, double timeout_seconds)
    {
        std::unique_lock<std::mutex> guard(shared_->lock);
        shared_->changed.wait_for(guard, std::chrono::duration<double>(timeout_seconds),
                                  [&]
                                  { return !shared_->frames.empty() || shared_->ended; });
        if (!shared_->frames.empty())
        {
            frame = shared_->frames.front();
            shared_->frames.pop_front();
            return Result::GotFrame;
        }
        return shared_->ended ? Result::Ended : Result::TimedOut;
    }

    // ---------------------------------------------------------------------------------------- Recorder
    Recorder::~Recorder()
    {
        try
        {
            finish();
        }
        catch (...)
        {
        } // also when the run ends with an error: keep what was recorded
    }

    void Recorder::add(const cv::Mat &frame, double now)
    {
        if (path_.empty())
            return;
        if (!writer_.isOpened() && measure_)
        {
            pending_.push_back(frame.clone());
            if (pending_.size() == 1)
                first_time_ = now;
            last_time_ = now;
            if (pending_.size() >= MEASURE_FRAMES)
                open_and_flush();
            return;
        }
        if (!writer_.isOpened())
            open(frame.size());
        writer_.write(frame);
    }

    void Recorder::finish()
    {
        if (!pending_.empty())
            open_and_flush();
    }

    void Recorder::open(cv::Size size)
    {
        writer_.open(path_, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), fps_, size);
        if (!writer_.isOpened())
            throw std::runtime_error("Could not create the video file " + path_);
        out_ << "Recording the picture to " << path_ << " (" << fps_ << " fps)" << std::endl;
    }

    void Recorder::open_and_flush()
    {
        if (pending_.size() >= 2 && last_time_ > first_time_)
            fps_ = static_cast<double>(pending_.size() - 1) / (last_time_ - first_time_);
        open(pending_.front().size());
        for (const cv::Mat &f : pending_)
            writer_.write(f);
        pending_.clear();
    }

    // ---------------------------------------------------------------------------------------- Output
    Output::Output(const std::string &port, int baud, bool dry_run, std::ostream &log) : log_(log)
    {
        port_ = port;
        baud_ = baud;
        dry_run_ = dry_run;
        if (dry_run)
            return;
        try
        {
            serial_.reset(SerialPort::open(port, baud));
        }
        catch (const std::runtime_error &e)
        {
            bool is_socket = port.rfind("socket://", 0) == 0;
            std::string hint = is_socket
                                   ? "Is the virtual board running? Start it first, in another terminal:  virtual_board/bin/virtual_board"
                                   : "Check the port name (camera/bin/sender --list-ports) and that no other program has the port open. For the virtual board use socket://localhost:7777.";
            throw std::runtime_error("Could not open " + port + ": " + e.what() + "\n" + hint);
        }
    }

    void Output::try_to_reconnect()
    {
        if (steady_seconds() < next_retry_)
            return;
        try
        {
            serial_.reset(SerialPort::open(port_, baud_));
            log_ << "Connected to " << port_ << " again." << std::endl;
            last_printed_ = -1; // print the current byte again
        }
        catch (const std::runtime_error &)
        {
            next_retry_ = steady_seconds() + 1.0;
        }
    }

    void Output::send(int ns, int ew, const Flags &flags)
    {
        int b = pack(ns, ew, flags);
        if (!dry_run_ && !serial_)
            try_to_reconnect();
        if (serial_)
        {
            try
            {
                serial_->write_byte(static_cast<std::uint8_t>(b));
            }
            catch (const std::runtime_error &e)
            {
                serial_.reset();
                next_retry_ = steady_seconds() + 1.0;
                log_ << "Lost the connection to " << port_ << " (" << e.what() << "). Still running; trying again every second." << std::endl;
            }
        }
        if (b != last_printed_)
        { // only print when something changes
            char bits[9];
            for (int i = 0; i < 8; i++)
                bits[i] = ((b >> (7 - i)) & 1) ? '1' : '0';
            bits[8] = '\0';
            std::string modes;
            if (flags.emergency)
                modes += flags.emergency_ew ? "  EMERGENCY EW" : "  EMERGENCY NS";
            if (flags.night)
                modes += "  NIGHT";
            if (flags.ped)
                modes += "  PEDESTRIAN";
            char line[96];
            std::snprintf(line, sizeof line, "NS=%d EW=%d  byte=0x%02X (%s)", ns, ew, b, bits);
            log_ << line << modes << std::endl; // endl flushes
            last_printed_ = b;
        }
    }

} // namespace cam
