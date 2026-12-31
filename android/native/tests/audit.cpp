// SPDX-License-Identifier: GPL-3.0-or-later
// Run without arguments for the audit. Optional args: mono f32le 44100 input, output prefix.
#include "ee/engine.h"
#include <stdexcept>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <vector>
using V=std::vector<float>;
using namespace ee;
void set(Effect& f,std::string_view k,float v){
    unsigned i=0;
    for(auto &p:f.params()){if(k==p.key){f.setParam(i,v);return;}++i;}
    throw std::runtime_error("unknown parameter");
}
void run(Effect& f,V& l,V& r,int block,int rate=48000){
    f.prepare(rate,block,2);
    for(int i=0;i<(int)l.size();i+=block){
        float* a[]={l.data()+i,r.data()+i};
        f.process(a,2,std::min(block,int(l.size())-i));
    }
}
float peak(const V& v){
    float m=0;
    for(float x:v){if(!std::isfinite(x))return INFINITY;m=std::max(m,std::abs(x));}
    return m;
}
V probe(const char* id,int block,int test,int mode=-1){
    auto f=createEffect(id);
    V l(24037),r(l.size());
    if(test==0){
        for(int i=0;i<(int)l.size();i++){
            l[i]=.11*sin(.026*i)+.06*sin(.00004*i*i);
            r[i]=.09*cos(.096*i);
        }
        if(std::string_view(id)=="equalizer")set(*f,"band15Gain",6);
    }else if(test!=1)l[63]=.25;
    if(test==3||test==4){
        unsigned i=0;
        for(auto &p:f->params())f->setParam(i++,test==3?p.min:p.max);
    }
    if(mode>=0){
        set(*f,"numBands",1);set(*f,"band0Frequency",4800);
        set(*f,"band0Type",4);set(*f,"band0Q",.9);
        set(*f,"band0Mode",mode);set(*f,"band0Slope",1);
    }
    run(*f,l,r,block);
    l.insert(l.end(),r.begin(),r.end());
    return l;
}
float diff(const V& a,V b){
    for(size_t i=0;i<a.size();i++)b[i]-=a[i];
    return peak(b);
}
int main(int argc,char**argv){
    if(argc==3){
        std::ifstream in(argv[1],std::ios::binary);
        V l;float x;
        while(in.read((char*)&x,4))l.push_back(x);
        V r=l;
        for(auto id:{"equalizer","compressor","multiband_compressor","crystalizer","limiter"}){
            auto f=createEffect(id);
            if(!f)return 2;
            if(std::string_view(id)=="equalizer"){
                set(*f,"band6Gain",3);set(*f,"band6Q",.85);
                set(*f,"band23Gain",2);set(*f,"band23Q",1);
            }
            run(*f,l,r,256,44100);
            std::ofstream out(std::string(argv[2])+id+".raw",std::ios::binary);
            out.write((char*)l.data(),l.size()*4);
        }
        return 0;
    }
    int errors=0;
    puts("effect,block_delta,silence,impulse,min,max,invalid_params,invalid_audio");
    for(auto info:allEffectInfos()){
        auto id=info.id;
        auto ref=probe(id,64,0);
        float delta=0;
        for(int b:{256,512,960,1920})delta=std::max(delta,diff(ref,probe(id,b,0)));
        float s=peak(probe(id,256,1)),p=peak(probe(id,256,2));
        float lo=peak(probe(id,256,3)),hi=peak(probe(id,256,4));
        EffectSlot slot(createEffect(id));
        slot.prepare(48000,256,2);slot.setEnabled(true);
        auto& f=slot.effect();
        unsigned bad=0;
        for(unsigned i=0;i<f.params().size();i++){
            float prev=f.getParam(i);f.setParam(i,NAN);
            bad+=!std::isfinite(f.getParam(i));f.setParam(i,prev);
        }
        V a(256),b(256);a[9]=NAN;b[37]=INFINITY;
        float* ptr[]={a.data(),b.data()};
        slot.process(ptr,2,256);
        bool invalid=!std::isfinite(peak(a)+peak(b));
        printf("%s,%.7g,%.7g,%.7g,%.7g,%.7g,%u,%d\n",id,delta,s,p,lo,hi,bad,invalid);fflush(stdout);
        errors+=bad || invalid || delta>1e-5f || s>1e-6f || !std::isfinite(delta+s+p+lo+hi);
    }
    auto v=probe("filter",64,2);
    auto leak=peak(V(v.begin()+v.size()/2,v.end()));
    fprintf(stderr,"filter leakage %.8g\n",leak);
    errors+=leak>1e-7;
    for(int i=0;i<7;i++){
        auto a=probe("equalizer",64,2,i);
        errors+=diff(a,probe("equalizer",960,2,i))>1e-6;
        fprintf(stderr,"mode %d peak %g\n",i,peak(a));
    }
    // Check Butterworth and Linkwitz-Riley crossover level at the cutoff.
    for(auto id:{"filter","equalizer"}){
        bool eq=std::string_view(id)=="equalizer";
        for(int mode:{2,4}){
            auto f=createEffect(id);
            if(eq){ set(*f,"numBands",1);set(*f,"band0Type",4); }
            set(*f,eq?"band0Frequency":"frequency",3000);
            set(*f,eq?"band0Mode":"mode",mode);
            V l(4800),r(l.size());
            for(int i=0;i<4800;i++)l[i]=std::sin(i*3.141592653589793/8);
            run(*f,l,r,256);
            double power=0;
            for(int i=2400;i<4800;i++)power+=l[i]*l[i];
            const double db=10*std::log10(power/1200);
            fprintf(stderr,"%s mode %d cutoff %.4f dB\n",id,mode,db);
            errors+=!std::isfinite(db)||std::abs(db+(mode==2?3.01:6.02))>.05;
        }
    }
    V x(48000);
    for(int i=0;i<48000;i++)x[i]=.25*std::sin(i*.13);
    for(auto id:{"loudness","autogain"}){
        auto f=createEffect(id);
        auto l=x,r=x;
        if(std::string_view(id)=="autogain")set(*f,"minimumHistory",2);
        run(*f,l,r,256);
        errors+=diff(x,l)>1e-5;
    }
    fprintf(stderr,"errors %d\n",errors);
    return errors||allEffectInfos().size()!=32;
}

