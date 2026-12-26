// 唯一总线执行者。Python 只在停机时准备计划，运行中通过原子量发送命令。
#include "soem_bus.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <pthread.h>
#include <sys/mman.h>
#include <thread>
#include <time.h>
#include <cstdio>

namespace lustage {
namespace {
constexpr int64_t T = 4000000, Lease = 2000000000LL;
constexpr int Limit = 776;
enum Mode { Idle, Starting, Playing, Holding, Black, Fault };
enum Command { Run, Hold, Blank, Stop };
enum Failure { Ok, Setup, Heartbeat, Deadline, Wkc, Clock, NotReady, Feedback, Shutoff, Emergency };

int64_t now() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC,&t);
    return int64_t(t.tv_sec)*1000000000 + t.tv_nsec;
}
void sleep_to(int64_t ns) {
    timespec t{long(ns/1000000000),long(ns%1000000000)};
    while (clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&t,nullptr)==EINTR) {}
}

struct Status {
    int64_t mode{},failure{},frame{},cycles{},wkc{},expected{},target{},late_us{},max_us{},
        misses{},bad_wkc{},fifo{},pinned{},locked{},phase_us{},confirmed{},station{},feedback_errors{},
        dc_ns{},first_target{},last_checked{};
    Tx inputs[Limit]{};
    Rx sent[Limit]{};
    uint32_t hist[256]{};  // 10 us bins, last bucket >=2550 us
};
struct Program {
    std::vector<uint16_t> duty;
    std::vector<uint32_t> durations;
    std::vector<uint8_t> enabled;
    bool repeat{}, reset{};
};
struct Controller {
    SoemBus bus;
    std::vector<Device> devices;
    bool sim=false, maintenance=false;
    std::thread worker;
    std::atomic<bool> active{false};
    std::atomic<int> action{Stop};
    std::atomic<int64_t> last_contact{0};
    std::mutex lock;
    Status latest;
    std::string detail;
    bool setup_preop = false;
    Program plan;
    ~Controller(){halt();}
    void halt(){
        action = Stop;
        if(worker.joinable()) worker.join();
    }
    void publish(const Status& s){
        std::unique_lock<std::mutex> l(lock,std::try_to_lock);
        if(l) latest=s;
    }
    void run(int cpu,int priority);
};
Controller c;

