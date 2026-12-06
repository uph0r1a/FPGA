// make_synthetic_video out.avi     (also writes out.truth.csv)
// Makes a small test video with known "traffic", so the camera pipeline can be tested without a camera.
#include <exception>
#include <iostream>

#include "camera_common.hpp"

int main(int argc, char **argv)
{
    std::string path = (argc > 1) ? argv[1] : "synthetic.avi";
    try
    {
        cam::make_synthetic_video(path);
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << std::endl;
        return 1;
    }
    return 0;
}
