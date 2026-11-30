// SPDX-License-Identifier: AGPL-3.0-only
#include "core/FullPresetCatalog.h"
#include <cstdlib>
#include <iostream>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
int main(int argc,char** argv){
 using namespace aion;
 if(argc==2&&std::string_view(argv[1])=="dump"){for(unsigned i=0;i<fullPresetCount();++i){const auto& r=fullPresetAt(i);std::cout<<r.name<<'\t'<<r.chain<<'\t'<<r.activeMask<<'\t'<<r.rawJson<<'\n';}return 0;}
 check(fullPresetCount()==21,"21 entries");
 const char* names[]={"Init / Clean","Voice (Lead)","Drums (Punch)","Bass (Solid)","Guitar (Acoustic)","Guitar (Rock)","Guitar (Psychedelic)","Guitar (Noise)","Style: Dub","Style: Noise Rock","Lo-Fi Tape","Ambient Wash","Ambient Pad","Electronic Pulse","Cinematic Score","Drone (Deep Space)","Exp (Glitch Texture)","Style: Experimental","Style: Rock","Master (Glue)","Voice (Radio)"};
 for(unsigned i=0;i<21;++i){const auto& r=fullPresetAt(i);check(r.name==names[i],"name/order");check(validSignalChain(normalizedSignalChain(r.chain)),"canonical chain");check(!r.rawJson.empty()&&r.rawJson.find("params")!=std::string_view::npos,"raw record retained");check((r.activeMask&fullPresetEffectBit(12))==0,"no Harmony");check(!((r.activeMask&fullPresetEffectBit(2))&&(r.activeMask&fullPresetEffectBit(8))),"not both reverbs");}
 FullPresetCompileInput in;
 auto init=compileFullPreset("Init / Clean",in);check(init.status==FullPresetStatus::ready&&init.settings.chain==normalizedSignalChain("QCATFODBVKZG")&&!init.settings.eq.enabled&&!init.settings.reverb.enabled,"Init compiles ready/disabled");
 unsigned ready=0,decisions=0;const char* expectedDecisions[]={"Guitar (Noise)","Lo-Fi Tape","Ambient Wash","Drone (Deep Space)"};for(unsigned i=1;i<21;++i){const auto r=compileFullPreset(names[i],in);bool decision=false;for(const char* n:expectedDecisions)if(std::string_view(n)==names[i])decision=true;check(r.status==(decision?FullPresetStatus::needsDecision:FullPresetStatus::ready),"factory mapping classification");if(decision)++decisions;else ++ready;}check(ready==16&&decisions==4,"16 lossless entries + 4 explicit mapping decisions");
 auto voice=compileFullPreset("Voice (Lead)",in);check(voice.status==FullPresetStatus::ready&&voice.settings.eq.values[0]==90&&voice.settings.eq.values[3]==1200&&voice.settings.eq.values[4]==-3&&voice.settings.compressor.values[0]==-18&&voice.settings.compressor.values[1]==3.5&&voice.settings.reverb.room==ReverbRoom::medium&&voice.settings.reverb.values[1]==.22,"Voice mapped field values");
 auto pulse=compileFullPreset("Electronic Pulse",in);check(pulse.status==FullPresetStatus::ready&&pulse.settings.arp.enabled,"Arp Delay compiled");
 auto pad=compileFullPreset("Ambient Pad",in);check(pad.status==FullPresetStatus::ready&&pad.settings.dusk.enabled&&pad.settings.reverb.room==ReverbRoom::cathedral,"Dusk/reverb room compiled");
 check(compileFullPreset("Missing",in).status==FullPresetStatus::invalid,"unknown rejected");
 auto bad=in;bad.bpm=0;check(compileFullPreset("Init / Clean",bad).status==FullPresetStatus::invalid,"invalid BPM rejected");
 bad=in;bad.seed=0;check(compileFullPreset("Init / Clean",bad).status==FullPresetStatus::invalid,"invalid seed rejected");
 check(shouldReplaceLoopName("")&&shouldReplaceLoopName("Loop 1")&&shouldReplaceLoopName("Loop "),"reference name replacement prefixes");
 check(!shouldReplaceLoopName("loop 1")&&!shouldReplaceLoopName("My Loop")&&!shouldReplaceLoopName("Looping"),"custom/lowercase names preserved");
 auto a=compileFullPreset("Ambient Pad",in),b=compileFullPreset("Ambient Pad",in);check(a.status==b.status&&a.settings.chain==b.settings.chain&&a.settings.reverb.engine==b.settings.reverb.engine,"deterministic compile");
 std::cout<<"PASS full preset catalog: 21 exact names/order/raw records, canonical chains, no H/dual reverb, pure compile statuses and name boundaries\n";
}
