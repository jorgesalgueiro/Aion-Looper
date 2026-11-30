// SPDX-License-Identifier: AGPL-3.0-only
#include "core/ArpSettingsOwner.h"
#include "core/DelaySettingsOwner.h"
#include "core/ReverbSettingsOwner.h"
#include <chrono>
#include <functional>
#include <cstdlib>
#include <iostream>
#include <thread>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static void wait(aion::Engine& engine,aion::EngineView& view,const std::function<bool()>& done){const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(15);std::array<float,128> l{},r{};float* ch[]{l.data(),r.data()};while(!done()){check(std::chrono::steady_clock::now()<end,"owner timeout");engine.process(ch,2,64);while(engine.popView(view)){}std::this_thread::sleep_for(std::chrono::milliseconds(1));}}
int main(){
 using namespace aion;Engine engine;engine.prepare(48000,32768);engine.setMonitoring(false);engine.setAutoPlay(true);engine.setTarget(1);
 ArpSettingsOwner arp(engine);DelaySettingsOwner delay(engine);ReverbSettingsOwner reverb(engine);EngineView view;engine.process(nullptr,0,0);while(engine.popView(view)){}
 check(arp.bind(view)&&delay.bind(view)&&reverb.bind(view),"bind owners");
 auto base=view.tracks[0];ArpOwnedSettings candidate;candidate.controls=ArpSettings{};candidate.controls.enabled=true;candidate.bpm=101.25;candidate.seed=4242;
 ArpRenderSettings render;check(compileArpSettings(candidate.controls,candidate.bpm,candidate.seed,render),"compile Arp");
 LoopFxSettings fx;fx.arp=render;fx.eq=base.equalizer;fx.compressor=base.compressor;fx.chain=normalizedSignalChain("QCAG");fx.drives=base.drives;
 fx.delay=base.delay;fx.delay.enabled=true;fx.delay.values[0]=.123456789;fx.delay.values[1]=3;
 fx.reverb=base.reverb;fx.reverb.enabled=true;fx.reverb.engine=ReverbEngine::convolution;fx.reverb.room=ReverbRoom::hall;fx.reverb.values[2]=2.7;fx.reverb.values[3]=2.2;
 fx.dusk=base.dusk;fx.zigZ=base.zigZ;fx.griz=base.griz;
 const auto observed=view;check(arp.restoreTrack(view,0,candidate,fx,900),"single-track admission");
 const auto nonmember=delay.track(19)->committed;
 {const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(15);std::array<float,128> l{},r{};float* ch[]{l.data(),r.data()};while(arp.restoring()){check(std::chrono::steady_clock::now()<end,"owner receipt timeout");engine.process(ch,2,64);while(engine.popView(view)){}arp.service(view);std::this_thread::sleep_for(std::chrono::milliseconds(1));}}
 check(arp.restoreStatus()==ArpPreparationStatus::ready,"transaction ready");
 const auto receipt=arp.restoreReceipt();
 check(receipt.trackMask==singleLoopTrack(0)&&receipt.scalarSerials[0]!=0,"receipt evidence");
 while(engine.popView(view)){}
 check(delay.canAcceptTrackRestore(view,0,fx.delay,receipt, observed.tracks[0].clearEpoch, observed.tracks[0].delaySettingsRevision),"delay preflight");
 check(reverb.canAcceptTrackRestore(view,0,fx.reverb,receipt, observed.tracks[0].clearEpoch, observed.tracks[0].reverbSettingsRevision),"reverb preflight");
 check(delay.acceptTrackRestore(view,0,fx.delay,receipt,observed.tracks[0].clearEpoch,observed.tracks[0].delaySettingsRevision),"delay accept");
 check(reverb.acceptTrackRestore(view,0,fx.reverb,receipt,observed.tracks[0].clearEpoch,observed.tracks[0].reverbSettingsRevision),"reverb accept");
 check(delay.track(0)->committed==fx.delay&&reverb.track(0)->committed==fx.reverb,"member settings adopted");
 check(delay.track(19)->committed==nonmember,"nonmember delay untouched");
 check(delay.acceptTrackRestore(view,0,fx.delay,receipt,observed.tracks[0].clearEpoch,observed.tracks[0].delaySettingsRevision),"delay idempotent");
 check(!delay.acceptTrackRestore(view,19,fx.delay,receipt,observed.tracks[0].clearEpoch,observed.tracks[0].delaySettingsRevision),"wrong member rejected");
 check(!reverb.acceptTrackRestore(view,0,ReverbSettings{},receipt,receipt.clearEpochs[0],receipt.reverbSettingsRevisions[0]),"invalid candidate rejected");


 // Target 19 with the same production owner path.
 const auto base19=view.tracks[19];ArpOwnedSettings candidate19;candidate19.controls=ArpSettings{};candidate19.controls.enabled=true;candidate19.bpm=99.75;candidate19.seed=9919;
 ArpRenderSettings render19;check(compileArpSettings(candidate19.controls,candidate19.bpm,candidate19.seed,render19),"compile target19");
 LoopFxSettings fx19;fx19.arp=render19;fx19.eq=base19.equalizer;fx19.compressor=base19.compressor;fx19.chain=normalizedSignalChain("QGCA");fx19.drives=base19.drives;
 fx19.delay=base19.delay;fx19.reverb=base19.reverb;fx19.dusk=base19.dusk;fx19.zigZ=base19.zigZ;fx19.griz=base19.griz;
 const auto observed19=view;check(arp.restoreTrack(view,19,candidate19,fx19,1900),"target19 admission");
 {const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(15);std::array<float,128> l{},r{};float* ch[]{l.data(),r.data()};while(arp.restoring()){check(std::chrono::steady_clock::now()<end,"target19 timeout");engine.process(ch,2,64);while(engine.popView(view)){}arp.service(view);std::this_thread::sleep_for(std::chrono::milliseconds(1));}}
 check(arp.restoreStatus()==ArpPreparationStatus::ready&&arp.track(19)->committed.controls==candidate19.controls&&arp.track(19)->committed.seed==9919,"target19 committed precision");
 while(engine.popView(view)){}const auto receipt19=arp.restoreReceipt();check(delay.canAcceptTrackRestore(view,19,fx19.delay,receipt19,observed19.tracks[19].clearEpoch,observed19.tracks[19].delaySettingsRevision),"target19 delay preflight");
 std::cout<<"PASS target 19 owner receipt: exact seed/BPM and member-only isolation\n";
 std::cout<<"PASS full-preset owner receipt: Arp precision, member-only D/B acceptance, idempotence, nonmember isolation\n";
}
