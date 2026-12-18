// Standalone test. Invoke with a new path for the temporary MJCF scene.
#include "ParaScriptingMuJoCo.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
unsigned byte(const std::string& frame, size_t pos) {
    return static_cast<unsigned char>(frame.at(pos));
}
unsigned depth(const std::string& frame, size_t pos) {
    return byte(frame, pos) + (byte(frame, pos + 1) << 8);
}
}

int main(int argc, char** argv) try {
    check(argc == 2 && !std::ifstream(argv[1]).good(), "pass a fresh temporary scene filename");
    std::ofstream scene(argv[1]);
    scene << R"(<mujoco><worldbody>
        <camera name="ortho" pos="0 0 1" resolution="5 3" projection="orthographic" fovy=".6"/>
        <camera name="wide" pos="0 0 1" resolution="5 3" fovy="45"/>
        <camera name="oversized" pos="0 0 1" resolution="4096 4096"/>
        <geom type="box" size="2 2 .05" pos="0 0 -.05" rgba="0 0 1 1"/>
        <geom type="box" size=".06 .06 .03" pos="-.2 .2 .17" rgba="0 1 0 1"/>
        <body pos="0 0 .1"><freejoint/>
            <geom type="box" size=".07 .07 .05" rgba="1 0 0 1"/>
        </body>
    </worldbody></mujoco>)";
    scene.close();
    ParaScripting::MuJoCoSimulation sim;
    bool ok=sim.Load(argv[1]);
    std::remove(argv[1]);
    if (!ok) throw std::runtime_error(sim.GetLastError());
    sim.Forward();
    const double t=sim.GetTime();
    const auto rgb=sim.CaptureRayImage("ortho","rgb8");
    const auto z=sim.CaptureRayImage("ortho","depth16");
    const auto both=sim.CaptureRayImage("ortho","rgbd");
    check(rgb.size()==45 && z.size()==30 && both.size()==75,"unexpected image size");
    check(byte(rgb,2)==255 && byte(rgb,4)==255 && byte(rgb,21)==255, "colour, origin or handedness");
    check(depth(z,2)==800 && depth(z,14)==850 && depth(z,0)==1000, "occlusion or depth units");
    for (int i=0;i<15;++i) {
        check(both.substr(i*5,3)==rgb.substr(i*3,3), "interleaved RGB mismatch");
        check(depth(both,i*5+3)==depth(z,i*2), "interleaved depth mismatch");
    }
    check(depth(sim.CaptureRayImage("wide","depth16"),0)==1000, "perspective axial depth");
    check(sim.CaptureRayImage("absent","rgb8").empty(), "unknown camera");
    check(sim.CaptureRayImage("ortho","unknown").empty(), "unknown encoding");
    check(sim.CaptureRayImage("oversized","rgb8").empty(), "unbounded allocation");
    check(sim.GetTime()==t && sim.CaptureRayImage("ortho","rgb8")==rgb, "read modified scene");
    sim.Step(30);
    sim.Forward();
    check(depth(sim.CaptureRayImage("ortho","depth16"),14)>850, "camera returned stale data");
    std::cout << "MuJoCo ray image OK\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
