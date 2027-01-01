// SPDX-License-Identifier: AGPL-3.0-only
#include "core/FullPresetCatalog.h"
#include "core/MusicalPresetCatalog.h"
#include <cstdlib>
#include <iostream>
#include <iomanip>
#include <limits>
template<class Values>static void jsonValues(const Values& values){std::cout<<'[';bool first=true;for(auto v:values){if(!first)std::cout<<',';first=false;std::cout<<v;}std::cout<<']';}
static void dumpCompiled(const aion::FullPresetCompileInput& in){
 using namespace aion;std::cout<<std::setprecision(17)<<'[';
 for(unsigned i=0;i<legacyFullPresetCount();++i){if(i)std::cout<<',';const auto& record=fullPresetAt(i);auto r=compileLegacyFullPreset(record,in);const auto& s=r.settings;
  std::cout<<"{\"name\":"<<std::quoted(std::string(record.name))<<",\"status\":"<<unsigned(r.status)<<",\"reason\":"<<std::quoted(std::string(r.reason))<<",\"blocking\":"<<std::quoted(r.blockingField?std::string(r.blockingField->name):"")<<",\"fields\":[";
  for(unsigned f=0;f<record.fieldCount;++f){if(f)std::cout<<',';const auto& field=record.fields[f];const auto m=classifyFullPresetField(field);std::cout<<'['<<unsigned(field.effect)<<','<<std::quoted(std::string(field.name))<<','<<field.number<<','<<std::quoted(std::string(field.text))<<','<<unsigned(m.status)<<','<<m.index<<']';}
  std::cout<<"],\"enabled\":["<<s.eq.enabled<<','<<s.compressor.enabled<<','<<(s.reverb.enabled&&s.reverb.engine==ReverbEngine::convolution)<<','<<s.dusk.enabled<<','<<s.delay.enabled<<','<<s.drives[0].enabled<<','<<s.drives[2].enabled<<','<<s.drives[1].enabled<<','<<(s.reverb.enabled&&s.reverb.engine==ReverbEngine::machine)<<','<<s.arp.enabled<<','<<s.zigZ.enabled<<','<<s.griz.enabled<<",0],\"values\":[";
  jsonValues(s.eq.values);std::cout<<',';jsonValues(s.compressor.values);std::cout<<',';jsonValues(s.reverb.values);std::cout<<',';jsonValues(s.dusk.values);std::cout<<',';jsonValues(s.delay.values);std::cout<<',';jsonValues(s.drives[0].values);std::cout<<',';jsonValues(s.drives[2].values);std::cout<<',';jsonValues(s.drives[1].values);std::cout<<',';jsonValues(s.reverb.plate);std::cout<<',';jsonValues(r.arp.values);std::cout<<',';jsonValues(s.zigZ.values);std::cout<<',';jsonValues(s.griz.values);
  std::cout<<"],\"arpRender\":";jsonValues(s.arp.values);
  std::cout<<",\"arpSeed\":"<<s.arp.seed<<",\"arpVoicing\":"<<unsigned(s.arp.voicing)<<",\"arpStoredVoicing\":"<<unsigned(r.arp.voicing)<<",\"arpStoredEnabled\":"<<r.arp.enabled<<",\"room\":"<<std::quoted(std::string(reverbRooms[unsigned(s.reverb.room)].name))<<",\"chain\":"<<std::quoted(std::string(s.chain.text()))<<",\"ids\":["<<unsigned(s.eq.preset)<<','<<unsigned(s.compressor.preset)<<','<<unsigned(s.delay.preset)<<','<<unsigned(s.dusk.preset)<<','<<unsigned(s.zigZ.preset)<<','<<unsigned(s.griz.preset)<<','<<unsigned(r.arp.preset)<<','<<unsigned(s.reverb.preset)<<','<<unsigned(s.reverb.convolutionPreset)<<','<<unsigned(s.reverb.machinePreset)<<','<<unsigned(s.drives[0].preset)<<','<<unsigned(s.drives[1].preset)<<','<<unsigned(s.drives[2].preset)<<"]}";
 }std::cout<<"]\n";
}
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
int main(int argc,char** argv){
 using namespace aion;
 if(argc==5&&std::string_view(argv[1])=="compiled"){FullPresetCompileInput in;in.bpm=std::strtod(argv[2],nullptr);in.seed=static_cast<std::uint32_t>(std::strtoul(argv[3],nullptr,10));in.voicing=static_cast<ArpVoicing>(std::strtoul(argv[4],nullptr,10));dumpCompiled(in);return 0;}
 if(argc==2&&std::string_view(argv[1])=="audit-inactive"){auto r=compileFullPreset("Init / Clean",{});check(r.status==FullPresetStatus::ready&&r.settings.reverb.plate[0]==4&&r.settings.reverb.plate[2]==100,"inactive Machine source controls must be retained");return 0;}
 if(argc==2&&std::string_view(argv[1])=="audit-griz"){check(compileFullPreset("Lo-Fi Tape",{}).status==FullPresetStatus::ready,"unused reference Griz fields must not disable Lo-Fi Tape");return 0;}
 if(argc==2&&std::string_view(argv[1])=="audit-failure"){auto r=compileFullPreset("Ambient Wash",{});check(r.status==FullPresetStatus::needsDecision&&!r.settings.eq.enabled&&r.settings.chain==SignalChain{},"failed compilation must not expose a partially modified candidate");return 0;}
 if(argc==2&&std::string_view(argv[1])=="audit-arp"){FullPresetCompileInput in;in.bpm=73.25;in.seed=891;auto r=compileFullPreset("Init / Clean",in);check(r.status==FullPresetStatus::ready&&r.settings.arp.seed==in.seed&&r.settings.arp.values[6]==73.25f,"inactive Arp must compile with explicit BPM/seed");return 0;}
 if(argc==2&&std::string_view(argv[1])=="dump"){for(unsigned i=0;i<legacyFullPresetCount();++i){const auto& r=fullPresetAt(i);std::cout<<r.name<<'\t'<<r.chain<<'\t'<<r.activeMask<<'\t'<<r.rawJson<<'\n';}return 0;}
 check(legacyFullPresetCount()==21&&fullPresetCount()==31,"21 legacy + 10 nonduplicate curated entries");
 const char* names[]={"Init / Clean","Voice (Lead)","Drums (Punch)","Bass (Solid)","Guitar (Acoustic)","Guitar (Rock)","Guitar (Psychedelic)","Guitar (Noise)","Style: Dub","Style: Noise Rock","Lo-Fi Tape","Ambient Wash","Ambient Pad","Electronic Pulse","Cinematic Score","Drone (Deep Space)","Exp (Glitch Texture)","Style: Experimental","Style: Rock","Master (Glue)","Voice (Radio)"};
 for(unsigned i=0;i<21;++i){const auto& r=fullPresetAt(i);check(r.name==names[i],"name/order");check(validSignalChain(normalizedSignalChain(r.chain)),"canonical chain");check(!r.rawJson.empty()&&r.rawJson.find("params")!=std::string_view::npos,"raw record retained");check((r.activeMask&fullPresetEffectBit(12))==0,"no Harmony");check(!((r.activeMask&fullPresetEffectBit(2))&&(r.activeMask&fullPresetEffectBit(8))),"not both reverbs");}
 FullPresetCompileInput in;
 auto init=compileFullPreset("Init / Clean",in);check(init.status==FullPresetStatus::ready&&init.settings.chain==normalizedSignalChain("QCATFODBVKZG")&&!init.settings.eq.enabled&&!init.settings.reverb.enabled,"Init compiles ready/disabled");
 // Explicit legacy-name collision: loop FULL PRESET "Lo-Fi Tape" resolves the
 // curated no-V recipe consistently with the curated chain/input/sampler/drone
 // catalog. The legacy reference record and explicit legacy compiler remain for
 // saved legacy data/reference parity.
 {
  const auto* curated=musicalPresetSettings("Lo-Fi Tape");
  check(curated!=nullptr,"curated Lo-Fi Tape recipe present");
  const auto lofi=compileFullPreset("Lo-Fi Tape",in);
  check(lofi.status==FullPresetStatus::ready
   &&lofi.settings.chain.text()=="ZGCQDATFOBK"
   &&!lofi.settings.chain.contains('V')
   &&lofi.settings.chain==musicalPresetOrder("Lo-Fi Tape",MusicalPresetTarget::loop),
   "Lo-Fi Tape loop FULL PRESET uses curated no-V chain");
  check(lofi.settings.eq==curated->equalizer&&lofi.settings.compressor==curated->compressor
   &&lofi.settings.drives==curated->drives&&lofi.settings.delay==curated->delay
   &&lofi.settings.reverb==curated->reverb&&lofi.settings.dusk==curated->dusk
   &&lofi.settings.zigZ==curated->zigZ&&lofi.settings.griz==curated->griz
   &&lofi.settings.arp.enabled==curated->arp.enabled&&lofi.arp==curated->arp,
   "Lo-Fi Tape loop FULL PRESET restores curated enables and values");
  const auto* legacy=findFullPreset("Lo-Fi Tape");
  check(legacy!=nullptr&&legacy->chain=="ZGCQDATFOVBK","legacy Lo-Fi Tape reference record retained");
  const auto legacyCompiled=compileLegacyFullPreset(*legacy,in);
  check(legacyCompiled.status==FullPresetStatus::ready
   &&legacyCompiled.settings.chain.text()=="ZGCQDATFOVBK"
   &&legacyCompiled.settings.chain.contains('V')
   &&legacyCompiled.settings.compressor.values[0]==-18.0f,
   "explicit legacy Lo-Fi Tape compiler preserves saved/reference recipe");
 }
 unsigned ready=0,decisions=0;const char* expectedDecisions[]={"Guitar (Noise)","Ambient Wash","Drone (Deep Space)"};for(unsigned i=0;i<21;++i){const auto r=compileFullPreset(names[i],in);bool decision=false;for(const char* n:expectedDecisions)if(std::string_view(n)==names[i])decision=true;check(r.status==(decision?FullPresetStatus::needsDecision:FullPresetStatus::ready),"factory mapping classification");if(decision){++decisions;check(r.source==findFullPreset(names[i])&&r.blockingField&&r.blockingField->effect==8,"precise Machine decision identity");check(r.settings.eq==EqSettings{}&&r.settings.reverb==ReverbSettings{}&&r.settings.chain==SignalChain{}&&r.arp==ArpSettings{},"failure exposes no candidate prefix");}else ++ready;}check(ready==18&&decisions==3,"18 ready including Init; 3 explicit Machine decisions");
 auto voice=compileFullPreset("Voice (Lead)",in);check(voice.status==FullPresetStatus::ready&&voice.settings.eq.values[0]==90&&voice.settings.eq.values[3]==1200&&voice.settings.eq.values[4]==-3&&voice.settings.compressor.values[0]==-18&&voice.settings.compressor.values[1]==3.5&&voice.settings.reverb.room==ReverbRoom::medium&&voice.settings.reverb.values[1]==.22,"Voice mapped field values");
 auto pulse=compileFullPreset("Electronic Pulse",in);check(pulse.status==FullPresetStatus::ready&&pulse.settings.arp.enabled,"Arp Delay compiled");
 auto pad=compileFullPreset("Ambient Pad",in);check(pad.status==FullPresetStatus::ready&&pad.settings.dusk.enabled&&pad.settings.reverb.room==ReverbRoom::cathedral,"Dusk/reverb room compiled");
 check(compileFullPreset("Missing",in).status==FullPresetStatus::invalid,"unknown rejected");
 auto bad=in;bad.bpm=0;check(compileFullPreset("Init / Clean",bad).status==FullPresetStatus::invalid,"invalid BPM rejected");
 bad=in;bad.seed=0;check(compileFullPreset("Init / Clean",bad).status==FullPresetStatus::invalid,"invalid seed rejected");
 for(double bpm:{29.99,300.01,std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity()}){bad=in;bad.bpm=bpm;auto r=compileFullPreset("Electronic Pulse",bad);check(r.status==FullPresetStatus::invalid&&r.arp==ArpSettings{}&&!r.settings.arp.enabled,"invalid BPM atomic rejection");}
 bad=in;bad.voicing=static_cast<ArpVoicing>(255);check(compileFullPreset("Init / Clean",bad).status==FullPresetStatus::invalid,"invalid voicing rejected");
 for(auto voicing:{ArpVoicing::original,ArpVoicing::loose}){FullPresetCompileInput input;input.bpm=73.25;input.seed=891;input.voicing=voicing;auto r=compileFullPreset("Init / Clean",input);check(r.settings.reverb.plate[0]==4&&r.settings.reverb.plate[2]==100,"inactive Machine mapped controls");check(r.arp.voicing==voicing&&r.settings.arp.voicing==voicing&&r.settings.arp.seed==891&&r.settings.arp.values[6]==73.25f,"inactive Arp intent and explicit inputs");}
 check(!findFullPreset("init / clean")&&!findFullPreset("Init / Clean ")&&fullPresetAt(31).name.empty()&&fullPresetAt(std::numeric_limits<std::size_t>::max()).fields==nullptr,"exact lookup and bounded catalog access");
 check(shouldReplaceLoopName("")&&shouldReplaceLoopName("Loop 1")&&shouldReplaceLoopName("Loop "),"reference name replacement prefixes");
 check(!shouldReplaceLoopName("loop 1")&&!shouldReplaceLoopName("My Loop")&&!shouldReplaceLoopName("Looping"),"custom/lowercase names preserved");
 auto a=compileFullPreset("Ambient Pad",in),b=compileFullPreset("Ambient Pad",in);check(a.status==b.status&&a.settings.chain==b.settings.chain&&a.settings.reverb.engine==b.settings.reverb.engine,"deterministic compile");
 // D2b14: bounded last-input availability cache used by the message-thread
 // listing path. Admission still calls compileFullPreset directly and is
 // covered by the exact compile/name/status checks above and the processor suite.
 check(FullPresetAvailabilityCache::capacity>=fullPresetCount(),"availability cache capacity covers current catalog");
 FullPresetAvailabilityCache cache;FullPresetCompileInput cacheInput;
 check(cache.refresh(cacheInput)&&cache.valid()&&cache.size()==31&&cache.refreshCount()==1&&cache.compileCount()==31,"availability cache builds all 31 entries");
 const auto* first=cache.data();unsigned available=0;for(std::size_t i=0;i<cache.size();++i)if(cache.data()[i].status==FullPresetStatus::ready)++available;
 check(available==28,"availability cache retains 28 ready records");
 const auto findEntry=[&](std::string_view name)->const FullPresetAvailabilityEntry*{for(std::size_t i=0;i<cache.size();++i)if(cache.data()[i].record&&cache.data()[i].record->name==name)return &cache.data()[i];return nullptr;};
 const auto* initEntry=findEntry("Init / Clean");const auto* noiseEntry=findEntry("Guitar (Noise)");
 check(initEntry&&initEntry->status==FullPresetStatus::ready&&!initEntry->reason.empty(),"ready availability record");
 check(noiseEntry&&noiseEntry->status==FullPresetStatus::needsDecision&&noiseEntry->reason.find("Machine")!=std::string_view::npos,"unavailable availability retains reason");
 check(cache.refresh(cacheInput)&&cache.data()==first&&cache.refreshCount()==1&&cache.compileCount()==31,"unchanged input reuses prepared availability");
 cacheInput.bpm=73.25;
 check(cache.refresh(cacheInput)&&cache.data()==first&&cache.refreshCount()==2&&cache.compileCount()==62,"BPM dependency rebuilds availability");
 cacheInput.bpm=0;
 check(cache.refresh(cacheInput)&&cache.refreshCount()==3&&cache.compileCount()==93,"invalid BPM rebuilds availability");
 for(std::size_t i=0;i<cache.size();++i)check(cache.data()[i].status==FullPresetStatus::invalid&&cache.data()[i].reason=="invalid BPM/seed/voicing","invalid BPM reason");
 cacheInput.bpm=120;cacheInput.seed=0;
 check(cache.refresh(cacheInput)&&cache.refreshCount()==4&&cache.compileCount()==124,"seed dependency rebuilds availability");
 for(std::size_t i=0;i<cache.size();++i)check(cache.data()[i].status==FullPresetStatus::invalid&&cache.data()[i].reason=="invalid BPM/seed/voicing","invalid seed reason");
 cacheInput.seed=1;cacheInput.voicing=static_cast<ArpVoicing>(255);
 check(cache.refresh(cacheInput)&&cache.refreshCount()==5&&cache.compileCount()==155,"voicing dependency rebuilds availability");
 for(std::size_t i=0;i<cache.size();++i)check(cache.data()[i].status==FullPresetStatus::invalid&&cache.data()[i].reason=="invalid BPM/seed/voicing","invalid voicing reason");
 cache.invalidate();check(!cache.valid(),"explicit invalidation clears availability");
 cacheInput=FullPresetCompileInput{};
 check(cache.refresh(cacheInput)&&cache.valid()&&cache.size()==31&&cache.refreshCount()==6&&cache.compileCount()==186,"invalidated availability rebuilds");
 std::cout<<"PASS full preset catalog: 21 exact legacy names/order/raw records plus 10 curated entries, canonical chains, no H/dual reverb, pure compile statuses, name boundaries and bounded availability-cache dependency invalidation\n";
}
