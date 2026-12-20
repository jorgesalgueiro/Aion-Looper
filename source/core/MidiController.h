#pragma once
#include "core/LoopBank.h"
#include <limits>
namespace aion {
// Packed binding: kind (1 note, 2 CC, 3 program), number, optional channel.
constexpr std::uint16_t midiBinding(unsigned kind,unsigned number,unsigned channel=0) noexcept {return static_cast<std::uint16_t>(kind|(number<<2)|(channel<<9));}
struct MidiSettings {
    static constexpr unsigned eqBase=93,compressorBase=eqBase+24,arpBase=compressorBase+7,driveBase=arpBase+9,delayBase=driveBase+14,reverbBase=delayBase+6,duskBase=reverbBase+6,zigZBase=duskBase+8,grizBase=zigZBase+3,
        // Native INPUT mixer strip: trim/fader/pan are continuous CC controls;
        // mute/solo are discrete latched buttons, like the per-loop MUTE bank.
        inputTrimBase=grizBase+9,inputFaderBase=inputTrimBase+1,inputPanBase=inputFaderBase+1,inputMuteBase=inputPanBase+1,inputSoloBase=inputMuteBase+1,bindingCount=inputSoloBase+1,
        volumeBase=33,panBase=53,muteBase=73;
    static constexpr bool inputControl(int target) noexcept {return target>=static_cast<int>(inputTrimBase)&&target<static_cast<int>(bindingCount);}
    static constexpr bool continuous(int target) noexcept {return (target>=static_cast<int>(volumeBase)&&target<static_cast<int>(muteBase))||(target>=static_cast<int>(eqBase)&&target<static_cast<int>(inputTrimBase))||(target>=static_cast<int>(inputTrimBase)&&target<=static_cast<int>(inputPanBase));}
    static constexpr bool globalMode(int target) noexcept {return target>=30&&target<static_cast<int>(volumeBase);}
    bool enabled=false;
    std::array<std::uint16_t,MidiSettings::bindingCount> bindings=[] {std::array<std::uint16_t,MidiSettings::bindingCount> b{};for(unsigned i=0;i<10;++i)b[i]=midiBinding(1,36+i);b[30]=midiBinding(1,46);b[31]=midiBinding(1,47);b[32]=midiBinding(1,48);return b;}();
    std::uint32_t revision=0,learnToken=0,learnGeneration=0;
    int learnTarget=-1,modeOverride=-1;
    // Transient message-to-audio intent: toggles the one shared sustain state,
    // exactly like a Global SUS NoteOn. Never persisted.
    bool susToggle=false;
    unsigned eqTrack=0; // Original effect bindings follow the selected loop tab.
    unsigned learnChannel=0; // Transient Learn filter: 0 = any, 1..16 = exact channel.
};
struct MidiEvent {std::uint32_t offset=0;std::uint8_t status=0,data1=0,data2=0,size=0;};
// Audio-to-message intent for the native INPUT strip. control is the offset
// from inputTrimBase (0 trim, 1 fader, 2 pan, 3 mute, 4 solo). Continuous
// controls carry the raw 0..127 CC value; mute/solo carry -1 as a latched
// toggle so the message owner resolves it against its authoritative state.
struct MidiInputIntent {unsigned control=0;int value=0;std::uint32_t generation=0;};
struct MidiLearnResult {int target=-1;std::uint16_t binding=0;std::uint32_t token=0,generation=0,cancellation=0;};
struct MidiObservation {std::uint64_t frame=0;MidiEvent event{};};
struct MidiView {
    std::array<std::uint16_t,MidiSettings::bindingCount> bindings{};
    std::uint32_t revision=0,modeRevision=0,messages=0,overflows=0,actions=0,rejected=0;
    std::array<MidiObservation,8> recent{};
    std::uint32_t observed=0;
    int learnTarget=-1,mode=0;
    bool enabled=false,sustain=false;
    unsigned eqTrack=0;
    // Diagnostic only: active held press owners after the latest callback.
    std::uint32_t held=0;
};
class MidiController {
public:
    struct Dispatch {LoopBank& bank;std::uint64_t frame;double rate;std::uint32_t generation;void* context;bool(*apply)(void*,LoopAction,std::uint32_t,double);bool(*arp)(void*,unsigned,unsigned,unsigned)=nullptr;bool(*delay)(void*,unsigned,unsigned,unsigned)=nullptr;bool(*reverb)(void*,unsigned,unsigned,unsigned)=nullptr;bool(*dusk)(void*,unsigned,unsigned,unsigned)=nullptr;bool(*zigZ)(void*,unsigned,unsigned,unsigned)=nullptr;bool(*griz)(void*,unsigned,unsigned,unsigned)=nullptr;bool(*input)(void*,unsigned,int)=nullptr;};
    static bool valid(const MidiSettings&) noexcept;
    static int targetFor(const MidiSettings&,const MidiEvent&) noexcept;
    bool configure(const MidiSettings& value) noexcept {return valid(value)&&configs.push(value);}
    // Sole message producer capacity check; audio only frees room.
    bool canConfigure() const noexcept {return configs.canPush();}
    // D2b31-2: the one project-audio boundary adopts a prevalidated intent.
    // Drains older queued configurations and retires every held/learn owner at
    // that same sample, then returns the exact revision the message owner uses.
    std::uint32_t adoptProjectOpen(const MidiSettings& value,std::uint32_t& learnToken) noexcept;
    bool popLearn(MidiLearnResult& value) noexcept {return learned.pop(value);}
    bool learnCurrent(const MidiLearnResult& value) const noexcept {return value.cancellation==learnCancellation.load(std::memory_order_acquire);}
    void begin(Dispatch&) noexcept;
    void event(const MidiEvent&,Dispatch&) noexcept;
    void tick(Dispatch&, bool nonRealtime = false) noexcept;
    void cancel(Dispatch&,int track=-1) noexcept;
    void cancelLearn() noexcept {learnCancellation.fetch_add(1,std::memory_order_release);settings.learnTarget=-1;learnCaptured=false;provisionalTarget=-1;provisionalBinding=0;}
    void prepare(Dispatch&) noexcept;
    void overflow(Dispatch&) noexcept;
    MidiView view() const noexcept;
private:
    enum class TaskKind {main,cut,erase};
    struct Task {TaskKind kind=TaskKind::main;unsigned track=0;int mode=0;std::uint64_t clearEpoch=0,epoch=0;};
    struct Press {
        bool active=false,suppressed=false,cut=false,erase=false,canDelete=false,buttonOnly=false;
        unsigned key=0,track=0;
        // Exact mapping slot owned by a latched button (loop MUTE or INPUT
        // mute/solo), so rebinding retires only that owner.
        unsigned bindingTarget=0;
        std::uint64_t start=0,clearEpoch=0;
        LoopState initial=LoopState::empty;
        int sustainAction=0;float oldMute=0;
    };
    SpscQueue<MidiSettings,32> configs;
    SpscQueue<MidiLearnResult,8> learned;
    std::atomic<std::uint32_t> learnCancellation{0}; // Audio publishes; message owner validates captured results.
    MidiSettings settings;
    std::array<std::int16_t,16*128> ccTargets=[] {std::array<std::int16_t,16*128> table{};table.fill(-1);return table;}();
    std::array<MidiObservation,8> recent{};
    std::uint32_t observed=0;
    std::array<Press,64> presses{};
    struct ProgramPulse {std::uint64_t frame=0;unsigned key=0;bool valid=false;};
    std::array<ProgramPulse,MidiSettings::bindingCount> programPulses{};
    std::array<Task,128> tasks{};
    unsigned read=0,write=0;
    std::uint64_t epoch=0,nextDeadline=std::numeric_limits<std::uint64_t>::max();
    std::uint32_t modeRevision=0,messages=0,overflows=0,actions=0,rejections=0;
    int mode=0;bool sustain=false,learnCaptured=false;
    int provisionalTarget=-1;std::uint16_t provisionalBinding=0;
    void push(Task,Dispatch&) noexcept;
    void rebuildCcTargets() noexcept;
    void main(unsigned,int,Dispatch&) noexcept;
    void release(Press&,Dispatch&) noexcept;
    bool apply(LoopAction,unsigned,double,Dispatch&) noexcept;
    void continuous(int,std::uint8_t,Dispatch&) noexcept;
};
}
