// Part of OpticalScene.h. Exposure is integrated in linear light first.
// Sampling is keyed by exposure and photosite. Calling another camera,
// pausing or repeating an exposure never consumes any global random state.
struct CameraSensor {
    bool active=false, mosaic=false;
    std::uint32_t key=0;
    float electrons=0, readSigma=0, k1=0, k2=0;

    bool parse(std::string& description) {
        std::istringstream in(description.substr(7));
        in.imbue(std::locale::classic());
        std::string format;
        std::int64_t sequence;
        if(!(in>>format>>sequence>>electrons>>readSigma>>k1>>k2) || in.peek()!=' ' ||
           (format!="rgb" && format!="rggb") || sequence<0 || sequence>4294967295LL ||
           !(electrons==0 || (electrons>=1 && electrons<=1.e8f)) ||
           !(readSigma>=0 && readSigma<=1.e5f) || (!electrons && readSigma) ||
           !(std::abs(k1)<=.5f && std::abs(k2)<=.5f)) return false;
        // The radial source coordinate must increase from centre to corner.
        auto slope=[&](float t) { return 1+3*k1*t+5*k2*t*t; };
        if(slope(1)<.05f || (k2>0 && slope(sat(-3*k1/(10*k2)))<.05f)) return false;
        if(!std::getline(in>>std::ws,description) || description.empty() || !in.eof()) return false;
        active=true;
        key=static_cast<std::uint32_t>(sequence);
        mosaic=format=="rggb";
        return true;
    }

    static std::uint32_t shuffle(std::uint32_t value) {
        value^=value>>16;
        value*=0x7feb352du;
        value^=value>>15;
        value*=0x846ca68bu;
        return value^(value>>16);
    }

    float sense(float signal, int index, int channel) const {
        if(!electrons) return signal;
        // Normal approximation for photon counts, plus independent Gaussian
        // read noise. Their variances add, so a single draw is sufficient.
        auto state=shuffle(key+0x6a09e667u)^static_cast<std::uint32_t>(index*3+channel);
        auto a=shuffle(state), b=shuffle(state+0x9e3779b9u);
        float u=((a>>9)+.5f)*(1.f/8388608);
        float phase=(b>>8)*(2*pi/16777216);
        float z=std::sqrt(-2*std::log(u))*std::cos(phase);
        float expected=std::max(0.f,signal)*electrons;
        return std::max(0.f,expected+z*std::sqrt(expected+sq(readSigma)))/electrons;
    }

    V irradiance(const std::vector<V>& linear,int w,int h,int i,int j) const {
        if(k1==0 && k2==0) return linear[j*w+i];
        float x=i+.5f-w*.5f, y=j+.5f-h*.5f;
        float t=4*(x*x+y*y)/(w*w+h*h);
        float drift=t*(k1+t*k2);
        float u=i+x*drift, v=j+y*drift;
        int a=static_cast<int>(std::floor(u)), b=static_cast<int>(std::floor(v));
        auto tap=[&](int c,int r) {
            return (c>=0 && c<w && r>=0 && r<h) ? linear[r*w+c] : V{};
        };
        return mix(mix(tap(a,b),tap(a+1,b),u-a),mix(tap(a,b+1),tap(a+1,b+1),u-a),v-b);
    }

    template<class Encode>
    void readout(const std::vector<V>& linear,int w,int h,std::string& bytes,Encode encode) const {
        std::vector<float> sites;
        if(mosaic) sites.resize(w*h);
        auto output=[&](int p,V v) {
            bytes[3*p]=encode(v.x);
            bytes[3*p+1]=encode(v.y);
            bytes[3*p+2]=encode(v.z);
        };
        for(int j=0;j<h;++j) for(int i=0;i<w;++i) {
            int p=j*w+i;
            auto v=irradiance(linear,w,h,i,j);
            if(!mosaic) {
                output(p,{sense(v.x,p,0),sense(v.y,p,1),sense(v.z,p,2)});
            } else {
                int channel=(i&1)+(j&1);
                sites[p]=sense(channel==0 ? v.x : channel==1 ? v.y : v.z,p,channel);
            }
        }
        if(!mosaic) return;
        // Bilinear colour reconstruction. Mirror one pixel at the border to
        // preserve the filter pattern even for odd-sized sensors.
        for(int j=0;j<h;++j) for(int i=0;i<w;++i) {
            int p=j*w+i;
            int l=i>0 ? -1 : 1, r=i+1<w ? 1 : -1;
            int t=j>0 ? -w : w, b=j+1<h ? w : -w;
            float x=.5f*(sites[p+l]+sites[p+r]);
            float y=.5f*(sites[p+t]+sites[p+b]);
            if((i^j)&1) {
                output(p,(j&1) ? V{y,sites[p],x} : V{x,sites[p],y});
            } else {
                float d=.25f*(sites[p+t+l]+sites[p+t+r]+sites[p+b+l]+sites[p+b+r]);
                float g=.5f*(x+y);
                output(p,(j&1) ? V{d,g,sites[p]} : V{sites[p],g,d});
            }
        }
    }
};
