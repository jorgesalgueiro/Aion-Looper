// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/LocalCommandServer.h"
#include "plugin/Processor.h"
#include <cstdlib>
#include <iostream>
#include <juce_gui_extra/juce_gui_extra.h>
#include <thread>
static thread_local bool watch=false;static unsigned heap=0;
void* operator new(std::size_t n){if(watch)++heap;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}void operator delete(void* p)noexcept{if(watch&&p)++heap;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool b,const char* why){if(!b){std::cerr<<why<<'\n';std::exit(1);}}
#include "GrizMidiPcm.h"
#include "GrizMidiGate.h"
int main(int argc,char** argv){
 juce::ScopedJuceInitialiser_GUI gui;const int block=argc>=2?juce::String(argv[1]).getIntValue():64;check(block==64||block==128,"block");
 if(argc==3){grizMidiGate(block);return 0;}
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};pump();auto s=snap();
 auto req=[&](juce::var r){r.getDynamicObject()->setProperty("generation",s["generation"]);r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));return p->request({r});};
 auto command=[&](const char* json){return req(juce::JSON::parse(json));};
 auto settle=[&]{for(unsigned n=0;n<4000;++n){pump();s=snap();if(!static_cast<bool>(s["tracks"][0]["grizPending"])){check(s["tracks"][0]["grizReady"],"G ready receipt");return;}std::this_thread::sleep_for(std::chrono::milliseconds(1));}check(false,"G deadline");};
 check(command(R"({"operation":"griz","track":0,"action":"enable","enabled":true})")["queued"],"enable");settle();
 for(unsigned i=0;i<6;++i){auto r=juce::JSON::parse(R"({"operation":"griz","track":0,"action":"preset"})");r.getDynamicObject()->setProperty("preset",juce::String(aion::grizPresetNames[i].data()));check(req(r)["queued"],"preset");settle();check(p->inspectAudioThread(0).track.griz.values==aion::grizPresetValues[i],"exact preset values");}
 check(p->inspectAudioThread(0).track.griz.values[7]==5,"stored vinyl slew 5 reaches audio");
 check(command(R"({"operation":"griz","track":0,"action":"set","parameter":"rate","value":7.123456789012345})")["queued"],"precision");settle();check(p->inspectAudioThread(0).track.griz.values[0]==7.123456789012345,"exact double");
 const auto before=p->inspectAudioThread(0).track.griz;
 check(!static_cast<bool>(command(R"({"operation":"griz","track":0,"action":"set","parameter":"slewLimit","value":2})")["ok"]),"panel slew rejects >1");pump();check(p->inspectAudioThread(0).track.griz==before,"rejection atomicity");
 juce::MemoryBlock saved;p->getStateInformation(saved);auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
 check(xml&&xml->getChildByName("LoopGriz")&&xml->getChildByName("LoopGriz")->getIntAttribute("version")==1,"LoopGriz v1");
 check(xml->getChildByName("MidiSettings")->getIntAttribute("version")==13,"MIDI v13");
 check(command(R"({"operation":"griz","track":0,"action":"reset"})")["queued"],"reset");settle();check(p->inspectAudioThread(0).track.griz.values==aion::grizDefaults()&&p->inspectAudioThread(0).track.griz.enabled,"reset preserves enabled");
 p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));settle();check(p->inspectAudioThread(0).track.griz==before,"joint state restore");
 p->prepareToPlay(96000,block);pump();settle();check(p->inspectAudioThread(0).track.griz==before,"changed-rate prepare retains G");
 p->prepareToPlay(96000,block);pump();settle();check(p->inspectAudioThread(0).track.griz==before,"same-rate prepare retains pending G");
 p->prepareToPlay(8000,block);pump();settle();
 auto bad=std::make_unique<juce::XmlElement>(*xml);bad->getChildByName("LoopGriz")->getChildElement(0)->setAttribute("rate","nan");juce::MemoryBlock corrupt;AionProcessor::copyXmlToBinary(*bad,corrupt);p->setStateInformation(corrupt.getData(),static_cast<int>(corrupt.getSize()));pump();s=snap();check(p->inspectAudioThread(0).track.griz==before&&!static_cast<bool>(s["tracks"][0]["grizPending"]),"malformed restore unchanged");
 auto legacy=std::make_unique<juce::XmlElement>(*xml);legacy->removeChildElement(legacy->getChildByName("LoopGriz"),true);auto* mappings=legacy->getChildByName("MidiSettings");mappings->setAttribute("version",12);for(unsigned i=aion::MidiSettings::grizBase;i<aion::MidiSettings::bindingCount;++i)mappings->removeAttribute("binding"+juce::String(i));juce::MemoryBlock old;AionProcessor::copyXmlToBinary(*legacy,old);p->setStateInformation(old.getData(),static_cast<int>(old.getSize()));settle();check(p->inspectAudioThread(0).track.griz==aion::GrizSettings{},"v12 defaults G disabled");
 check(command(R"({"operation":"midiConfig","action":"enable","enabled":true})")["ok"],"MIDI enable");
 for(unsigned i=0;i<9;++i){auto learn=juce::JSON::parse(R"({"operation":"midiConfig","action":"learn"})");learn.getDynamicObject()->setProperty("target",static_cast<int>(170+i));check(req(learn)["ok"],"G learn");midi.addEvent(juce::MidiMessage::controllerEvent(2,60+static_cast<int>(i),0),0);midi.addEvent(juce::MidiMessage::controllerEvent(2,60+static_cast<int>(i),100),17);pump();s=snap();check(p->inspectAudioThread(0).track.griz.values[i]==aion::grizMidiValue(i,100),"same-block G learn apply");}
 p->getStateInformation(saved);xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));for(unsigned i=0;i<9;++i)check(xml->getChildByName("MidiSettings")->getIntAttribute("binding"+juce::String(170+i))!=0,"G learn persisted");
 midi.addEvent(juce::MidiMessage::controllerEvent(2,60,0),0);midi.addEvent(juce::MidiMessage::controllerEvent(2,60,127),17);pump();check(p->inspectAudioThread(0).track.griz.values[0]==aion::grizMidiValue(0,127),"preassigned learned rate applies through MidiBuffer");
 check(command(R"({"operation":"loop","track":0,"action":"clear"})")["queued"],"clear");settle();check(p->inspectAudioThread(0).track.griz==aion::GrizSettings{},"clear resets G");
 const auto root=juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory().getChildFile("griz-cli-"+juce::Uuid().toString());
 {aion::LocalCommandServer server([&](const juce::var& v){return p->request({v});},root);check(server.ready(),"G CLI server");juce::ChildProcess child;check(child.start(juce::StringArray{AION_CLI_PYTHON,AION_GRIZ_CLI_TEST,root.getFullPathName(),server.id()}),"CLI start");
  const auto deadline=juce::Time::getMillisecondCounterHiRes()+40000;struct Pump final:juce::Timer{std::function<void()> tick;void timerCallback()override{tick();}} timer;timer.tick=[&]{pump();if(!child.isRunning()||juce::Time::getMillisecondCounterHiRes()>deadline)juce::MessageManager::getInstance()->stopDispatchLoop();};timer.startTimer(3);juce::MessageManager::getInstance()->runDispatchLoop();timer.stopTimer();const bool timedOut=child.isRunning();if(timedOut)child.kill();std::cout<<child.readAllProcessOutput();check(!timedOut&&child.getExitCode()==0,"external CLI acceptance");}
 check(root.deleteRecursively(),"remove CLI fixture");
 grizMidiPcm(block);
 grizMidiGate(block);
 std::cout<<"PASS Griz production commands/presets/state v1/MIDI v13/MidiBuffer learn/prepare retention/CLI at "<<block<<'\n';
}
