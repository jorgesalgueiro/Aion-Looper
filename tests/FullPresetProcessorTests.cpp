// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include <cstdlib>
#include <iostream>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
int main(int argc,char** argv){
 const int block=argc>1?std::atoi(argv[1]):64;AionProcessor p;p.setPlayConfigDetails(2,2,8000,block);p.prepareToPlay(8000,block);juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 p.processBlock(audio,midi);p.serviceOwnersForTest();
 check(p.applyFullPresetTrack(0,"Voice (Lead)"),"full preset admission");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 if(!(p.fullPresetAccepted()&&!p.fullPresetPending()))std::cerr<<"DBG pending="<<p.fullPresetPending()<<" accepted="<<p.fullPresetAccepted()<<" ownerRestoring="<<p.fullPresetOwnerRestoring()<<" ownerStatus="<<(int)p.fullPresetOwnerStatus()<<"\\n";
 check(p.fullPresetAccepted()&&!p.fullPresetPending(),"full preset accepted");
 const auto track=p.inspectAudioThread(0).track;
 check(track.equalizer.values[0]==90&&track.compressor.values[0]==-18&&track.equalizer.values[3]==1200,"Processor target FX caches/audio");
 check(!p.applyFullPresetTrack(1,"Ambient Wash"),"needs-decision preset rejected");
 check(!p.fullPresetPending(),"rejected preset leaves no pending owner");
 juce::Array<juce::var> req;auto* op=new juce::DynamicObject;op->setProperty("operation","snapshot");req.add(juce::var(op));auto reply=p.request(req);auto* snapshot=reply.getDynamicObject();check(snapshot!=nullptr,"snapshot reply");auto* presets=snapshot->getProperty("fullPresets").getArray();check(presets&&presets->size()==21,"snapshot catalog size");unsigned available=0;for(const auto& item:*presets)if(static_cast<bool>(item.getProperty("available",juce::var(false))))++available;check(available==18,"snapshot 18 available");auto* tracks=snapshot->getProperty("tracks").getArray();check(tracks&&tracks->getReference(0).getProperty("name",juce::var()).toString()=="Voice (Lead)","reference name applied after ready receipt");
 for(unsigned t=0;t<500;++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 juce::Array<juce::var> req2;auto* op2=new juce::DynamicObject;op2->setProperty("operation","fullPreset");op2->setProperty("action","apply");op2->setProperty("track",0);op2->setProperty("name","Ambient Pad");op2->setProperty("generation",snapshot->getProperty("generation"));req2.add(juce::var(op2));auto reply2=p.request(req2);check(static_cast<bool>(reply2.getProperty("ok",juce::var(false))),"second admission after settle");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending(),"second accepted after settle");

 std::cout<<"PASS production Processor full-preset owner: ready admission, callback/service adoption, needs-decision rejection\n";
}
