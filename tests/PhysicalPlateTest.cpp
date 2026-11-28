// SPDX-License-Identifier: AGPL-3.0-only
// Physical output harness: plays a plucked tone through the native plate engine
// to a real audio device. Not a product binary; used for listening checks.
#include "core/PlateReverb.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <atomic>
#include <cmath>
#include <iostream>
#include <thread>
class Callback final : public juce::AudioIODeviceCallback {
public:
 Callback(double sampleRate):sr(sampleRate){}
 bool prepare(){aion::PlateSettings s;s.enabled=true;s.decay=4.f;s.damping=14000.f;s.lowCut=70.f;s.predelay=.02f;s.mix=.45f;s.unmask=0.f;return plate.prepare(sr,s);}
 void audioDeviceIOCallbackWithContext(const float* const*,int,float* const* out,int numOut,int n,const juce::AudioIODeviceCallbackContext&) override {
  if(n<=0||n>2048)return;float l[2048],r[2048],ol[2048],or_[2048];
  for(int i=0;i<n;++i){if((sample%(static_cast<std::int64_t>(sr)*3))==0){env=1.0;phase=0;}
   double saw=0;for(int h=1;h<=10;++h)saw+=std::sin(phase*h)/h;
   const float dry=static_cast<float>(.14*env*saw);
   phase+=2*3.14159265358979323846*220.0/sr;if(phase>2*3.14159265358979323846)phase-=2*3.14159265358979323846;env*=.9992;l[i]=r[i]=dry;const double level=std::abs(double(dry));if(level>peak.load())peak.store(level);}
  (void)plate.process(std::span<const float>(l,n),std::span<const float>(r,n),std::span<float>(ol,n),std::span<float>(or_,n));
  for(int i=0;i<n;++i){if(numOut>0)out[0][i]=ol[i];if(numOut>1)out[1][i]=or_[i];}
  sample+=n;++callbacks;
 }
 void audioDeviceAboutToStart(juce::AudioIODevice*) override{}
 void audioDeviceStopped() override{}
 std::atomic<int> callbacks{0};std::atomic<double> peak{0};
private:
 aion::PlateReverb plate;double sr,phase=0,env=0;std::int64_t sample=0;
};
int main(){juce::ScopedJuceInitialiser_GUI gui;juce::AudioDeviceManager manager;
 juce::String chosen;for(auto* type:manager.getAvailableDeviceTypes()){type->scanForDevices();const auto names=type->getDeviceNames(false);for(const auto& n:names)std::cout<<"OUT: "<<n<<'\n';for(const auto& n:names)if(chosen.isEmpty()&&n.containsIgnoreCase("E2x2")&&(n.containsIgnoreCase("Playback")||n.containsIgnoreCase("Speakers")))chosen=n;}
 if(chosen.isEmpty())chosen=manager.getCurrentAudioDevice()?manager.getCurrentAudioDevice()->getName():juce::String();
 std::cout<<"CHOSEN: "<<chosen<<'\n';
 auto error=manager.initialise(0,2,nullptr,true,juce::String(),nullptr);if(error.isNotEmpty()){std::cerr<<error<<'\n';return 2;}
 auto setup=manager.getAudioDeviceSetup();setup.outputDeviceName=chosen;setup.useDefaultOutputChannels=false;for(int c=0;c<2;++c)setup.outputChannels.setBit(c);setup.sampleRate=48000;setup.bufferSize=128;
 error=manager.setAudioDeviceSetup(setup,true);if(error.isNotEmpty()){std::cerr<<error<<'\n';return 2;}
 auto* device=manager.getCurrentAudioDevice();if(!device){std::cerr<<"no device\n";return 2;}
 std::cout<<"OPEN: "<<device->getName()<<" rate="<<device->getCurrentSampleRate()<<" block="<<device->getCurrentBufferSizeSamples()<<" out="<<device->getActiveOutputChannels().countNumberOfSetBits()<<'\n';
 Callback callback(device->getCurrentSampleRate());if(!callback.prepare()){std::cerr<<"plate prepare failed\n";return 2;}
 manager.addAudioCallback(&callback);std::this_thread::sleep_for(std::chrono::seconds(20));manager.removeAudioCallback(&callback);
 std::cout<<"CALLBACKS: "<<callback.callbacks.load()<<" PEAK: "<<callback.peak.load()<<'\n';
 std::cout<<(callback.callbacks.load()>100?"PASS physical plate output ran":"FAIL physical plate output did not run")<<'\n';
 return callback.callbacks.load()>100?0:1;
}
