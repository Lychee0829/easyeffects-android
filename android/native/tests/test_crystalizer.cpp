// SPDX-License-Identifier: GPL-3.0-or-later
#include "ee/effect.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <stdexcept>

using Samples = std::vector<float>;
static void set(ee::Effect& fx, const std::string& key, float x) {
    unsigned i = 0;
    for (auto& p : fx.params()) {
        if (p.key == key) { fx.setParam(i, x); return; }
        ++i;
    }
    throw std::runtime_error(key);
}
static int errors;
static Samples process(ee::Effect& fx, Samples x, int rate, int block, int change=0) {
    fx.prepare(rate,block,2);
    Samples r(x.size());
    for (int i=0; i<int(x.size()); i+=block) {
        if (i==12288 && change==1) set(fx,"oversamplingQuality",9);
        if (i==12288 && change==3) set(fx,"outputGain",-12);
        if (i==12288 && change==2) {
            for(int b=0;b<13;++b) set(fx,"muteBand"+std::to_string(b),1);
        }
        float* ptr[] = {x.data()+i,r.data()+i};
        fx.process(ptr,2,std::min(block,int(x.size())-i));
    }
    for(size_t i=0;i<x.size();++i)
        if(!std::isfinite(x[i]) || r[i]!=0) {++errors;break;}
    return x;
}
static float diff(const Samples& a,const Samples& b){
    float m=0;
    for(size_t i=0;i<a.size();++i)m=std::max(m,std::abs(a[i]-b[i]));
    return m;
}
int main(int argc,char** argv) {
    constexpr double pi=3.141592653589793;
    for(int rate:{44100,48000,96000}) for(int mode:{0,1,2}) {
        auto f=ee::createEffect("crystalizer");
        set(*f,"oversampling",mode!=0);
        set(*f,"useFixedQuantum",mode==2);
        set(*f,"adaptiveIntensity",0);
        Samples x(32768);
        x[500]=.1f;
        auto h=process(*f,x,rate,256);
        int lag=int(std::max_element(h.begin(),h.end())-h.begin())-500;
        if(lag<0 || lag>8000)return 2;
        const double w=2*pi*11003/rate;
        for(size_t i=0;i<x.size();i++) x[i]=float(.1*std::sin(w*i));
        auto a=process(*f,x,rate,64);
        auto b=process(*f,x,rate,997);
        // With equal band weights, the complementary FIRs sum to a pure delay.
        double gain=3-2*std::cos(w/(mode?2:1)), worst=0;
        for(int i=10000;i<int(x.size());++i)
            worst=std::max(worst,std::abs(a[i]-gain*x[i-lag]));
        for(int k=0;k<13;k++)set(*f,"bypassBand"+std::to_string(k),1);
        auto bypass=process(*f,x,rate,512);
        double dry=0;
        for(int i=10000;i<int(x.size());++i)
            dry=std::max(dry,std::abs(double(bypass[i]-x[i-lag])));
        printf("%d mode %d latency %d max_error %.8g bypass_error %.8g block_delta %.8g\n",
               rate,mode,lag,worst,dry,diff(a,b));
        errors+=worst>.0001 || dry>.0001 || diff(a,b)>1e-6;
    }
    auto fx=ee::createEffect("crystalizer");
    set(*fx,"oversampling",0);
    Samples dc(24576,.125f);
    auto ref=process(*fx,dc,48000,256);
    auto changed=process(*fx,dc,48000,256,1);
    auto muted=process(*fx,dc,48000,256,2);
    float step=0;
    for(int i=12288;i<int(dc.size());++i)step=std::max(step,std::abs(muted[i]-muted[i-1]));
    printf("inactive_quality_delta %.8g mute_step %.8g\n",diff(ref,changed),step);
    errors+=diff(ref,changed)>1e-6 || step>.002 || std::abs(muted.back())>1e-6;
    auto gain=ee::createEffect("crystalizer");
    auto g=process(*gain,dc,48000,256,3);
    float jump=0;
    for(int i=12288;i<int(g.size());++i)jump=std::max(jump,std::abs(g[i]-g[i-1]));
    printf("gain_step %.8g final %.8g\n",jump,g.back());
    errors+=jump>.002 || std::abs(g.back()-.125*std::pow(10.,-.6))>1e-5;
    for(int k=0;k<13;k++){
        auto band=ee::createEffect("crystalizer");
        for(int b=0;b<13;b++) set(*band,"muteBand"+std::to_string(b),b!=k);
        Samples impulse(8192);
        impulse[1500]=.2f;
        auto isolated=process(*band,impulse,48000,256);
        errors+=*std::max_element(isolated.begin(),isolated.end())<1e-6;
    }
    if(argc==3){
        std::ifstream in(argv[1],std::ios::binary);
        Samples x;
        float sample;
        while(in.read((char*)&sample,4))x.push_back(sample);
        if(x.empty())return 3;
        x.resize(x.size()+8192);
        for(int mode:{0,1}){
            auto f=ee::createEffect("crystalizer");
            set(*f,"oversampling",mode);
            if(!mode)set(*f,"adaptiveIntensity",0);
            auto result=process(*f,x,44100,256);
            std::ofstream out(std::string(argv[2])+std::to_string(mode)+".raw",std::ios::binary);
            out.write((char*)result.data(),result.size()*sizeof(float));
            if(!mode){
                set(*f,"outputGain",-3);
                auto safe=process(*f,x,44100,256);
                float peak=0;
                for(float y:safe)peak=std::max(peak,std::abs(y));
                printf("output -3 dB peak %.8g\n",peak);
            }
        }
    }
    printf("errors %d\n",errors);
    return errors!=0;
}
