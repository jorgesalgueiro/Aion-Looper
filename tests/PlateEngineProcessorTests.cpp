// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <cstdlib>
#include <iostream>
#include <thread>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
int main(int argc,char** argv){juce::ScopedJuceInitialiser_GUI gui;const int block=argc==2?juce::String(argv[1]).getIntValue():64;check(block==64||block==128,"64/128");
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
 auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};pump();auto s=snapshot();
 auto request=[&](const char* json){auto r=juce::JSON::parse(json);r.getDynamicObject()->setProperty("generation",s["generation"]);r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));return p->request({r});};
 auto settle=[&]{for(unsigned n=0;n<3000;++n){pump();s=snapshot();if(!static_cast<bool>(s["tracks"][0]["reverbBusy"])){check(!p->inspectAudioThread(0).track.reverbTransitioning,"public readiness retains actual audio transition");check(s["tracks"][0]["reverbReady"],"exact successful engine edit receipt");return;}std::this_thread::sleep_for(std::chrono::milliseconds(1));}check(false,"engine settle deadline");};
 check(request(R"({"operation":"reverb","track":0,"action":"preset","preset":"hall"})")["queued"],"convolution preset accepted");settle();s=snapshot();
 check(s["tracks"][0]["reverb"]["preset"].toString()=="hall","convolution preset identity");
 check(request(R"({"operation":"reverb","track":0,"action":"engine","engine":"machine"})")["queued"],"machine engine accepted");settle();
 s=snapshot();check(s["tracks"][0]["reverb"]["engine"].toString()=="machine","snapshot engine is machine");
 check(static_cast<double>(s["tracks"][0]["reverb"]["plate"]["decay"])==2.5,"plate defaults installed");
 check(request(R"({"operation":"midiConfig","action":"enable","enabled":true})")["ok"],"machine MIDI enabled");
 check(request(R"({"operation":"midiConfig","action":"learn","target":153})")["ok"],"machine decay learn");
 midi.addEvent(juce::MidiMessage::controllerEvent(1,20,0),17);midi.addEvent(juce::MidiMessage::controllerEvent(1,20,64),18);pump();
 for(unsigned n=0;n<1000;++n){pump();s=snapshot();if(static_cast<double>(s["tracks"][0]["reverb"]["plate"]["decay"])==aion::plateMidiValue(0,64))break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 check(static_cast<double>(s["tracks"][0]["reverb"]["plate"]["decay"])==aion::plateMidiValue(0,64),"machine MIDI drives the plate decay live");
 check(request(R"({"operation":"reverb","track":0,"action":"set","parameter":"decay","value":4})")["queued"],"plate decay accepted");settle();
 s=snapshot();check(static_cast<double>(s["tracks"][0]["reverb"]["plate"]["decay"])==4,"plate decay applied");
 check(request(R"({"operation":"reverb","track":0,"action":"preset","preset":"vocal-plate"})")["queued"],"plate preset accepted");settle();
 s=snapshot();check(s["tracks"][0]["reverb"]["platePreset"].toString()=="vocal-plate","plate preset identity"); 
 check(request(R"({"operation":"reverb","track":0,"action":"preset","engine":"machine","preset":"bright-plate"})")["queued"],"Machine bright-plate accepted");settle();
 check(s["tracks"][0]["reverb"]["engine"].toString()=="machine"&&s["tracks"][0]["reverb"]["platePreset"].toString()=="bright-plate","ambiguous preset keeps its explicit Machine family");
 check(request(R"({"operation":"reverb","track":0,"action":"reset"})")["queued"],"Machine Reset accepted");settle();
 check(s["tracks"][0]["reverb"]["engine"].toString()=="machine"&&s["tracks"][0]["reverb"]["platePreset"].toString().isEmpty()&&static_cast<double>(s["tracks"][0]["reverb"]["plate"]["decay"])==2.5,"Reset retains Machine engine with default Custom bank");
 check(p->inspectAudioThread(0).track.reverb.convolutionPreset==5,"Machine Reset retains convolution Hall identity");
 check(request(R"({"operation":"reverb","track":0,"action":"preset","preset":"vocal-plate"})")["queued"],"restore vocal plate identity");settle();
 check(request(R"({"operation":"reverb","track":0,"action":"enable","enabled":true})")["queued"],"enable actual Machine graph before save");settle();
 juce::MemoryBlock saved;p->getStateInformation(saved);auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
 auto* bank=xml?xml->getChildByName("LoopReverbs"):nullptr;check(bank&&bank->getIntAttribute("version")==3,"state v3");
 auto* row=bank?bank->getChildElement(0):nullptr;check(row&&row->getStringAttribute("engine")=="machine","state stores machine engine");
 check(row->getIntAttribute("convolutionPreset")==5&&row->getIntAttribute("machinePreset")==4,"state stores both preset identities");
 auto q=std::make_unique<AionProcessor>();q->setPlayConfigDetails(2,2,8000,block);q->prepareToPlay(8000,block);
 q->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> qa(2,block);juce::MidiBuffer qm;auto qs=[&]{return q->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
 for(unsigned n=0;n<3000;++n){qa.clear();q->processBlock(qa,qm);qm.clear();s=qs();if(!static_cast<bool>(s["tracks"][0]["reverbBusy"]))break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 s=qs();check(s["tracks"][0]["reverb"]["engine"].toString()=="machine"&&s["tracks"][0]["reverb"]["platePreset"].toString()=="vocal-plate","restored machine engine and preset");
 check(!static_cast<bool>(s["tracks"][0]["reverbBusy"])&&q->inspectAudioThread(0).track.reverb.enabled,"enabled Machine joint bank completes after state load");
 check(q->inspectAudioThread(0).track.reverb==p->inspectAudioThread(0).track.reverb,"enabled Machine restore retains exact settings");
 check(request(R"({"operation":"reverb","track":0,"action":"engine","engine":"convolution"})")["queued"],"convolution switch accepted");settle();
 s=snapshot();check(s["tracks"][0]["reverb"]["engine"].toString()=="convolution","switch back to convolution");
 check(s["tracks"][0]["reverb"]["preset"].toString()=="hall"&&static_cast<double>(s["tracks"][0]["reverb"]["values"]["damp"])==5500,"convolution preset identity and values survive the machine visit");
 check(request(R"({"operation":"reverb","track":0,"action":"engine","engine":"machine"})")["queued"],"machine revisit accepted");settle();
 s=snapshot();check(s["tracks"][0]["reverb"]["platePreset"].toString()=="vocal-plate","machine preset identity survives the convolution visit");
 bank->setAttribute("version",2);
 for(auto* legacy=bank->getFirstChildElement();legacy;legacy=legacy->getNextElement()){legacy->removeAttribute("convolutionPreset");legacy->removeAttribute("machinePreset");}
 juce::MemoryBlock v2;AionProcessor::copyXmlToBinary(*xml,v2);q->setStateInformation(v2.getData(),static_cast<int>(v2.getSize()));
 for(unsigned n=0;n<3000;++n){qa.clear();q->processBlock(qa,qm);s=qs();if(!static_cast<bool>(s["tracks"][0]["reverbBusy"]))break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 auto migrated=p->inspectAudioThread(0).track.reverb;migrated.convolutionPreset=0;
 check(!static_cast<bool>(s["tracks"][0]["reverbBusy"])&&q->inspectAudioThread(0).track.reverb==migrated,"v2 Machine migration preserves active identity and inactive values without guessing a name");
 std::cout<<"PASS Machine engine: command switch, plate set/preset, v3 save/restore and preset identity across engine switches at "<<block<<"\n";
}
