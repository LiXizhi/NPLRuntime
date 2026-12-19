// Tests world-space secondary lighting with sources outside both camera frusta.
// Run with a fresh temporary filename. The physics geometry is a free sphere.
#include "ParaScriptingMuJoCo.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
constexpr int w=128,h=96;
void check(bool ok,const char* what)
{
    if(!ok) throw std::runtime_error(what);
}

double mean(const std::string& pixels,int x,int channel)
{
    check(pixels.size()==w*h*3,"bad image dimensions");
    double sum=0;
    for(int j=24;j<72;++j)
        for(int i=x;i<x+12;++i)
            sum+=static_cast<unsigned char>(pixels.at(3*(j*w+i)+channel));
    return sum/(12*48);
}

const std::string dark="sun 0 0 1 0 0 0 0 0 0 1 .05 ambient 0 0 0 0 0 0 ";
const std::string receiver="box world 0 0 -.02 1 0 0 0 1.2 1 .02 0 12 .9 .9 .9 .6 0 0 0 0 ";
const std::string signal="box emitter 0 0 0 1 0 0 0 .04 .65 .24 0 12 1 0 0 .7 0 1.6 0 0 ";
const std::string mirror="box world 0 0 -.02 1 0 0 0 1.2 1 .02 0 12 .92 .92 .92 .06 1 0 0 0 ";
}

int main(int argc,char** argv) try
{
    check(argc==2 && !std::ifstream(argv[1]).good(),"fresh filename required");
    std::ofstream file(argv[1]);
    file << R"(<mujoco><worldbody>
        <camera name="eye" pos="0 0 1" resolution="128 96" fovy="53.13010235415598"/>
        <camera name="plan" pos="0 0 1" resolution="128 96" projection="orthographic" fovy="1"/>
        <geom type="box" size=".9 .8 .03" pos="0 0 -.03"/>
        <body name="emitter" pos=".79 0 .25"><freejoint/><geom type="sphere" size=".04"/></body>
        </worldbody></mujoco>)";
    file.close();
    ParaScripting::MuJoCoSimulation sim;
    const bool loaded=sim.Load(argv[1]);
    std::remove(argv[1]);
    check(loaded,"cannot load world");
    sim.Forward();
    const auto depth=sim.CaptureRayImage("eye","depth16");
    const auto origin=sim.GetTime();
    const auto direct=dark+receiver+signal;
    const auto bounced="bounce 1.5 .9 0 "+direct;
    check(sim.SetVisualScene(direct),"unlit scene");
    const auto plain=sim.RenderCamera("eye",1);
    check(sim.SetVisualScene(dark+receiver) && sim.RenderCamera("eye",1)==plain,
          "off-axis light visible in direct render");
    for(const char* bad:{"bounce 0 1 1 ","bounce 3 0 0 ","bounce .4 -.1 .7 ",
                                "bounce .3 1 1.01 ","bounce 110 .5 1 ","bounce .2 1 ",
                                "bounce .4 1 0 bounce .3 0 1 "})
        check(!sim.SetVisualScene(bad+direct),"unbounded or duplicate bounce");
    check(sim.RenderCamera("eye",1)==plain,"rejected scene changed camera");
    check(sim.SetVisualScene(bounced),"bounce setup");
    for(int q=0;q<=2;++q) {
        auto frame=sim.RenderCamera("eye",q);
        check(frame==sim.RenderCamera("eye",q),"identical exposures must agree");
        check(mean(frame,109,0)>mean(frame,7,0)+30,"falloff or secondary ray failure");
        check(mean(frame,109,1)==mean(frame,109,2),"leak between colour channels");
        if(q==1) check(mean(frame,109,1)==mean(plain,109,1),"secondary tint leaked into green");
        std::cout << "diffuse " << q << ' ' << mean(frame,109,0) << " / " << mean(frame,7,0) << '\n';
    }
    const auto right=sim.RenderCamera("plan",0);
    check(mean(right,109,0)>mean(right,7,0)+30,"orthographic projection");
    check(sim.SetQPos(0,-.79),"emitter motion");
    sim.Forward();
    const auto left=sim.RenderCamera("plan",0);
    check(mean(left,7,0)>mean(left,109,0)+30,"new transform did not move the light");
    check(sim.SetQPos(0,.79),"restore emitter");
    sim.Forward();
    check(right==sim.RenderCamera("plan",0),"non-reproducible return");
    check(sim.SetVisualScene("bounce .05 1 0 "+direct),"finite reach");
    check(sim.RenderCamera("eye",1)==plain,"light beyond maximum reach");

    // A blue area behind the camera is visible only via a metal plane.
    const std::string behind="box world 0 0 1.25 1 0 0 0 .45 .45 .02 0 12 0 0 1 .7 0 1.6 0 0 ";
    const auto blue="bounce 2 0 .9 "+dark+mirror+behind;
    check(sim.SetVisualScene(blue),"mirror setup");
    const auto photo=sim.RenderCamera("photo 1 .016 0 1 1 1 eye",1);
    check(mean(photo,58,2)>mean(photo,58,0)+85,"missing reflected source");
    check(mean(photo,109,2)==mean(photo,109,0),"reflection footprint");
    // An opaque object blocks it without entering the direct camera view.
    const std::string block="box world 0 0 1.14 1 0 0 0 .6 .6 .02 0 12 0 0 0 .6 0 0 0 0 ";
    check(sim.SetVisualScene(blue+block),"occluder");
    auto occluded=sim.RenderCamera("eye",1);
    check(mean(occluded,58,2)==mean(occluded,58,0),"nearest intersection");
    check(sim.GetTime()==origin && depth==sim.CaptureRayImage("eye","depth16"),"changed solver geometry");
    check(sim.SetVisualScene(direct) && sim.RenderCamera("eye",1)==plain,"non-opted-in parity");
    std::cout<<"PASS\n";
    return 0;
}
catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
