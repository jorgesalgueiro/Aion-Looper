// SPDX-License-Identifier: AGPL-3.0-only
#include "core/DuskSettings.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
int main(){
 using namespace aion;
 const auto defaults=duskDefaults();
 for(unsigned p=0;p<8;++p)check(defaults[p]==duskControls[p].initial,"default equals declared initial");
 DuskSettings d;check(validDuskSettings(d)&&d.preset==0,"defaults are Custom");
 for(unsigned id=1;id<=duskPresetValues.size();++id){
  DuskSettings s;s.enabled=id%2==0;check(applyDuskPreset(s,id),"preset accepted");
  check(s.preset==id&&s.enabled==(id%2==0),"preset identity and enable preservation");
  check(s.values==duskPresetValues[id-1],"exact preset values");
  for(unsigned p=0;p<8;++p)check(s.values[p]>=duskControls[p].minimum&&s.values[p]<=duskControls[p].maximum,"preset inside declared ranges");
  check(validDuskSettings(s),"preset valid");
 }
 check(duskPresetValues[6][6]==.05&&duskPresetValues[7][6]==.02&&duskPresetValues[7][7]==.6,"fractional pan preset values survive exactly");
 for(unsigned p=0;p<8;++p){
  DuskSettings s;check(setDuskControl(s,p,duskControls[p].minimum)&&s.values[p]==duskControls[p].minimum&&s.preset==0,"minimum endpoint and Custom");
  DuskSettings t;check(setDuskControl(t,p,duskControls[p].maximum)&&t.values[p]==duskControls[p].maximum,"maximum endpoint");
  DuskSettings bad;const auto before=bad;const double bads[]{std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),duskControls[p].minimum-1,duskControls[p].maximum+1};
  for(double v:bads)check(!setDuskControl(bad,p,v)&&bad==before,"invalid edit rejected without mutation");
 }
 DuskSettings invalid;invalid.preset=9;check(!validDuskSettings(invalid),"unknown preset rejected");
 invalid.preset=1;invalid.values[0]=1234;check(!validDuskSettings(invalid),"preset metadata with mismatched values rejected");
 check(!applyDuskPreset(invalid,0)&&!applyDuskPreset(invalid,9),"invalid preset ids rejected");
 std::cout<<"PASS Dusk settings: eight exact controls, eight exact presets including fractional pan speeds, Custom/enable semantics and atomic invalid rejection\n";
}
