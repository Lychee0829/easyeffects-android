// Offline only. Usage: bench_crystalizer [output.f32]
#include "ee/effect.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <stdexcept>
static void set(ee::Effect& fx, std::string key, float x) {
    unsigned i=0;
    for(auto& p:fx.params()){
        if(key==p.key){fx.setParam(i,x);return;}
        ++i;
    }
    throw std::runtime_error(key);
}
int main(int argc,char**argv){
    using Clock=std::chrono::steady_clock;
    std::ofstream out;
    if(argc>1)out.open(argv[1],std::ios::binary);
    puts("rate,frames,fixed,mean_us,p95_us,p99_us,max_us,late,total");
    for(int rate:{48000,44100})for(int frames:{128,240,480})for(int fixed:{0,1}){
        auto fx=ee::createEffect("crystalizer");
        set(*fx,"useFixedQuantum",fixed);
        for(int b=0;b<13;b++)set(*fx,"intensityBand"+std::to_string(b),b%5-2);
        fx->prepare(rate,frames,2);
        std::vector<float> l(frames),r(frames);
        float* ptr[]={l.data(),r.data()};
        std::vector<double> times;
        int late=0;
        double total=0;
        unsigned seed=12345;
        for(int i=0;i<rate*3;i+=frames){
            for(int j=0;j<frames;j++){
                seed=1664525u*seed+1013904223u;
                l[j]=.12f*std::sin(.074*(i+j))+.05f*(seed/2147483648.0-1);
                r[j]=.1f*std::cos(.173*(i+j))-.3f*l[j];
            }
            auto t=Clock::now();
            fx->process(ptr,2,frames);
            double us=std::chrono::duration<double,std::micro>(Clock::now()-t).count();
            if(i>rate/4){
                times.push_back(us);
                late+=us>1e6*frames/rate;
                total+=us;
            }
            for(auto x:ptr){
                for(int j=0;j<frames;j++)if(!std::isfinite(x[j]))return 2;
                if(out.is_open())out.write((char*)x,frames*sizeof(float));
            }
        }
        std::sort(times.begin(),times.end());
        auto n=times.size();
        printf("%d,%d,%d,%.2f,%.2f,%.2f,%.2f,%d,%zu\n",rate,frames,fixed,total/n,times[n*95/100],times[n*99/100],times.back(),late,n);
    }
}
