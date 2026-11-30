// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include <cstdlib>
#include <iostream>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
int main(int argc,char** argv){
 const int block=argc>1?std::atoi(argv[1]):64;AionProcessor p;p.setPlayConfigDetails(2,2,8000,block);p.prepareToPlay(8000,block);juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 p.processBlock(audio,midi);p.serviceOwnersForTest();
 juce::Array<juce::var> snapReq;auto* snapOp=new juce::DynamicObject;snapOp->setProperty("operation","snapshot");snapReq.add(juce::var(snapOp));auto snapReply=p.request(snapReq);auto* snapshot=snapReply.getDynamicObject();check(snapshot!=nullptr,"snapshot reply");
 const auto call=[&](const char* name,unsigned target=0){juce::Array<juce::var> r;auto* o=new juce::DynamicObject;o->setProperty("operation","fullPreset");o->setProperty("action","apply");o->setProperty("track",static_cast<int>(target));o->setProperty("name",name);o->setProperty("generation",snapshot->getProperty("generation"));r.add(juce::var(o));return p.request(r);};
 auto first=call("Voice (Lead)");check(static_cast<bool>(first.getProperty("ok",juce::var(false))),"first command admission");
 auto duringPending=call("Ambient Pad");check(!static_cast<bool>(duringPending.getProperty("ok",juce::var(false)))&&!p.fullPresetPending()==false,"rapid second while first pending follows busy policy");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending()&&p.fullPresetStatusText()=="ready","first command ready");
 const auto track=p.inspectAudioThread(0).track;
 check(track.equalizer.values[0]==90&&track.compressor.values[0]==-18&&track.equalizer.values[3]==1200,"Processor target FX caches/audio");
 // No settling callbacks between the first ready receipt and these immediate requests.
 auto immediateSame=call("Voice (Lead)");check(!static_cast<bool>(immediateSame.getProperty("ok",juce::var(false)))&&!p.fullPresetPending(),"immediate identical preset rejected before admission");
 auto immediate=call("Ambient Pad");
 check(!static_cast<bool>(immediate.getProperty("ok",juce::var(false)))&&!p.fullPresetPending(),"immediate second rejected before admission");
 snapReply=p.request(snapReq);snapshot=snapReply.getDynamicObject();auto* tracks=snapshot->getProperty("tracks").getArray();check(tracks&&tracks->getReference(0).getProperty("name",juce::var()).toString()=="Voice (Lead)","first terminal/name preserved after busy reject");
 check(p.fullPresetAccepted()&&p.fullPresetStatusText()=="ready","first accepted terminal retained");
 // Bounded recovery: a new user request after actual readiness succeeds.
 for(unsigned t=0;t<500;++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 auto settled=call("Ambient Pad");check(static_cast<bool>(settled.getProperty("ok",juce::var(false))),"settled second admission");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending()&&p.fullPresetStatusText()=="ready","settled second accepted");
 auto* presets=snapshot->getProperty("fullPresets").getArray();check(presets&&presets->size()==21,"snapshot catalog size");unsigned available=0;for(const auto& item:*presets)if(static_cast<bool>(item.getProperty("available",juce::var(false))))++available;check(available==18,"snapshot 18 available");

 // Target 19 follows the same immediate-busy and settled-recovery policy.
 auto first19=call("Voice (Lead)",19);check(static_cast<bool>(first19.getProperty("ok",juce::var(false))),"target19 first admission");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending(),"target19 first ready");
 auto immediate19=call("Ambient Pad",19);check(!static_cast<bool>(immediate19.getProperty("ok",juce::var(false)))&&!p.fullPresetPending(),"target19 immediate rejected");
 for(unsigned t=0;t<500;++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 auto settled19=call("Ambient Pad",19);check(static_cast<bool>(settled19.getProperty("ok",juce::var(false))),"target19 settled admission");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending(),"target19 settled ready");
 check(!p.applyFullPresetTrack(1,"Ambient Wash"),"needs-decision preset rejected");check(!p.fullPresetPending(),"rejected preset leaves no pending owner");
 std::cout<<"PASS production Processor full-preset owner: first/zero-delay/immediate-busy/settled commands, snapshot and needs-decision rejection\n";
}
