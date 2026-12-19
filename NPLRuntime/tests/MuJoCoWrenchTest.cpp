// A persistent six-component world-space load, independent of actuator input.
// Run with a new disposable filename. No renderer or robot assets are needed.
#include "ParaScriptingMuJoCo.h"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void closeTo(double value, double expected)
{
    if (std::abs(value - expected) > 1e-8 || !std::isfinite(value))
        throw std::runtime_error(std::to_string(value) + " != " + std::to_string(expected));
}
}

int main(int argc, char** argv) try {
    check(argc == 2 && !std::ifstream(argv[1]).good(), "pass a fresh temporary scene filename");
    ParaScripting::MuJoCoSimulation sim;
    check(!sim.SetBodyWrench(1, 1, 2, 3, 4, 5, 6), "invalid model");
    closeTo(sim.GetBodyWrench(1, 2), 0);
    std::ofstream xml(argv[1]);
    xml << R"(<mujoco>
        <option timestep=".002" gravity="0 0 0" integrator="Euler"/>
        <worldbody>
            <body name="slider" pos="2 0 0" quat="1 0 0 1">
                <freejoint/>
                <inertial pos=".03 0 0" mass="2" diaginertia=".1 .12 .15"/>
            </body>
            <body name="rotor" quat="1 0 0 1">
                <joint name="shaft" type="hinge" axis="1 0 0"/>
                <inertial pos="0 0 0" mass="1" diaginertia=".04 .05 .06"/>
            </body>
        </worldbody>
        <actuator><motor joint="shaft"/></actuator>
    </mujoco>)";
    xml.close();
    const bool loaded = sim.Load(argv[1]);
    std::remove(argv[1]);
    check(loaded, sim.GetLastError().c_str());
    const int a = sim.FindBody("slider"), b = sim.FindBody("rotor");
    check(a > 0 && b > 0 && a != b && sim.GetQVelCount() == 7, "test model");
    for (int invalid : {-1, 0, sim.GetBodyCount(), (std::numeric_limits<int>::max)()}) {
        check(!sim.SetBodyWrench(invalid, 1, 2, 3, 4, 5, 6), "invalid body");
        closeTo(sim.GetBodyWrench(invalid, 0), 0);
    }
    check(sim.SetBodyWrench(a, 1, 2, 3, 4, 5, 6), "initial values");
    for (double v : {std::numeric_limits<double>::quiet_NaN(),
                     std::numeric_limits<double>::infinity(), -1e50}) {
        check(!sim.SetBodyWrench(a, v, 0, 0, 0, 0, 0), "invalid first component");
        check(!sim.SetBodyWrench(a, 8, 9, 0, 0, 0, v), "invalid last component");
    }
    for (int i = 0; i < 6; ++i) {
        closeTo(sim.GetBodyWrench(a, i), i + 1);
        closeTo(sim.GetBodyWrench(b, i), 0);
    }
    closeTo(sim.GetBodyWrench(a, -1), 0);
    closeTo(sim.GetBodyWrench(a, 6), 0);
    // Off-centre body frame. A pure force at the centre of mass cannot spin it.
    check(sim.SetBodyWrench(a, 2, -4, 6, 0, 0, 0), "load body");
    // A positive local X rotation is a positive WORLD Y rotation in this pose.
    check(sim.SetBodyWrench(b, 0, 0, 0, 0, .4, 0), "turn rotor");
    closeTo(sim.GetTime(), 0);
    for (int i = 0; i < 7; ++i) closeTo(sim.GetQVel(i), 0);
    sim.Forward();
    sim.Step(20);
    check(sim.UpdateBlockCollision("0 0 -8 1 1 1 1 0 0 0 1 0", .5, .01),
          "rebuild static geometry");
    closeTo(sim.GetBodyWrench(b, 4), .4);
    sim.Step(30);
    closeTo(sim.GetTime(), .1);
    closeTo(sim.GetControl(0), 0);
    closeTo(sim.GetQVel(0), .1);
    closeTo(sim.GetQVel(1), -.2);
    closeTo(sim.GetQVel(2), .3);
    for (int i = 3; i < 6; ++i) closeTo(sim.GetQVel(i), 0);
    closeTo(sim.GetQVel(6), 1.);
    // Clear one load and reverse the other. Momentum is not zeroed.
    check(sim.SetBodyWrench(a, 0, 0, 0, 0, 0, 0), "unload");
    check(sim.SetBodyWrench(b, 0, 0, 0, 0, -.4, 0), "reverse");
    sim.Step(50);
    closeTo(sim.GetQVel(0), .1);
    closeTo(sim.GetQVel(6), 0);
    sim.Reset();
    for (int i = 0; i < 6; ++i) closeTo(sim.GetBodyWrench(b, i), 0);
    sim.Step(20);
    closeTo(sim.GetQVel(6), 0);
    std::cout << "Body wrench OK\n";
    return 0;
}
catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
