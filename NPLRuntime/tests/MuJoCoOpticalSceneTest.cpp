// A camera and its moving caster use an independent visible surface set.
// No graphics context or extra assets are needed.
#include "ParaScriptingMuJoCo.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void check(bool v, const char* message)
{
    if (!v) throw std::runtime_error(message);
}

constexpr int width = 128, height = 96;
unsigned red(const std::string& image, int x, int y)
{
    return static_cast<unsigned char>(image.at(3 * (y * width + x)));
}

const std::string floorShape =
    "box world 0 0 -.03 1 0 0 0 .9 .8 .03 .005 16 .75 .75 .75 .45 0 0 0 0\n";
const std::string ball =
    "sphere moving 0 0 0 1 0 0 0 .061 .061 .061 0 20 .22 .3 .98 .32 .3 0 0 0\n";

std::string describe(bool left)
{
    return std::string("sun ") + (left ? "-1" : "1") +
        " 0 1 1 1 1 0 0 0 1.1 .035\nambient .16 .16 .16 .15 .15 .15\n" + floorShape + ball;
}
}

int main(int argc, char** argv) try
{
    using ParaScripting::MuJoCoSimulation;
    check(argc == 2 && !std::ifstream(argv[1]).good(), "fresh temporary scene path required");
    std::ofstream scene(argv[1]);
    scene << R"(<mujoco><worldbody>
        <camera name="eye" pos="0 0 1" resolution="128 96" fovy="53.13010235415598"/>
        <camera name="plan" pos="0 0 1" resolution="128 96" projection="orthographic" fovy="1"/>
        <camera name="big" pos="0 0 1" resolution="4096 4096"/>
        <geom type="box" size=".9 .8 .03" pos="0 0 -.03"/>
        <body name="moving" pos="0 0 .24"><freejoint/>
            <geom type="sphere" size=".061"/>
        </body></worldbody></mujoco>)";
    scene.close();
    MuJoCoSimulation sim;
    const bool ok = sim.Load(argv[1]);
    std::remove(argv[1]);
    if (!ok) throw std::runtime_error(sim.GetLastError());
    sim.Forward();
    const auto t = sim.GetTime();
    const auto z = sim.CaptureRayImage("eye", "depth16");
    check(sim.RenderCamera("eye", 0).empty(), "implicit fallback in a scene without a surface set");
    check(sim.SetVisualScene(describe(true)), "failed to install surfaces");
    const std::string observer = "lookat 128 96 53.13010235415598 0 0 1 0 0 0 0 1 0";
    const auto a = sim.RenderCamera("eye", 0);
    check(a.size() == width * height * 3, "RGB dimensions");
    check(a == sim.RenderCamera(observer, 0), "equivalent lenses diverged");
    check(a == sim.RenderCamera("eye", 0), "repeated exposure changed");
    check(red(a, 41, 48) > red(a, 87, 48) + 25, "no cast shadow at expected ground location");
    check(sim.SetVisualScene(describe(false)), "second light");
    const auto b = sim.RenderCamera("eye", 0);
    check(red(b, 87, 48) > red(b, 41, 48) + 25, "shadow did not follow sun");
    check(sim.RenderCamera("plan", 1).size() == a.size(), "orthographic view");
    check(sim.RenderCamera(observer, 2).size() == a.size(), "supersampling");
    check(sim.RenderCamera("eye", 0) == b, "render depends on previous camera");
    check(!sim.SetVisualScene(floorShape + "box unknown" + ball.substr(ball.find(" 0"))), "missing body");
    check(!sim.SetVisualScene(floorShape + "unknown"), "unknown command");
    check(!sim.SetVisualScene(floorShape + std::string(1, '\0')), "NUL in scene");
    check(!sim.SetVisualScene("near -1 " + floorShape), "negative clip");
    check(!sim.SetVisualScene("sun 0 0 0 1 1 1 0 0 0 1 .1 " + floorShape), "zero light direction");
    check(!sim.SetVisualScene(floorShape + "box world 0 0 0 1 0 0 0 -1 1 1 0 6 1 0 0 1 0 0 0 0"), "negative extent");
    check(sim.RenderCamera("bad", 0).empty() && sim.RenderCamera("big", 0).empty(), "unsafe lens");
    check(sim.RenderCamera(observer + " unexpected", 1).empty(), "trailing inputs");
    check(sim.RenderCamera("lookat 128 96 53 0 0 1 0 0 1 0 0 1", 0).empty(), "degenerate axes");
    check(sim.RenderCamera("eye", -1).empty() && sim.RenderCamera("eye", 3).empty(), "quality");
    check(sim.RenderCamera("eye", 0) == b, "invalid replacement damaged scene");
    check(t == sim.GetTime() && sim.CaptureRayImage("eye", "depth16") == z,
          "observing mutated time or ray depth");
    // Move transverse to the light so the new shadow misses the old silhouette.
    check(sim.SetQPos(1, .25), "unavailable test joint");
    sim.Forward();
    const auto c = sim.RenderCamera("eye", 0);
    check(red(c, 64, 48) > red(b, 64, 48) + 25 &&
          red(c, 64, 16) + 25 < red(b, 64, 16), "caster detached from body");
    check(sim.SetVisualScene("near .75 " + describe(true)), "clipping setup");
    check(sim.RenderCamera("eye", 0).size() == a.size(), "near plane across facets");
    check(sim.SetVisualScene("") && sim.RenderCamera("eye", 0).empty(), "clear");
    std::cout << "Optical scene checks passed\n";
    return 0;
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
