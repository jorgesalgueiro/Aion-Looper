// SPDX-License-Identifier: AGPL-3.0-only
#include "RenderedOutputCapture.h"
#include "core/LoopBank.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <thread>

namespace {thread_local bool watching=false;std::atomic<unsigned> allocations{0};}
void* operator new(std::size_t n){if(watching)++allocations;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {if(watching&&p)++allocations;std::free(p);}
void operator delete(void* p,std::size_t) noexcept {::operator delete(p);}
namespace {
void check(bool value,const char* text){if(!value){std::cerr<<"FAIL: "<<text<<'\n';std::exit(1);}}
using Capture=aion::test::RenderedOutputCapture;
void ownership(unsigned block){
    Capture capture(block*3);std::array<float,128> left{},right{};
    left.fill(.25f);right.fill(-.125f);
    check(!capture.requestStart(0)&&capture.requestStart(1),"valid capture admission");
    check(!capture.requestStart(2),"pending capture cannot be replaced");
    watching=true;capture.append(left.data(),right.data(),block,9000,7,42);watching=false;
    check(capture.started()->frame==9000&&capture.started()->generation==7&&capture.started()->callbackSerial==42,
        "native clock/generation/callback header");
    check(capture.data().empty()&&!capture.requestStart(2),"active storage cannot be read or replaced");
    capture.requestStop();
    watching=true;capture.append(left.data(),right.data(),block,9000+block,7);watching=false;
    check(capture.completed()->frames==block*2&&!capture.completed()->truncated,"stop includes its final block");
    check(!capture.requestStart(2),"unpublished completion retains storage ownership");
    for(unsigned i=0;i<block*2;++i)check(capture.data()[i*2]==.25f&&capture.data()[i*2+1]==-.125f,"exact stereo evidence");
    check(capture.release()&&capture.requestStart(2),"publication releases capacity");
    watching=true;capture.append(left.data(),right.data(),block,0,8);watching=false;
    check(capture.started()->frame==0&&capture.started()->generation==8,"new generation uses its own clock origin");
    watching=true;capture.append(left.data(),right.data(),block,block,9);watching=false;
    check(capture.completed()->discontinuous&&capture.completed()->frames==block,"generation change cannot mix evidence");
    check(capture.release()&&capture.requestStart(3),"discontinuous capture recovery");
    watching=true;capture.append(left.data(),right.data(),block,500,10);capture.append(left.data(),right.data(),block,501+block,10);watching=false;
    check(capture.completed()->discontinuous,"clock gap is explicit");
    Capture shortCapture(17);check(shortCapture.requestStart(4),"partial-capacity admission");
    watching=true;shortCapture.append(left.data(),right.data(),block,50,1);watching=false;
    check(shortCapture.completed()->frames==17&&shortCapture.completed()->truncated&&shortCapture.data().size()==34,"partial tail is counted exactly");
    Capture stopped(block);check(stopped.requestStart(5),"immediate-stop admission");stopped.requestStop();
    watching=true;stopped.append(left.data(),right.data(),block,12,1);watching=false;
    check(stopped.completed()->frames==block&&!stopped.completed()->truncated,"stop at exact capacity is complete");
}
void concurrentPublication(){
    Capture capture(1024);std::atomic<bool> done=false;
    std::thread audio([&]{std::array<float,64> l{},r{};l.fill(.25f);r.fill(-.125f);std::uint64_t frame=0;
        while(!done.load()){watching=true;capture.append(l.data(),r.data(),64,frame,1);watching=false;frame+=64;std::this_thread::yield();}});
    for(std::uint32_t serial=1;serial<=1000;++serial){
        check(capture.requestStart(serial),"concurrent capture admission");
        while(!capture.started())std::this_thread::yield();
        capture.requestStop();
        while(!capture.completed())std::this_thread::yield();
        check(capture.completed()->start.serial==serial&&!capture.requestStart(serial+1),"serial stays owned through publication");
        const auto data=capture.data();for(std::size_t i=0;i<data.size();i+=2)check(data[i]==.25f&&data[i+1]==-.125f,"publication never sees overwritten PCM");
        check(capture.release(),"concurrent completion release");
    }
    done=true;audio.join();
}
void constantConditioning(unsigned block){
    auto bank=std::make_unique<aion::LoopBank>();bank->prepare(8192,0,8000);
    bank->configureSync({aion::SyncMode::fixed,600,1,1,4,false});
    check(bank->apply(aion::LoopAction::record,0),"static constant capture admitted");
    for(unsigned i=0;i<1761;++i){watching=true;if(i%block==0)bank->beginBlock();bank->tick({.2f,.1f});watching=false;}
    for(unsigned n=0;bank->finalizationPending()&&n<5000;++n){bank->beginBlock();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    check(!bank->finalizationPending()&&bank->view()[0].length==800,"constant capture has the planned length");
    watching=true;const bool admitted=bank->requestExport(0,bank->trackView(0).waveformId);watching=false;check(admitted,"conditioned PCM export admitted");
    aion::WavExport out;bool ready=false;
    for(unsigned n=0;n<5000&&!ready;++n){ready=bank->popExport(out);if(!ready)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    check(ready&&out.bytes.size()==44+800*4,"conditioned stereo WAV length");
    for(unsigned channel=0;channel<2;++channel){
        const float input=channel?.1f:.2f;std::array<float,800> expected{};double sum=0;
        for(unsigned i=0;i<800;++i){expected[i]=i<160?static_cast<float>(double(input)+double(input)*(1.-double(i)/160)):input;sum+=expected[i];}
        const double mean=sum/800;
        for(unsigned i=0;i<800;++i){const float sample=static_cast<float>(double(expected[i])-mean);
            const auto code=static_cast<std::int16_t>(sample*(sample<0?32768.:32767.));
            const auto offset=44+(i*2+channel)*2;
            check(out.bytes[offset]==(static_cast<std::uint16_t>(code)&255)&&out.bytes[offset+1]==(static_cast<std::uint16_t>(code)>>8),"tail fold + DC removal + WAV encoding matches every sample code");}
    }
}
}
int main(){for(unsigned block:{64u,128u}){ownership(block);constantConditioning(block);}concurrentPublication();check(allocations==0,"zero callback allocation/free");std::cout<<"PASS capture ownership, native clock epochs, 1000 concurrent publications and exact constant-conditioning WAV at 64/128\n";}
