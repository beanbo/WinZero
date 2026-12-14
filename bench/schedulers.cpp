// Optional experiment. enkiTS is supplied separately and never linked into the SDK.
#include "winzero/runtime.h"
#include "TaskScheduler.h"
#include <algorithm>
#include <cstdio>

class EnkiExecutor final : public wz::Executor {
    enki::TaskScheduler scheduler_;
public:
    EnkiExecutor() { scheduler_.Initialize(4); }
    ~EnkiExecutor() { scheduler_.WaitforAllAndShutdown(); }
    bool Run(size_t count,const wz::Partition& fn,std::stop_token stop) override {
        if (count>UINT32_MAX || stop.stop_requested()) return false;
        enki::TaskSet job((uint32_t)count,[&](enki::TaskSetPartition range,uint32_t) {
            if (!stop.stop_requested()) fn(range.start,range.end,stop);
        });
        scheduler_.AddTaskSetToPipe(&job);
        scheduler_.WaitforTask(&job);
        return !stop.stop_requested();
    }
};

int main() {
    wz::WindowsExecutor serial(1), windows(4);
    EnkiExecutor enki;
    wz::Executor* backends[]={&serial,&windows,&enki};
    for (size_t n : {256,20000,262144}) {
        std::vector<uint32_t> input(n), expected(n), output(n);
        for (size_t i=0;i<n;++i) input[i]=uint32_t(i*1234567);
        std::vector<double> samples[3];
        auto transform=[&](size_t begin,size_t end,std::stop_token) {
            for (size_t i=begin;i<end;++i) {
                uint32_t v=input[i];
                for (int j=0;j<20;++j) v=(v*1664525u+1013904223u)^(v>>17);
                output[i]=v;
            }
        };
        transform(0,n,{});
        expected=output;
        for (int iteration=0;iteration<110;++iteration) {
            for (int order=0;order<3;++order) {
                int backend=(iteration+order)%3;
                std::fill(output.begin(),output.end(),0);
                double start=wz::MonotonicSec();
                if (!backends[backend]->Run(n,transform)) return 1;
                double time=(wz::MonotonicSec()-start)*1e6;
                if (output!=expected) return 2;
                if (iteration>=10) samples[backend].push_back(time);
            }
        }
        for (int i=0;i<3;++i) {
            auto& series=samples[i];
            std::sort(series.begin(),series.end());
            printf("%zu %s p50_us=%.2f p95_us=%.2f\n",n,i==0?"serial":i==1?"windows":"enkiTS",
                   (series[49]+series[50])*.5,series[94]);
        }
    }
}