// Capture the actual granted settings rather than reporting requested policy.
void scheduler(Status &s,int cpu,int priority){
    auto self=pthread_self();
    cpu_set_t mask;
    if(cpu>=0 && cpu<CPU_SETSIZE){
        CPU_ZERO(&mask); CPU_SET(cpu,&mask);
        if(!pthread_setaffinity_np(self,sizeof mask,&mask)){
            CPU_ZERO(&mask);
            s.pinned=!pthread_getaffinity_np(self,sizeof mask,&mask)&&CPU_ISSET(cpu,&mask)&&CPU_COUNT(&mask)==1;
        }
    }
    s.locked=mlockall(MCL_CURRENT)==0;
    if(priority>0){
        sched_param p{}; p.sched_priority=priority;
        int policy=0;
        if(!pthread_setschedparam(self,SCHED_FIFO,&p) && !pthread_getschedparam(self,&policy,&p))
            s.fifo=policy==SCHED_FIFO?p.sched_priority:0;
    }
}
void Controller::run(int cpu,int priority){
    Status s{};
    s.mode=Starting;
    size_t n=devices.size();
    Rx out[Limit]{},prev[Limit]{};
    int64_t wake=0,last_tx=0,dc=0;
    int64_t expected_cycle=-1;
    s.expected=sim?int(n)*3:0;
    bool started=false,finished=false;
    unsigned warm=0;
    uint32_t remaining=plan.durations[0];
    size_t index=0;
    // Never call Python, SDO or file I/O from the cyclic loop.
    scheduler(s,cpu,priority);
    if(!sim && !bus.start()) s.failure=Setup;
    else {
        started=true;
        if(!sim)s.expected=bus.expected();
        wake=now();
    }
    while(!s.failure && !finished && action!=Stop){
        sleep_to(wake);
        const int64_t tx=now();
        const int cmd=action;
        if(cmd==Stop)break;
        if(tx-last_contact.load()>Lease){ s.failure=Heartbeat; break; }
        const auto late=std::max<int64_t>(0,(tx-wake)/1000);
        s.late_us=late;s.max_us=std::max(s.max_us,late);
        ++s.hist[std::min<int64_t>(255,late/10)];
        const bool streaming=warm>=16 && !plan.reset;
        const int64_t projected=sim ? (int64_t(s.cycles)+1)*T+800000 :
            (last_tx ? dc+tx-last_tx : tx);
        const int64_t k=projected/T;
        if(late>=3500 || (streaming && (projected%T>=2800000 || k!=expected_cycle))){
            ++s.misses;
            // The virtual ESC has no physical clock. Record any missed slots
            // without turning ordinary scheduler jitter into a transport fault.
            if(!sim){s.failure=Deadline;break;}
        }
        s.target=streaming?uint16_t(k+1):0;
        s.frame=index;
        for(size_t i=0;i<n;i++){
            Rx &x=out[i]; x={};
            if(!plan.enabled[i]) continue;
            if(plan.reset && warm==10)x.control=2;
            if(streaming){
                x.control=1;
                x.target=uint16_t(s.target);
                if(cmd!=Blank)std::copy_n(&plan.duty[(index*n+i)*6],6,x.duty);
            }
        }
        if(sim){
            dc=projected;
            for(size_t i=0;i<n;i++)
                s.inputs[i]={uint16_t(3|(prev[i].control==1?12:0)|(devices[i].fan?128:0)),prev[i].target};
            s.wkc=s.expected;
        }else s.wkc=bus.exchange(out,s.inputs,dc);
        ++s.cycles;
        if(s.wkc!=s.expected){++s.bad_wkc;s.failure=Wkc;break;}
        if(dc<=0 || (streaming && !sim && dc/T!=k)){s.failure=Clock;break;}
        s.phase_us=dc%T/1000;
        s.dc_ns=dc;
        if(streaming && !s.first_target)s.first_target=k+1;
        last_tx=tx;
        expected_cycle=dc/T+1;
        // Centre the send time near +0.8 ms. A positive phase error advances
        // the next wake-up. Hard stop on a skipped grid after enable.
        int64_t err=(dc%T)-800000;
        if(err>T/2)err-=T;
        if(err<-T/2)err+=T;
        if(!sim && !warm)wake=tx+T-err;
        else wake+=T-(sim?0:std::clamp<int64_t>(err/4,-100000,100000));
        for(size_t i=0;i<n;i++){
            if(!plan.enabled[i])continue;
            const auto &r=s.inputs[i];
            if(warm>=15 && ((r.status&35)!=3)){
                s.failure=NotReady;s.station=i+1;break;
            }
            if(prev[i].control==1 && ((r.status&12)!=12 || r.applied!=prev[i].target)){
                s.failure=Feedback;s.station=i+1;++s.feedback_errors;break;
            }
        }
        if(!s.failure && streaming && s.first_target<=k)s.last_checked=k;
        std::copy_n(out,n,s.sent);
        std::copy_n(out,n,prev);
        if(warm<16){++warm;if(plan.reset && warm==16)finished=true;}
        else {
            s.mode=cmd==Hold?Holding:(cmd==Blank?Black:Playing);
            if(cmd==Run && --remaining==0){
                if(++index==plan.durations.size()){
                    if(plan.repeat)index=0;
                    else finished=true;
                }
                if(!finished)remaining=plan.durations[index];
            }
        }
        publish(s);
    }
    // On ordinary completion wait for the final scheduled edge before
    // withdrawing enable. Explicit stop and any fault take precedence.
    if(started){
        if(finished && !s.failure && action!=Stop && !plan.reset){
            sleep_to(wake);
            if(sim && action!=Stop)s.last_checked=s.dc_ns/T+1;
            if(!sim && action!=Stop){
                for(size_t i=0;i<n;i++){
                    std::fill_n(out[i].duty,6,0);
                    if(out[i].control==1)++out[i].target;
                }
                if(bus.exchange(out,s.inputs,dc)!=s.expected){s.failure=Wkc;++s.bad_wkc;}
                else for(size_t i=0;i<n;i++){
                    if(plan.enabled[i] && ((s.inputs[i].status&44)!=12 || s.inputs[i].applied!=s.target)){
                        s.failure=Feedback;++s.feedback_errors;s.station=i+1;break;
                    }
                }
                if(!s.failure){
                    s.last_checked=s.dc_ns/T+1;
                    sleep_to(wake+T);
                }
            }
        }
        std::fill_n(out,n,Rx{});
        for(int j=0;j<5 && !s.confirmed;j++){
            if(sim){for(size_t i=0;i<n;i++)s.inputs[i]={uint16_t(3|(devices[i].fan?128:0)),0};s.confirmed=1;}
            else {
                int w=bus.exchange(out,s.inputs,dc);
                s.confirmed=w==s.expected && std::all_of(s.inputs,s.inputs+n,[](Tx t){return (t.status&12)==0;});
                if(!s.confirmed)sleep_to(now()+T);
            }
        }
        if(!s.confirmed && !s.failure)s.failure=Shutoff;
        if(!sim){
            bus.stop();
            if(!bus.error().empty()){
                s.confirmed=0;
                if(!s.failure)s.failure=Shutoff;
            }
        }
    }else if(!sim){
        bus.stop();
        // 启动阶段只发送过禁光帧。单独复核 AL，不伪造周期关断确认。
        setup_preop = bus.verify_preop();
    }
    if(s.locked)munlockall();
    s.mode=s.failure?Fault:Idle;
    std::lock_guard<std::mutex> guard(lock);
    latest=s;
    if(s.failure==Setup)detail=bus.error();
    active=false;
}
} // namespace
} // namespace lustage

