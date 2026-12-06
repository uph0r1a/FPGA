// Makes a small test video with known "traffic", so the camera pipeline can be tested without a camera.
//
// The scene is a fixed grey table with a little noise. Dark rectangles ("cars") move across the LEFT half
// (North-South zone) and the RIGHT half (East-West zone). It also writes a text file with the
// truth for every second: how many cars are moving in each zone.
#include <cstdio>
#include <fstream>
#include <stdexcept>

#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include "camera_common.hpp"

namespace cam
{

    namespace
    {

        constexpr int W = 640, H = 480, FPS = 15;

        struct Scene
        {
            int start_s, end_s, ns_cars, ew_cars;
        };

        // The "story" of the video: (start_s, end_s, cars in NS zone, cars in EW zone).
        const Scene STORY[] = {
            {0, 4, 0, 0},   // empty table: the background model learns this
            {4, 8, 3, 0},   // NS busy
            {8, 12, 0, 3},  // EW busy
            {12, 16, 2, 2}, // both busy
            {16, 20, 1, 0}, // one car in NS
            {20, 24, 0, 0}, // empty again
        };
        constexpr int STORY_LENGTH_S = 24;

        void cars_at(double t, int &ns, int &ew)
        {
            for (const Scene &s : STORY)
            {
                if (s.start_s <= t && t < s.end_s)
                {
                    ns = s.ns_cars;
                    ew = s.ew_cars;
                    return;
                }
            }
            ns = 0;
            ew = 0;
        }

    } // namespace

    void make_synthetic_video(const std::string &path)
    {
        cv::RNG rng(1);
        cv::VideoWriter out(path, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), FPS, cv::Size(W, H));
        if (!out.isOpened())
            throw std::runtime_error("could not create the video file " + path);
        const int total = STORY_LENGTH_S * FPS;

        std::size_t dot = path.rfind('.');
        std::string truth_path = (dot == std::string::npos ? path : path.substr(0, dot)) + ".truth.csv";
        std::ofstream truth(truth_path);
        if (!truth)
            throw std::runtime_error("could not create the truth file " + truth_path);
        truth << "second,ns_cars,ew_cars\n";
        for (int s = 0; s < STORY_LENGTH_S; s++)
        {
            int ns, ew;
            cars_at(s, ns, ew);
            truth << s << "," << ns << "," << ew << "\n";
        }

        for (int n = 0; n < total; n++)
        {
            double t = static_cast<double>(n) / FPS;
            cv::Mat noise(H, W, CV_32FC3);
            rng.fill(noise, cv::RNG::NORMAL, 0.0, 2.0); // camera noise
            cv::Mat frame;
            cv::Mat noisy = noise + cv::Scalar::all(150); // grey table (150) + noise
            noisy.convertTo(frame, CV_8UC3);

            int ns, ew;
            cars_at(t, ns, ew);
            for (int zone = 0; zone < 2; zone++)
            {
                int count = (zone == 0) ? ns : ew;
                for (int k = 0; k < count; k++)
                {
                    int x0 = zone * (W / 2);
                    int span = W / 2 - 60;
                    int x = x0 + static_cast<int>(static_cast<long>(t * 90 + k * 110) % span); // cars drive left to right inside their zone
                    int y = 60 + k * 120;
                    cv::rectangle(frame, cv::Point(x, y), cv::Point(x + 50, y + 28), cv::Scalar(40, 40, 40), cv::FILLED);
                }
            }
            out.write(frame);
        }
        out.release();
        std::printf("wrote %s: %d frames, %dx%d at %d fps\n", path.c_str(), total, W, H, FPS);
    }

} // namespace cam
