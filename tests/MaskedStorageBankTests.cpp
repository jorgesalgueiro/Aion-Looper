// SPDX-License-Identifier: AGPL-3.0-only
#include "core/ArpDelayStorage.h"
#include "core/DelayStorage.h"
#include "core/ReverbStorage.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
namespace {
thread_local bool watched=false,failNext=false;
unsigned operations=0;
void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
struct AudioScope {AudioScope(){operations=0;watched=true;}~AudioScope(){watched=false;check(operations==0,"masked storage callback new/delete");}};
}
void* operator new(std::size_t n){if(watched)++operations;if(failNext){failNext=false;throw std::bad_alloc();}if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p) noexcept {if(watched&&p)++operations;std::free(p);}
void operator delete[](void* p) noexcept {::operator delete(p);}
void operator delete(void* p,std::size_t) noexcept {::operator delete(p);}
void operator delete[](void* p,std::size_t) noexcept {::operator delete(p);}
using namespace aion;
struct Arp {
 using Store=ArpDelayStorage;
 static Store::Bank bank(){Store::Bank b;for(auto& s:b){s.values[0]=.01f;s.values[1]=.6f;s.values[2]=.7f;s.seed=77;}return b;}
 static bool request(Store& s,const Store::Bank& b,LoopTrackMask m){return s.requestBank(b,m);}
 static bool individual(Store& s,unsigned id,const Store::Bank& b){return s.request(id,b[id].values,b[id].seed,b[id].voicing);}
 static auto poll(Store& s,bool defer=false){return s.poll(37,defer);}
 static bool prepare(Store& s){return s.prepareBankCommit(37);}
 static const void* pointer(Store& s,unsigned id){return s.graph(id);}
 static void tick(Store& s,unsigned id,float l,float r,float& a,float& b){if(auto* g=s.graph(id))check(g->process(&l,&r,2,&a,&b,1),"Arp stereo render");else{a=l;b=r;}}
};
struct D {
 using Store=DelayStorage;
 static Store::Bank bank(){Store::Bank b;for(auto& s:b){s.values[0]=.01;s.values[3]=.7;}return b;}
 static bool request(Store& s,const Store::Bank& b,LoopTrackMask m){return s.canRequestBank(b,120,m)&&s.requestBank(b,120,m);}
 static bool individual(Store& s,unsigned id,const Store::Bank& b){return s.request(id,b[id],120);}
 static auto poll(Store& s,bool defer=false){return s.poll(120,defer);}
 static bool prepare(Store& s){return s.prepareBankCommit(120);}
 static const void* pointer(Store& s,unsigned id){return s.graph(id);}
 static void tick(Store& s,unsigned id,float l,float r,float& a,float& b){s.tick(id,l,r,a,b);}
};
template<bool Machine> struct B {
 using Store=ReverbStorage;
 static Store::Bank bank(){Store::Bank b;for(auto& s:b){s.values[2]=.1;s.values[1]=.7;s.engine=Machine?ReverbEngine::machine:ReverbEngine::convolution;s.plate[0]=.1;s.plate[3]=0;}return b;}
 static bool request(Store& s,const Store::Bank& b,LoopTrackMask m){return s.canRequestBank(b,m)&&s.requestBank(b,m);}
 static bool individual(Store& s,unsigned id,const Store::Bank& b){return s.request(id,b[id],0);}
 static auto poll(Store& s,bool defer=false){return s.poll(defer);}
 static bool prepare(Store& s){return s.prepareBankCommit();}
 static const void* pointer(Store& s,unsigned id){if constexpr(Machine)return s.plateGraph(id);else return s.graph(id);}
 static void tick(Store& s,unsigned id,float l,float r,float& a,float& b){check(s.tick(id,l,r,a,b),"Reverb stereo render");}
};
template<class T> void run(unsigned block,unsigned scenario){
 using Store=typename T::Store;
 auto actual=std::make_unique<Store>(),reference=std::make_unique<Store>();
 auto old=T::bank();for(unsigned id:{0u,7u,19u})old[id].enabled=true;
 for(auto* s:{actual.get(),reference.get()}){
  check(s->prepareStopped(8000),"prepare storage");
  {AudioScope audio;check(T::request(*s,old,allLoopTracks),"legacy full bank initializes fixture");}
  for(unsigned n=0;n<Store::capacity;++n){s->serviceWorker();AudioScope audio;if(T::poll(*s).bankInstalled)break;}
  check(T::pointer(*s,0)&&T::pointer(*s,7)&&T::pointer(*s,19),"initial owners installed");
 }
 unsigned frame=0;
 auto compare=[&](LoopTrackMask skip){AudioScope audio;
  for(unsigned n=0;n<block;++n,++frame)for(unsigned id=0;id<20;++id){
   const float l=float(.1*std::sin(frame*.071+id*.03)),r=float(.08*std::cos(frame*.037));float a,b,c,d;
   T::tick(*actual,id,l,r,a,b);T::tick(*reference,id,l,r,c,d);
   if(!includesLoopTrack(skip,id))check(a==c&&b==d,"unselected/rollback stereo tail and modulation PCM stays exact");
  }
 };
 for(unsigned n=0;n<8;++n)compare(0); // warm both tails and finish initial fades
 auto next=old;next[19].values[0]+=.002f;
 const auto mask=singleLoopTrack(19)|(scenario==4?singleLoopTrack(0):0);
 if(scenario==1)next[19].enabled=false;
 // A nonmember can contain invalid settings: it is not part of this request.
 next[6].values[0]=std::numeric_limits<float>::quiet_NaN();
 {AudioScope audio;check(!T::request(*actual,next,0)&&!T::request(*actual,next,allLoopTracks+1)&&!T::request(*actual,next,mask|(1u<<25)),"empty/out-of-range masks reject atomically");check(T::request(*actual,next,mask),"masked admission validates selected members only");
  check(!T::individual(*actual,19,old),"member cannot start an independent preparation");
  actual->cancel(5);check(actual->bankStatus()!=Store::BankStatus::none,"nonmember cancellation preserves bank");
  if(scenario==5){actual->clear(7);reference->clear(7);check(actual->bankStatus()!=Store::BankStatus::none,"nonmember clear cannot cancel or resurrect the selected replacement");}
  if(scenario==0){check(T::individual(*actual,7,old)&&T::individual(*reference,7,old),"nonmember individual work proceeds while masked bank prepares");}
 }
 for(unsigned id=0;id<20;++id)if(id!=7)check(actual->view(id).pending==includesLoopTrack(mask,id),"pending telemetry is scoped to members");
 std::array<const void*,20> owners{};std::array<std::uint64_t,20> installs{};
 if(scenario==2)failNext=true;
 for(unsigned n=0;n<Store::capacity;++n){
  actual->serviceWorker();reference->serviceWorker();
  if(scenario==4&&n==0)check(actual->bankStatus()==Store::BankStatus::pending,"one ready candidate cannot complete a two-member sparse set");
  {AudioScope audio;T::poll(*actual,true);T::poll(*reference,true);}
  if(actual->bankStatus()!=Store::BankStatus::pending&&!actual->view(7).pending&&!reference->view(7).pending)break;
 }
 check(!failNext,"worker allocation fault was actually injected");
 for(unsigned id=0;id<20;++id){owners[id]=T::pointer(*actual,id);installs[id]=actual->view(id).installation;}
 // Ready candidates have not changed any audible owner before coordinator commit.
 compare(0);
 if(scenario==2){AudioScope audio;check(actual->bankStatus()==Store::BankStatus::failed&&T::poll(*actual).bankFailed,"worker OOM fails whole selected set");}
 else if(scenario==3){AudioScope audio;check(actual->bankStatus()==Store::BankStatus::ready,"late cancellation fixture has ready candidates");actual->cancel(19);check(actual->bankStatus()==Store::BankStatus::none&&!T::poll(*actual).bankInstalled,"member cancellation prevents late adoption");}
 else {AudioScope audio;check(actual->bankStatus()==Store::BankStatus::ready&&T::prepare(*actual),"selected set preflight");actual->commitBank();}
 const bool committed=scenario!=2&&scenario!=3;
 for(unsigned id=0;id<20;++id)if(!committed||!includesLoopTrack(mask,id)){
  check(T::pointer(*actual,id)==owners[id]&&actual->view(id).installation==installs[id],"commit/failure cannot replace or increment an unselected owner");
 }
 if(committed)check((T::pointer(*actual,19)!=nullptr)==next[19].enabled,"selected enabled/disabled adoption");
 for(unsigned n=0;n<8;++n)compare(committed?mask:0);
 // Reclaim and prove recovery after terminal failure/cancellation/success.
 actual->serviceWorker();T::poll(*actual,true);
 {AudioScope audio;check(T::request(*actual,old,singleLoopTrack(19)),"masked storage recovers for a fresh request");actual->cancelBank();}
 actual->serviceWorker();{AudioScope audio;check(!T::poll(*actual).bankInstalled,"cancelled recovery never revives");}
}
int main(){
 for(unsigned block:{64u,128u})for(unsigned scenario=0;scenario<6;++scenario){run<Arp>(block,scenario);run<D>(block,scenario);run<B<false>>(block,scenario);run<B<true>>(block,scenario);}
 std::cout<<"PASS masked Arp/Delay/convolution/Machine storage: 64/128 exact stereo isolation, sparse/disabled masks, independent requests, cancel/OOM/recovery and callback heap\n";
}