// Small C ABI. All counts/indices are checked again at this boundary.
using namespace lustage;
extern "C" {
const char* lm_error(){
    return c.bus.error().c_str();
}
const char* lm_setup_error(){return c.detail.c_str();}
int lm_setup_preop(){return c.setup_preop?1:0;}
int lm_open(const char* nic,int mode){
    c.sim=mode==0;c.maintenance=mode==2;
    c.devices.clear();
    if(c.sim){
        for(int lamp:{37,480,481,776}){
            Device d;char uid[25]{};
            std::snprintf(uid,sizeof uid,"53494D0000000000%08X",unsigned(c.devices.size()+1));
            d.uid=uid;d.lamp=lamp;d.ma={300,300,300,0,0,0};
            d.temp_valid=true;d.temp=235+int(c.devices.size())*7;d.calibration=1;
            c.devices.push_back(d);
        }
    }else if(!c.bus.open(nic,c.devices,c.maintenance))return -1;
    if(c.devices.empty()||c.devices.size()>Limit)return -1;
    return int(c.devices.size());
}
int lm_read(int i,char *uid,int *v,int refresh){
    if(i<0||size_t(i)>=c.devices.size())return 0;
    auto& d=c.devices[i];
    if(refresh && !c.sim && !c.maintenance && (c.active || !c.bus.refresh(i,d)))return 0;
    std::snprintf(uid,25,"%s",d.uid.c_str());
    v[0]=d.lamp;v[1]=d.display;v[2]=d.led;v[3]=d.period;v[4]=d.fan;v[5]=d.mode;
    std::copy_n(d.ma.begin(),6,v+6);
    v[12]=d.temp;v[13]=d.temp_valid;v[14]=d.fault;v[15]=d.calibration;
    std::copy_n(d.counters.begin(),4,v+16);
    return 1;
}
// 单独导出扩展诊断，不改变 lm_read 的 20 元素缓冲区。
int lm_dac(int i, uint32_t *v){
    if(!v || i<0 || size_t(i)>=c.devices.size())return 0;
    const auto& d=c.devices[i];
    v[0]=d.dac_version; v[1]=d.dac_error; v[2]=d.dac_detail;
    return 1;
}
int lm_set(int i,const int *v){
    if(c.active||c.maintenance||i<0||size_t(i)>=c.devices.size())return 0;
    auto d=c.devices[i];
    d.lamp=v[0];d.display=v[1];d.led=v[2];d.period=v[3];d.fan=v[4];d.mode=v[5];
    std::copy_n(v+6,6,d.ma.begin());
    if(!c.sim && !c.bus.configure(i,d))return 0;
    c.devices[i]=d;
    return 1;
}
int lm_play(int frames,const uint16_t* values,const uint32_t* lengths,const uint8_t* enabled,
            int loop,int reset,int cpu,int priority){
    if(c.active||c.maintenance||frames<=0||frames>4096)return 0;
    c.halt();
    const size_t n=c.devices.size();
    c.latest={}; c.latest.mode=Starting;c.detail.clear();c.setup_preop=false;
    c.plan.duty.assign(values,values+size_t(frames)*n*6);
    c.plan.durations.assign(lengths,lengths+frames);
    c.plan.enabled.assign(enabled,enabled+n);
    c.plan.repeat=loop;c.plan.reset=reset;
    c.action=Run;c.active=true;c.last_contact=now();
    try {c.worker=std::thread([](int core,int prio){
        try {c.run(core,prio);}
        catch(...){
            if(!c.sim)c.bus.stop();
            std::lock_guard<std::mutex> g(c.lock);
            c.latest.mode=Fault;c.latest.failure=Emergency;c.active=false;
        }
    },cpu,priority);}
    catch(...){c.active=false;return 0;}
    return 1;
}
void lm_command(int op){
    // 禁光一经请求，仅后续新的 lm_play 可以解除。不能被同周期的继续/保持覆盖。
    if(op==Stop){c.action=Stop;return;}
    if(op<Run || op>Blank)return;
    int previous=c.action.load();
    while(previous!=Stop && !c.action.compare_exchange_weak(previous,op)){}
}
int lm_status(int64_t* v,uint16_t *rx,uint32_t *hist,uint16_t *outputs){
    c.last_contact=now();
    std::lock_guard<std::mutex> g(c.lock);
    const auto& s=c.latest;
    static_assert(offsetof(Status,inputs)==21*sizeof(int64_t));
    std::memcpy(v,&s,offsetof(Status,inputs));
    std::memcpy(rx,s.inputs,c.devices.size()*sizeof(Tx));
    std::memcpy(hist,s.hist,sizeof(s.hist));
    std::memcpy(outputs,s.sent,c.devices.size()*sizeof(Rx));
    return c.active?1:0;
}
int lm_sii_station(int station,uint8_t *p,int write){
    if(c.active||!c.maintenance||!p||station<1||size_t(station)>c.devices.size()||
       (write!=0&&write!=1))return 0;
    const auto index=size_t(station-1);
    std::vector<uint8_t> data;
    if(write){data.assign(p,p+2048);return c.bus.write_sii(index,data);}
    if(!c.bus.read_sii(index,data)||data.size()!=2048)return 0;
    std::copy(data.begin(),data.end(),p);
    return 1;
}
int lm_sii(uint8_t *p,int write){
    return c.devices.size()==1 ? lm_sii_station(1,p,write) : 0;
}
void lm_close(){
    c.halt();
    if(!c.sim)c.bus.close();
}
}
