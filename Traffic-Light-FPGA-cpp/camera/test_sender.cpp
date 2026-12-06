// Tests for the camera code that need no board and no camera:   camera/bin/test_sender
// (or just ./run_tests.sh from the project folder).
//
//   - the byte format (must match src/watchdog.sv: bits 3:2 = NS level, bits 1:0 = EW level, upper nibble 0)
//   - the level thresholds
//   - LevelHold (the steadying of the levels)
//   - the dry-run output
//   - ZoneMeter on a generated video with known traffic: the busy zone must read higher than the idle one
#include "platform.hpp"

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#endif

#include <algorithm>
#include <atomic>
#include <thread>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <functional>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include "camera_common.hpp"

using namespace cam;

// ------------------------------------------------------------------------------ a tiny test framework
struct TestCase
{
    std::string name;
    std::function<void()> body;
};
static std::vector<TestCase> &all_tests()
{
    static std::vector<TestCase> tests;
    return tests;
}
struct Registrar
{
    Registrar(const char *name, std::function<void()> body) { all_tests().push_back({name, body}); }
};
static int g_failures_in_this_test = 0;

#define TEST(name)                                  \
    static void name();                             \
    static Registrar registrar_##name(#name, name); \
    static void name()

#define CHECK(condition)                                                   \
    do                                                                     \
    {                                                                      \
        if (!(condition))                                                  \
        {                                                                  \
            std::printf("    FAILED line %d: %s\n", __LINE__, #condition); \
            g_failures_in_this_test++;                                     \
        }                                                                  \
    } while (0)

#define CHECK_EQ(a, b)                                                                                                              \
    do                                                                                                                              \
    {                                                                                                                               \
        auto va = (a);                                                                                                              \
        auto vb = (b);                                                                                                              \
        if (!(va == vb))                                                                                                            \
        {                                                                                                                           \
            std::printf("    FAILED line %d: %s == %s   (%s is %g, %s is %g)\n", __LINE__, #a, #b, #a, (double)va, #b, (double)vb); \
            g_failures_in_this_test++;                                                                                              \
        }                                                                                                                           \
    } while (0)

using Levels = std::array<int, 2>;

// ------------------------------------------------------------------------------ TestByteFormat
TEST(ByteFormat_example_from_the_plan) { CHECK_EQ(pack(3, 1), 0b0000'1101); }

TEST(ByteFormat_all_16_combinations_round_trip)
{
    std::set<int> seen;
    for (int ns = 0; ns < 4; ns++)
    {
        for (int ew = 0; ew < 4; ew++)
        {
            int b = pack(ns, ew);
            CHECK_EQ(b >> 4, 0);        // no flags: the upper nibble is 0
            CHECK_EQ((b >> 2) & 3, ns); // how watchdog.sv decodes it
            CHECK_EQ(b & 3, ew);
            seen.insert(b);
        }
    }
    CHECK_EQ(seen.size(), 16u);
}

TEST(ByteFormat_out_of_range_levels_cannot_set_upper_bits) { CHECK_EQ(pack(7, 5) >> 4, 0); }

TEST(ByteFormat_flags_land_on_the_right_bits)
{
    Flags f;
    CHECK_EQ(pack(2, 1, f), 0b0000'1001);
    f.ped = true;
    CHECK_EQ(pack(2, 1, f), 0b0001'1001);
    f.night = true;
    CHECK_EQ(pack(2, 1, f), 0b0011'1001);
    f.emergency = true;
    CHECK_EQ(pack(2, 1, f), 0b1011'1001); // emergency on NS: bit 6 stays 0
    f.emergency_ew = true;
    CHECK_EQ(pack(2, 1, f), 0b1111'1001);
}

TEST(ByteFormat_the_road_bit_is_never_set_without_the_emergency_bit)
{ // the FPGA throws such a byte away
    for (int mask = 0; mask < 16; mask++)
    {
        Flags f;
        f.emergency = mask & 1;
        f.emergency_ew = mask & 2;
        f.night = mask & 4;
        f.ped = mask & 8;
        for (int ns = 0; ns < 4; ns++)
            for (int ew = 0; ew < 4; ew++)
            {
                int b = pack(ns, ew, f);
                CHECK(!((b & 0x40) && !(b & 0x80)));
                CHECK_EQ((b >> 2) & 3, ns);
                CHECK_EQ(b & 3, ew);
            }
    }
}

// ------------------------------------------------------------------------------ TestControls
TEST(Controls_pedestrian_button_is_held_for_a_while_then_released)
{
    Controls c;
    CHECK(!c.flags(0).ped);
    c.press_ped(10.0);
    CHECK(c.flags(10.0).ped);
    CHECK(c.flags(10.0 + PED_HOLD_SECONDS - 0.01).ped);
    CHECK(!c.flags(10.0 + PED_HOLD_SECONDS + 0.01).ped);
    CHECK(PED_HOLD_SECONDS > 2 * SEND_PERIOD); // at least two bytes carry every press
}

TEST(Controls_night_and_emergency_switches)
{
    Controls c;
    c.toggle_night();
    CHECK(c.flags(0).night);
    c.toggle_night();
    CHECK(!c.flags(0).night);
    c.toggle_emergency(0);
    CHECK(c.flags(0).emergency && !c.flags(0).emergency_ew);
    c.toggle_emergency(1); // the other road: switches over
    CHECK(c.flags(0).emergency && c.flags(0).emergency_ew);
    c.toggle_emergency(1); // same road again: off
    CHECK(!c.flags(0).emergency);
    c.set_emergency(1);
    CHECK(c.describe(0).find("emergency EW") != std::string::npos);
    c.set_emergency(-1);
    CHECK(c.describe(0).empty());
}

TEST(Commands_of_the_keyboard_mode)
{
    Controls c;
    Levels lv{0, 0};
    std::string msg;
    CHECK(apply_command("3 1", lv, c, 0, msg));
    CHECK_EQ(lv[0], 3);
    CHECK_EQ(lv[1], 1);
    CHECK(apply_command("  2   0 ", lv, c, 0, msg));
    CHECK_EQ(lv[0], 2);
    CHECK_EQ(lv[1], 0);
    CHECK(apply_command("PED", lv, c, 5.0, msg));
    CHECK(c.flags(5.1).ped);
    CHECK(apply_command("night on", lv, c, 0, msg));
    CHECK(c.flags(0).night);
    CHECK(apply_command("night off", lv, c, 0, msg));
    CHECK(!c.flags(0).night);
    CHECK(apply_command("em ew", lv, c, 0, msg));
    CHECK(c.flags(0).emergency && c.flags(0).emergency_ew);
    CHECK(apply_command("em ns", lv, c, 0, msg));
    CHECK(c.flags(0).emergency && !c.flags(0).emergency_ew);
    CHECK(apply_command("em off", lv, c, 0, msg));
    CHECK(!c.flags(0).emergency);
    // nonsense changes nothing and explains itself
    lv = {1, 1};
    for (const char *bad : {"4 1", "3", "3 1 2", "night", "night maybe", "em", "em up", "hello", ""})
    {
        CHECK(!apply_command(bad, lv, c, 0, msg));
        CHECK(!msg.empty());
        CHECK_EQ(lv[0], 1);
        CHECK_EQ(lv[1], 1);
    }
    CHECK(!c.flags(0).night && !c.flags(0).emergency);
}

TEST(NightWindow_parsing_and_membership)
{
    NightWindow w;
    CHECK(parse_night_window("22:00-06:00", w));
    CHECK_EQ(w.start_minute, 22 * 60);
    CHECK_EQ(w.end_minute, 6 * 60);
    CHECK(in_night_window(w, 23 * 60));
    CHECK(in_night_window(w, 0));
    CHECK(in_night_window(w, 5 * 60 + 59));
    CHECK(!in_night_window(w, 6 * 60));
    CHECK(!in_night_window(w, 12 * 60));
    CHECK(in_night_window(w, 22 * 60));
    CHECK(!in_night_window(w, 21 * 60 + 59));
    CHECK(parse_night_window("01:30-04:15", w)); // does not cross midnight
    CHECK(in_night_window(w, 2 * 60));
    CHECK(!in_night_window(w, 4 * 60 + 15));
    CHECK(!in_night_window(w, 23 * 60));
    for (const char *bad : {"", "22:00", "22:00-22:00", "24:00-06:00", "22:60-06:00", "22-06", "22:00-06:00x", "a:b-c:d"})
        CHECK(!parse_night_window(bad, w));
}

// ------------------------------------------------------------------------------ TestNightDetector
TEST(NightDetector_needs_the_dark_to_last_before_it_flips)
{
    NightDetector d;
    for (double t = 0; t < 30; t += 0.5)
        CHECK(!d.update(120, t)); // bright: day
    double t = 30;
    for (; t < 30 + NightDetector::HOLD_SECONDS - 0.6; t += 0.5)
        CHECK(!d.update(10, t));                                  // dark, but not for long enough yet
    CHECK(!d.update(10, t + 0.0));                                // (still just below the hold time)
    CHECK(d.update(10, 30 + NightDetector::HOLD_SECONDS + 0.01)); // now it is night
}

TEST(NightDetector_a_short_darkness_does_not_count)
{
    NightDetector d;
    for (double t = 0; t < 60; t += 0.5)
    {
        double brightness = std::fmod(t, 12.0) < 8.0 ? 10 : 120; // 8 s dark, 4 s bright, over and over: never 10 s in a row
        CHECK(!d.update(brightness, t));
    }
}

TEST(NightDetector_hysteresis_and_the_way_back_to_day)
{
    NightDetector d;
    for (double t = 0; t <= 11; t += 0.5)
        d.update(10, t);
    CHECK(d.night());
    for (double t = 12; t < 60; t += 0.5)
        CHECK(d.update(55, t)); // between the two limits: stays night
    for (double t = 60; t < 60 + NightDetector::HOLD_SECONDS - 0.4; t += 0.5)
        CHECK(d.update(150, t));
    CHECK(!d.update(150, 60 + NightDetector::HOLD_SECONDS + 0.1)); // bright for long enough: day again
    CHECK(!d.update(55, 100));                                     // and 55 does not bring night back
}

TEST(MeanBrightness_of_grey_and_colour_pictures)
{
    cv::Mat grey(20, 20, CV_8UC1, cv::Scalar(100));
    CHECK(std::abs(mean_brightness(grey) - 100.0) < 1e-9);
    cv::Mat black(20, 20, CV_8UC3, cv::Scalar(0, 0, 0)), white(20, 20, CV_8UC3, cv::Scalar(255, 255, 255));
    CHECK(mean_brightness(black) < 1e-9);
    CHECK(std::abs(mean_brightness(white) - 255.0) < 1e-6);
    CHECK(mean_brightness(cv::Mat()) == 0.0); // an empty picture does not crash
}

TEST(Output_dry_run_prints_the_modes_and_reprints_when_they_change)
{
    std::ostringstream log;
    Output out("", 115200, true, log);
    Flags f;
    out.send(1, 1, f);
    f.emergency = true;
    f.emergency_ew = true;
    out.send(1, 1, f);
    f.night = true;
    out.send(1, 1, f);
    out.send(1, 1, f); // same again: silent
    std::string text = log.str();
    CHECK(text.find("EMERGENCY EW") != std::string::npos);
    CHECK(text.find("NIGHT") != std::string::npos);
    CHECK(text.find("0xE5") != std::string::npos); // 1110 0101
    int lines = 0;
    for (char ch : text)
        lines += ch == '\n';
    CHECK_EQ(lines, 3);
}

// ------------------------------------------------------------------------------ TestLevels
TEST(Levels_boundaries)
{
    std::vector<double> T{0.01, 0.04, 0.10};
    struct Case
    {
        double fraction;
        int want;
    };
    for (Case c : {Case{0.0, 0}, {0.0099, 0}, {0.01, 1}, {0.039, 1}, {0.04, 2}, {0.099, 2}, {0.10, 3}, {0.9, 3}})
    {
        CHECK_EQ(to_level(c.fraction, T), c.want);
    }
}

// ------------------------------------------------------------------------------ TestLevelHold
TEST(LevelHold_zero_hold_passes_readings_through)
{
    LevelHold h(0.0);
    std::vector<Levels> readings{{3, 0}, {0, 2}, {1, 1}, {0, 0}};
    for (std::size_t t = 0; t < readings.size(); t++)
        CHECK(h.update(readings[t], static_cast<double>(t)) == readings[t]);
}

TEST(LevelHold_rises_at_once_falls_only_after_the_hold)
{
    LevelHold h(1.5);
    CHECK((h.update({3, 0}, 0.0) == Levels{3, 0})); // up: immediately
    CHECK((h.update({0, 0}, 0.5) == Levels{3, 0})); // lower reading starts, still held
    CHECK((h.update({0, 0}, 1.9) == Levels{3, 0})); // 1.4 s: still held
    CHECK((h.update({0, 0}, 2.0) == Levels{0, 0})); // 1.5 s: now it falls
}

TEST(LevelHold_a_short_dip_does_not_lower_the_level)
{
    LevelHold h(1.5);
    h.update({3, 3}, 0.0);
    h.update({1, 3}, 0.5);                          // dip...
    CHECK((h.update({3, 3}, 1.0) == Levels{3, 3})); // ...and back: the timer restarts
    CHECK((h.update({1, 3}, 1.4) == Levels{3, 3}));
    CHECK((h.update({1, 3}, 2.8) == Levels{3, 3})); // only 1.4 s since this new dip began
    CHECK((h.update({1, 3}, 2.9) == Levels{1, 3}));
}

TEST(LevelHold_flicker_is_much_calmer)
{
    std::vector<Levels> pattern{{3, 0}, {0, 1}, {2, 0}, {0, 2}, {3, 1}, {0, 0}, {2, 3}, {1, 0}};
    std::vector<Levels> raw;
    for (int i = 0; i < 5; i++)
        raw.insert(raw.end(), pattern.begin(), pattern.end()); // a reading that changes every 0.5 s

    auto count_changes = [&](double hold)
    {
        LevelHold h(hold);
        std::vector<Levels> out;
        for (std::size_t k = 0; k < raw.size(); k++)
            out.push_back(h.update(raw[k], 0.5 * k));
        int changes = 0;
        for (std::size_t k = 0; k + 1 < out.size(); k++)
            changes += (out[k] != out[k + 1]);
        return changes;
    };
    CHECK(count_changes(0.0) > 30); // without hold: changes almost every sample
    CHECK(count_changes(1.5) < count_changes(0.0) / 2);
}

// ------------------------------------------------------------------------------ TestOutput
TEST(Output_dry_run_prints_only_changes)
{
    std::ostringstream log;
    Output out("", 115200, true, log);
    out.send(3, 1);
    out.send(3, 1); // same again: silent
    out.send(0, 2);
    std::vector<std::string> lines;
    std::istringstream in(log.str());
    for (std::string line; std::getline(in, line);)
        lines.push_back(line);
    CHECK_EQ(lines.size(), 2u);
    if (lines.size() == 2)
    {
        CHECK(lines[0].find("0x0D") != std::string::npos);
        CHECK(lines[1].find("0x02") != std::string::npos);
    }
}

// ------------------------------------------------------------------------------ TestZoneMeter
struct Reading
{
    double second, ns, ew;
};

// Runs once: makes the video with known traffic and measures it.
static const std::vector<Reading> &zone_readings()
{
    static std::vector<Reading> readings;
    static bool done = false;
    if (!done)
    {
        std::string path = temp_file("test_sender_video_" + std::to_string(process_id()) + ".avi");
        make_synthetic_video(path); // (prints one line)
        cv::VideoCapture cap(path);
        double fps = cap.get(cv::CAP_PROP_FPS);
        ZoneMeter meter;
        int n = 0;
        for (;;)
        {
            cv::Mat frame;
            if (!cap.read(frame) || frame.empty())
                break;
            meter.update(frame);
            readings.push_back({n / fps, meter.smooth[0], meter.smooth[1]});
            n++;
        }
        std::remove(path.c_str());
        done = true;
    }
    return readings;
}

static std::vector<Reading> window(double a, double b)
{
    std::vector<Reading> out;
    for (const Reading &r : zone_readings())
        if (a <= r.second && r.second < b)
            out.push_back(r);
    return out;
}

static double average_ns(double a, double b)
{
    std::vector<Reading> w = window(a, b);
    double sum = 0;
    for (const Reading &r : w)
        sum += r.ns;
    return sum / static_cast<double>(w.size());
}

// A grey picture with a bright block of the given size on the left (NS) half.
static cv::Mat picture(int brightness, int block_w, int block_h)
{
    cv::Mat frame(240, 320, CV_8UC3, cv::Scalar(brightness, brightness, brightness));
    if (block_w > 0)
        cv::rectangle(frame, cv::Rect(40, 60, block_w, block_h), cv::Scalar(255, 255, 255), cv::FILLED);
    return frame;
}

TEST(ZoneMeter_a_stopped_car_stays_traffic_for_a_long_time)
{
    ZoneMeter m; // default learning rate
    for (int i = 0; i < 40; i++)
        m.update(picture(100, 0, 0)); // learn the empty scene
    for (int i = 0; i < 900; i++)
        m.update(picture(100, 80, 80)); // a car stops: 900 frames = 30 s at 30 fps
    CHECK(m.smooth[0] > 0.03);          // (80x80 of 160x240 = 16% of the NS half)
}

TEST(ZoneMeter_with_a_fast_learning_rate_a_stopped_car_fades_away)
{ // proves the rate really is what keeps the car
    ZoneMeter m(0.05);
    for (int i = 0; i < 40; i++)
        m.update(picture(100, 0, 0));
    for (int i = 0; i < 300; i++)
        m.update(picture(100, 80, 80));
    CHECK(m.smooth[0] < 0.01);
}

TEST(ZoneMeter_a_sudden_light_change_is_not_traffic_and_is_learned_away)
{
    ZoneMeter m;
    for (int i = 0; i < 40; i++)
        m.update(picture(60, 0, 0));
    CHECK_EQ(m.relearn_count(), 0);
    double highest = 0;
    for (int i = 0; i < 6; i++)
    {
        m.update(picture(200, 0, 0));
        highest = std::max(highest, m.smooth[0]);
    }                               // lights on
    CHECK_EQ(m.relearn_count(), 1); // detected after a few frames
    CHECK(m.warming_up());          // and the background is being learned again
    for (int i = 0; i < 40; i++)
        m.update(picture(200, 0, 0));
    CHECK(!m.warming_up());
    CHECK(m.smooth[0] < 0.002 && m.smooth[1] < 0.002); // the bright room now reads as empty
    for (int i = 0; i < 30; i++)
        m.update(picture(200, 80, 80)); // and a car in the bright room is seen
    CHECK(m.smooth[0] > 0.03);
}

TEST(ZoneMeter_a_big_car_alone_is_not_mistaken_for_a_light_change)
{
    ZoneMeter m;
    for (int i = 0; i < 40; i++)
        m.update(picture(100, 0, 0));
    for (int i = 0; i < 60; i++)
        m.update(picture(100, 150, 200)); // a large object: 30000 of 76800 pixels = 39%, below 60%
    CHECK_EQ(m.relearn_count(), 0);
}

TEST(Calibration_empty_then_busy_gives_thresholds_between_the_two)
{
    ZoneMeter meter;
    std::ostringstream log;
    Calibration calibration(3.0, log);
    double now = 0;
    bool finished = false;
    for (int i = 0; i < 700 && !finished; i++, now += 1.0 / 15)
    { // 15 fps
        bool busy_part = calibration.has_result() || log.str().find("NOW make traffic") != std::string::npos;
        meter.update(picture(100, busy_part ? 60 + (i % 2) * 10 : 0, busy_part ? 60 : 0)); // a block that keeps changing size = moving
        finished = calibration.update(meter, now);
    }
    CHECK(finished);
    CHECK(calibration.has_result());
    if (!calibration.has_result())
        return;
    std::vector<double> t = calibration.thresholds();
    CHECK(t[0] < t[1] && t[1] < t[2]);
    CHECK(t[0] >= 0.002); // above the empty scene's noise floor
    CHECK(t[2] < 0.2);
    calibration.print_result();
    CHECK(log.str().find("Use:  --thresholds") != std::string::npos);
}

TEST(FrameSource_a_frozen_camera_does_not_block_the_caller)
{
    std::atomic<int> count{0};
    FrameSource source([&count](cv::Mat &f)
                       {
        int n = count++;
        if (n >= 3) { std::this_thread::sleep_for(std::chrono::seconds(30)); return false; }   // the camera freezes after 3 frames
        f = picture(100, 0, n);
        return true; });
    cv::Mat frame;
    for (int i = 0; i < 3; i++)
    { // the three good frames arrive, in order
        CHECK(source.next(frame, 2.0) == FrameSource::Result::GotFrame);
        CHECK_EQ(frame.rows, 240);
    }
    auto before = std::chrono::steady_clock::now();
    CHECK(source.next(frame, 0.3) == FrameSource::Result::TimedOut); // frozen: returns after the timeout instead of hanging
    double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
    CHECK(waited > 0.25 && waited < 1.0);
}

TEST(FrameSource_keeps_only_the_newest_pictures_when_the_caller_is_slow)
{
    std::atomic<int> count{0};
    FrameSource source([&count](cv::Mat &f)
                       {
        int n = count++;
        if (n >= 100) { std::this_thread::sleep_for(std::chrono::seconds(30)); return false; }
        f = picture(n, 0, 0);                                             // brightness = the picture's number
        return true; });
    std::this_thread::sleep_for(std::chrono::milliseconds(500)); // the caller is "busy"; 100 pictures pile up
    cv::Mat frame;
    CHECK(source.next(frame, 1.0) == FrameSource::Result::GotFrame);
    CHECK(frame.at<cv::Vec3b>(0, 0)[0] >= 90); // an old picture would be 0..9: those were dropped
}

TEST(FrameSource_reports_when_the_camera_is_gone)
{
    int count = 0;
    FrameSource source([&count](cv::Mat &f)
                       { if (count++ >= 2) return false; f = picture(100, 0, 0); return true; });
    cv::Mat frame;
    CHECK(source.next(frame, 2.0) == FrameSource::Result::GotFrame);
    CHECK(source.next(frame, 2.0) == FrameSource::Result::GotFrame); // frames already received are not lost
    CHECK(source.next(frame, 2.0) == FrameSource::Result::Ended);
}

TEST(Recorder_measures_the_real_frame_rate_of_a_live_camera)
{
    std::string path = temp_file("test_recorder_" + std::to_string(process_id()) + ".avi");
    std::ostringstream log;
    {
        Recorder recorder(path, false, 30.0, log); // the camera claims 30 fps ...
        for (int i = 0; i < 50; i++)
            recorder.add(picture(100, 0, 0), i * 0.1); // ... but delivers 10 fps
    }
    cv::VideoCapture clip(path);
    CHECK(clip.isOpened());
    CHECK_EQ(static_cast<int>(clip.get(cv::CAP_PROP_FRAME_COUNT)), 50); // nothing lost from the measuring phase
    CHECK(std::abs(clip.get(cv::CAP_PROP_FPS) - 10.0) < 0.01);
    std::remove(path.c_str());
}

TEST(Recorder_with_a_known_rate_keeps_it_and_a_short_run_is_still_saved)
{
    std::string path = temp_file("test_recorder2_" + std::to_string(process_id()) + ".avi");
    std::ostringstream log;
    {
        Recorder known(path, true, 15.0, log);
        for (int i = 0; i < 5; i++)
            known.add(picture(100, 0, 0), i * 0.5);
    }
    cv::VideoCapture clip(path);
    CHECK_EQ(static_cast<int>(clip.get(cv::CAP_PROP_FRAME_COUNT)), 5);
    CHECK(std::abs(clip.get(cv::CAP_PROP_FPS) - 15.0) < 0.01);
    std::remove(path.c_str());
    {
        Recorder shorter(path, false, 30.0, log); // only 10 frames: fewer than the 30 needed for measuring
        for (int i = 0; i < 10; i++)
            shorter.add(picture(100, 0, 0), i * 0.05);
    }
    cv::VideoCapture clip2(path);
    CHECK_EQ(static_cast<int>(clip2.get(cv::CAP_PROP_FRAME_COUNT)), 10);
    CHECK(std::abs(clip2.get(cv::CAP_PROP_FPS) - 20.0) < 0.01);
    std::remove(path.c_str());
}

TEST(Calibration_thresholds_formula)
{
    double floor_value = 0, top = 0;
    std::vector<double> t = thresholds_from_readings({0.0, 0.01, 0.004}, {0.10, 0.12, 0.08, 0.20}, floor_value, top);
    CHECK_EQ(floor_value, 0.01);
    CHECK(std::abs(top - 0.11) < 1e-12);                    // the median of the busy readings
    CHECK(std::abs(t[0] - 0.013) < 1e-9);                   // 1.3 x the empty floor
    CHECK(std::abs(t[2] - 0.077) < 1e-9);                   // 0.7 x the busy median
    CHECK(std::abs(t[1] - std::sqrt(t[0] * t[2])) < 1e-12); // the geometric middle
}

TEST(Output_reconnects_after_the_connection_is_lost)
{
    net_start();
    socket_handle listener = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof one);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    CHECK_EQ(bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof address), 0);
    listen(listener, 1);
    socklen_t length = sizeof address;
    getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length);
    std::string port = "socket://localhost:" + std::to_string(ntohs(address.sin_port));

    std::ostringstream log;
    Output out(port, 115200, false, log);
    socket_handle first = accept(listener, nullptr, nullptr);
    out.send(1, 2);
    char got = 0;
    CHECK_EQ(static_cast<int>(recv(first, &got, 1, 0)), 1);
    CHECK_EQ(static_cast<int>(static_cast<unsigned char>(got)), pack(1, 2));
    close_socket(first); // the "board" goes away
    for (int i = 0; i < 5; i++)
    {
        out.send(1, 2);
        sleep_micros(20000);
    } // must not throw
    CHECK(log.str().find("Lost the connection") != std::string::npos);
    sleep_micros(1100000);                          // the 1 s retry timer
    out.send(3, 3);                                 // reconnects to the listener, which is still open
    bool connected = wait_readable(listener, 2000); // (a broken Output never reconnects: fail instead of hanging)
    CHECK(connected);
    if (!connected)
    {
        close_socket(listener);
        return;
    }
    socket_handle second = accept(listener, nullptr, nullptr);
    out.send(3, 3);
    CHECK_EQ(static_cast<int>(recv(second, &got, 1, 0)), 1);
    CHECK(log.str().find("Connected to") != std::string::npos);
    close_socket(second);
    close_socket(listener);
}

TEST(ZoneMeter_warmup_flag)
{
    ZoneMeter m;
    CHECK(m.warming_up());
    cv::Mat blank(480, 640, CV_8UC3, cv::Scalar(150, 150, 150));
    for (int i = 0; i < WARMUP_FRAMES; i++)
        m.update(blank);
    CHECK(m.warming_up()); // exactly WARMUP_FRAMES frames: still learning
    m.update(blank);
    CHECK(!m.warming_up()); // one more: done
}

TEST(ZoneMeter_isolated_specks_are_not_motion)
{ // 2x2 dark specks every 8 pixels: camera noise, not traffic
    ZoneMeter m;
    cv::Mat blank(480, 640, CV_8UC3, cv::Scalar(150, 150, 150));
    for (int i = 0; i < WARMUP_FRAMES + 1; i++)
        m.update(blank);
    cv::Mat specks = blank.clone();
    for (int y = 0; y < 480; y += 8)
        for (int x = 0; x < 640; x += 8)
            specks(cv::Rect(x, y, 2, 2)).setTo(cv::Scalar(0, 0, 0));
    for (int i = 0; i < 14; i++)
        m.update(specks);
    CHECK(m.smooth[0] < 0.002);
    CHECK(m.smooth[1] < 0.002);
}

TEST(ZoneMeter_empty_table_reads_zero)
{
    for (const Reading &r : window(2.5, 3.9))
    {
        CHECK(r.ns < 0.002);
        CHECK(r.ew < 0.002);
    }
}

TEST(ZoneMeter_ns_busy_shows_in_the_left_zone_only)
{ // story: 4-8 s, 3 cars in NS
    for (const Reading &r : window(5.0, 7.5))
    {
        CHECK(r.ns > 0.02);
        CHECK(r.ew < 0.002);
    }
}

TEST(ZoneMeter_ew_busy_shows_in_the_right_zone_only)
{ // story: 8-12 s, 3 cars in EW
    for (const Reading &r : window(9.5, 11.5))
    {
        CHECK(r.ew > 0.02);
        CHECK(r.ns < 0.002);
    }
}

TEST(ZoneMeter_more_cars_read_higher)
{ // 1 car (16-20 s) < 2 cars (12-16 s) < 3 cars (4-8 s) in NS
    double one = average_ns(17.5, 19.5), two = average_ns(13.5, 15.5), three = average_ns(5.5, 7.5);
    CHECK(one < two);
    CHECK(two < three);
}

// ------------------------------------------------------------------------------ main
TEST(ZoneMeter_accepts_grey_and_four_channel_pictures)
{ // some cameras deliver these; BGR-only code would throw
    for (int type : {CV_8UC1, CV_8UC3, CV_8UC4})
    {
        ZoneMeter meter;
        cv::Mat frame(240, 320, type, cv::Scalar::all(100));
        ZoneMeter::Result r;
        for (int i = 0; i < 3; i++)
            r = meter.update(frame);
        CHECK_EQ(r.small.channels(), 3); // the preview always gets a colour picture
        CHECK(r.mask.size() == cv::Size(320, 240));
    }
}

TEST(Controls_command_help_for_unknown_text)
{
    Controls controls;
    std::array<int, 2> levels{0, 0};
    std::string message;
    CHECK(!apply_command("banana", levels, controls, 0.0, message));
    CHECK(!message.empty());
}

int main()
{
    auto start = std::chrono::steady_clock::now();
    int failed_tests = 0;
    for (const TestCase &t : all_tests())
    {
        g_failures_in_this_test = 0;
        t.body();
        if (g_failures_in_this_test > 0)
        {
            std::printf("FAIL: %s\n", t.name.c_str());
            failed_tests++;
        }
    }
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("\nRan %zu tests in %.3fs\n\n", all_tests().size(), seconds);
    std::printf(failed_tests == 0 ? "OK\n" : "FAILED (failures=%d)\n", failed_tests);
    return failed_tests == 0 ? 0 : 1;
}
