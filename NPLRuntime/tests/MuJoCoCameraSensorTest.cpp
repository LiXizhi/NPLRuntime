// Validate the electrical model and the complete NPL camera backend.
// Supply an unused temporary file name as the only argument.
#include "ParaScriptingMuJoCo.h"
#include "OpticalScene.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ParaEngine::Optics;
void check(bool v,const char* message) {
    if(!v) throw std::runtime_error(message);
}

void statistics(float intensity,float sigma) {
    constexpr int count=65536;
    CameraSensor detector;
    detector.key=305;
    detector.electrons=16000;
    detector.readSigma=sigma;
    double sum=0,variance=0,adjacent=0;
    for(int i=0;i<count;++i) {
        double x=detector.sense(intensity,i,0)-intensity;
        double y=detector.sense(intensity,i,1)-intensity;
        sum+=x;
        variance+=x*x;
        adjacent+=x*y;
    }
    double predicted=(intensity*detector.electrons+sigma*sigma)/sq(detector.electrons);
    check(std::abs(sum/count)<.025*std::sqrt(predicted),"biased exposure");
    check(std::abs(variance/count/predicted-1)<.02,"variance");
    check(std::abs(adjacent/count/predicted)<.025,"channel correlation");
}

void pattern() {
    CameraSensor detector;
    detector.mosaic=true;
    auto encode=[](float x) { return static_cast<unsigned char>(x); };
    for(int w=2;w<=9;++w) for(int h=2;h<=9;++h) {
        std::vector<V> light(w*h,{12,63,225});
        std::string raw(3*w*h,'\0');
        detector.readout(light,w,h,raw,encode);
        for(int i=0;i<w*h;++i)
            check(raw.at(3*i)==12 && raw.at(3*i+1)==63 && static_cast<unsigned char>(raw.at(3*i+2))==225,
                  "flat field, border or channel alignment");
    }
    std::vector<V> light(25);
    light[12]={120,21,31};
    light[18]={60,22,208};
    std::string data(75,'\0');
    detector.readout(light,5,5,data,encode);
    check(data[36]==120 && data[37]==0 && data[38]==52,"red photosite");
    check(data[39]==60 && data[40]==0 && data[41]==104,"green photosite");
    check(data[54]==30 && data[55]==0 && static_cast<unsigned char>(data[56])==208,"blue photosite");
    for(int j=0;j<5;++j) for(int i=0;i<5;++i) light[5*j+i]={float(i),float(j),1};
    detector.k1=-.2f;
    check(std::abs(detector.irradiance(light,5,5,4,2).x-3.872f)<1.e-5f,"radial sampling");
    check(detector.irradiance(light,5,5,2,2).x==2,"principal ray");
}
}

int main(int argc,char** argv) try {
    statistics(.04f,0);
    statistics(.36f,0);
    statistics(.04f,65);
    pattern();
    check(argc==2 && !std::ifstream(argv[1]).good(),"fresh filename required");
    std::ofstream file(argv[1]);
    file << R"(<mujoco><worldbody>
        <camera name="eye" pos="0 0 1" resolution="97 71" fovy="51"/>
        <camera name="sensor test" pos="0 0 1" resolution="97 71" fovy="51"/>
        <camera name="plan" pos="0 0 1" resolution="97 71" projection="orthographic" fovy="1"/>
        <geom type="box" size=".9 .8 .03" pos="0 0 -.03"/>
        </worldbody></mujoco>)";
    file.close();
    ParaScripting::MuJoCoSimulation sim;
    const bool loaded=sim.Load(argv[1]);
    std::remove(argv[1]);
    check(loaded,"model setup");
    sim.Forward();
    const auto depth=sim.CaptureRayImage("eye","depth16");
    const auto start=sim.GetTime();
    check(sim.SetVisualScene(
        "box world 0 0 -.02 1 0 0 0 1.2 1 .02 0 12 .41 .38 .36 .6 0 0 0 0 "
        "sphere world .26 .12 .08 1 0 0 0 .08 .08 .08 0 14 .85 .02 .01 .32 0 0 0 0"),
        "visible surface setup");
    const std::string none="sensor rgb 0 0 0 0 0 ";
    const std::string mosaic="sensor rggb 42 0 0 0 0 ";
    const std::string noisy="sensor rgb 12345 6400 3.5 0 0 ";
    const std::string lens="photo .9 .012 .4 1 .9 .8 eye";
    const auto original=sim.RenderCamera("eye",0);
    check(original.size()==97*71*3 && sim.RenderCamera("sensor test",0)==original,"old camera name");
    for(int quality=0;quality<3;++quality) {
        auto bare=sim.RenderCamera(lens,quality);
        check(bare.size()==original.size() && bare==sim.RenderCamera(none+lens,quality),"finite pupil identity");
        auto exposed=sim.RenderCamera(noisy+lens,quality);
        check(exposed.size()==bare.size() && exposed!=bare,"missing photo noise");
    }
    check(sim.RenderCamera(none+"eye",0)==original,"pinhole identity");
    const auto picture=sim.RenderCamera(noisy+"eye",0);
    const auto alt=sim.RenderCamera("sensor rgb 12346 6400 3.5 0 0 eye",0);
    check(picture.size()==original.size() && alt.size()==picture.size(),"exposure size");
    int changes=0;
    for(size_t i=0;i<picture.size();++i) changes+=picture[i]!=alt[i];
    check(changes>int(picture.size())/2,"no fresh noise at new key");
    auto filtered=sim.RenderCamera(mosaic+"eye",0);
    check(filtered.size()==original.size() && filtered!=original,"missing mosaic");
    auto radial=sim.RenderCamera("sensor rgb 0 0 0 -.12 .025 eye",0);
    check(radial.size()==original.size() && radial!=original,"missing distortion");
    check(sim.RenderCamera("sensor rggb 4294967295 0 0 0 0 plan",0).size()==picture.size(),"ortho");
    const std::string view="lookat 150 93 54 0 0 1 0 0 0 0 1 0";
    check(sim.RenderCamera(mosaic+view,0).size()==150*93*3,"arbitrary view");
    for(const char* bad:{"sensor rgb 0 0 0 0 0","sensor unknown 0 0 0 0 0 eye",
            "sensor rgb -1 0 0 0 0 eye","sensor rgb 4294967296 0 0 0 0 eye",
            "sensor rgb 2 .5 0 0 0 eye","sensor rgb 2 1e10 0 0 0 eye",
            "sensor rgb 2 0 2 0 0 eye","sensor rggb 2 10 -1 0 0 eye",
            "sensor rgb 2 10 0 nan 0 eye","sensor rgb 2 10 0 .6 0 eye",
            "sensor rgb 2 10 0 0 -.28 eye","sensor rgb 2 0 0 0 0eye",
            "sensor rggb 1 0 0 0 0 lookat 1 50 42 0 0 1 0 0 0 0 1 0",
            "sensor rggb 1 0 0 0 0 lookat 50 1 42 0 0 1 0 0 0 0 1 0",
            "sensor rgb 0 0 0 0 0 photo 1 .013 0 1 1 1 plan"})
        check(sim.RenderCamera(bad,0).empty(),"accepted invalid sensor");
    check(sim.RenderCamera(noisy+"eye",0)==picture,"non-repeatable noise");
    check(sim.RenderCamera("eye",0)==original,"leaked camera settings");
    check(sim.GetTime()==start && sim.CaptureRayImage("eye","depth16")==depth,"changed physical state");
    std::cout << "PASS " << changes << " changed bytes out of " << picture.size() << '\n';
    return 0;
} catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
