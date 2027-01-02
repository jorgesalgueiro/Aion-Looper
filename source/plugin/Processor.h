#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/Engine.h"
#include "core/PluginLibrary.h"
#include "core/FullPresetCatalog.h"
#include "core/ArpSettingsOwner.h"
#include "core/DelaySettingsOwner.h"
#include "core/ReverbSettingsOwner.h"
#include "core/AfxRegistryOwner.h"
#include "core/CallbackAudibleTime.h"
#include "core/TapTempo.h"
#include "plugin/Vst3ProgramRouting.h"
#include "plugin/LoopMeterClearDispatcher.h"
#include "plugin/ProcessorMessageLifetime.h"
#include "plugin/TransactionalFileWrite.h"
#include <array>
#include <cstring>
#include <mutex>
#include <thread>
static_assert(std::atomic<float>::is_always_lock_free, "Audio parameter loads must be lock-free");
static_assert(std::atomic<bool>::is_always_lock_free, "MIDI input readiness must be lock-free");
namespace aion {class DeviceCallbackBinding;class LocalCommandServer;class HostedInstrumentHost;class HostedEffectChainHost;struct HostedRuntime;}
struct LoadPreparation;
struct DevicePlaybackObservation {
    aion::CallbackClockStamp callback{};
    aion::CallbackAudibleTime time{};
    bool operator==(const DevicePlaybackObservation&) const noexcept = default;
};
namespace aion {
// D2b35: ONE "last successfully saved or opened project" pointer. Message
// thread only; no audio callback, APVTS state or archive format depends on it.
// The file is a small versioned JSON document written atomically beside a
// caller-injected settings path. Corrupt/missing/unwritable metadata is a safe
// "no recent project", never an error for an already saved archive or session.
class ProjectRecentStore final {
public:
    static constexpr int maxMetadataBytes=8192;
    static constexpr int maxPathBytes=4096;
    static juce::File defaultFile(){
       #if JUCE_LINUX || JUCE_BSD
        const auto config=juce::SystemStats::getEnvironmentVariable("XDG_CONFIG_HOME",{});
        const auto base=config.isEmpty()?juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile(".config")
            :juce::File::isAbsolutePath(config)?juce::File(config):juce::File{};
        return base==juce::File{}?base:base.getChildFile("Aion-Looper/project-recent.json");
       #else
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Aion-Looper/project-recent.json");
       #endif
    }
    explicit ProjectRecentStore(juce::File metadataFile={})
        : file(metadataFile==juce::File{}?defaultFile():std::move(metadataFile)){
        load();
    }
    const juce::File& getFile() const noexcept {return file;}
    bool available() const noexcept {return path.isNotEmpty();}
    juce::String getPath() const {return path;}
    juce::String getFileName() const {
        return path.isEmpty()?juce::String{}:juce::File(path).getFileName();
    }
    enum class InjectedFailure : int {none=0,write=1,publication=2,backupCleanup=3};
    void injectFailureForTest(InjectedFailure failure) noexcept {
        injectedFailure=static_cast<int>(failure);
    }
    // Explicit post-publication cleanup recovery message naming any surviving
    // staged backup; empty on normal success or failure.
    const juce::String& lastWarning() const noexcept {return lastCleanupWarning;}
    // A metadata failure must not invalidate the archive or the current
    // session: the in-memory choice advances regardless and only the restart
    // copy is lost. Returns whether the bounded atomic write succeeded.
    bool remember(const juce::String& absolutePath){
        lastCleanupWarning.clear();
        if(!validPath(absolutePath))return false;
        path=absolutePath;
        return persist();
    }
    // D2b35: explicit forget for a moved/deleted archive. The in-memory choice
    // is always cleared; a present metadata document is atomically replaced by
    // an empty versioned choice. A failed write is reported to the caller but
    // never revives or mutates the archive/session.
    bool forget(){
        lastCleanupWarning.clear();
        const bool hadChoice=available();
        path={};
        if(!hadChoice&&!file.existsAsFile())return true;
        return persist();
    }
private:
    static bool validPath(const juce::String& value){
        if(value.isEmpty()||value.getNumBytesAsUTF8()>maxPathBytes)return false;
        if(value.indexOfChar(0)>=0||!juce::File::isAbsolutePath(value))return false;
        const juce::File candidate(value);
        return candidate.getFileName().isNotEmpty()&&candidate.hasFileExtension("aionp");
    }
    void load(){
        path={};
        // A malformed or inaccessible document is simply no remembered choice.
        try {
            if(file==juce::File{})return;
            const auto size=file.getSize();
            if(!file.existsAsFile()||size<=0||size>maxMetadataBytes)return;
            juce::FileInputStream stream(file);
            if(!stream.openedOk())return;
            juce::MemoryBlock bytes;
            if(!stream.readIntoMemoryBlock(bytes,maxMetadataBytes+1))return;
            if(bytes.getSize()==0||bytes.getSize()>maxMetadataBytes)return;
            const auto* raw=static_cast<const char*>(bytes.getData());
            const auto length=static_cast<int>(bytes.getSize());
            if(!juce::CharPointer_UTF8::isValidString(raw,length))return;
            const auto value=juce::JSON::parse(juce::String::fromUTF8(raw,length));
            if(!value.isObject()||value.getProperty("format",{}).toString()!="aion-project-recent")return;
            const auto version=value.getProperty("version",{});
            if(!version.isInt()||static_cast<int>(version)!=1)return;
            const auto stored=value.getProperty("path",{});
            if(!stored.isString()||!validPath(stored.toString()))return;
            path=stored.toString();
        } catch(...) { path={}; }
    }
    bool persist() const {
        lastCleanupWarning.clear();
        try {
            if(file==juce::File{})return false;
            const auto parent=file.getParentDirectory();
            if(!parent.isDirectory()&&parent.createDirectory().failed())return false;
            auto* document=new juce::DynamicObject();
            document->setProperty("format","aion-project-recent");
            document->setProperty("version",1);
            document->setProperty("path",path);
            juce::var root(document);
            const auto text=juce::JSON::toString(root,false);
            const auto bytes=text.getNumBytesAsUTF8();
            if(bytes<=0||bytes>maxMetadataBytes)return false;
            const auto injected=injectedFailure;
            injectedFailure=static_cast<int>(InjectedFailure::none);
            juce::TemporaryFile temporary(file);
            bool written=false;
            {
                juce::FileOutputStream stream(temporary.getFile());
                if(stream.openedOk()
                    &&injected!=static_cast<int>(InjectedFailure::write)
                    &&stream.write(text.toRawUTF8(),bytes)){
                    stream.flush();
                    written=!stream.getStatus().failed();
                }
            }
            if(!written){
                temporary.deleteTemporaryFile();
                return false;
            }
            juce::String cleanupFailures;
            if(!publishSingleFileWithBackup(temporary,file,
                    injected==static_cast<int>(InjectedFailure::backupCleanup),
                    injected==static_cast<int>(InjectedFailure::publication),cleanupFailures)){
                temporary.deleteTemporaryFile();
                return false;
            }
            if(cleanupFailures.isNotEmpty())
                lastCleanupWarning="backup cleanup recovery required: could not remove staged backup file(s): "
                    +cleanupFailures;
            return true;
        } catch(...) { return false; }
    }
    juce::File file;
    juce::String path;
    mutable juce::String lastCleanupWarning;
    mutable int injectedFailure=static_cast<int>(InjectedFailure::none);
};
// Opt-in bounded native diagnostics.
//
// Fixed-size, message-thread-only storage: no heap allocation, locks or logging
// on the audio callback. Entries are redacted before storage and never include
// PCM/audio payloads, private filesystem paths or persisted project state.
class DiagnosticLog final {
public:
    static constexpr std::size_t capacity = 256;
    static constexpr std::size_t maxMessageLength = 280;
    static constexpr std::size_t maxStoredText = maxMessageLength + 1;

    enum class Category : std::uint8_t {
        system = 0, recording, routing, fx, preset, error, timing, command
    };

    struct Entry {
        std::uint64_t sequence = 0;
        std::int64_t timestampMs = 0;
        Category category = Category::system;
        std::uint16_t length = 0;
        std::array<char, maxStoredText> text{};
    };

    bool enabled() const noexcept { return enabled_; }
    std::size_t size() const noexcept { return count_; }
    std::uint64_t droppedCount() const noexcept { return dropped_; }
    std::uint64_t nextSequence() const noexcept { return nextSequence_; }
    std::uint64_t session() const noexcept { return session_; }
    static constexpr std::size_t maxEntries() noexcept { return capacity; }
    static constexpr std::size_t maxChars() noexcept { return maxMessageLength; }

    // Explicit opt-in. Enabling from the disabled state starts a fresh bounded
    // session; disabling retains the captured entries for inspection/copy.
    void enable() noexcept {
        if (enabled_) return;
        enabled_ = true;
        ++session_;
        start_ = 0;
        count_ = 0;
        dropped_ = 0;
        nextSequence_ = 1;
    }
    void disable() noexcept { enabled_ = false; }
    void clear() noexcept {
        start_ = 0;
        count_ = 0;
        dropped_ = 0;
    }

    // Fixed capacity: replacing the oldest entry increments droppedCount().
    bool add(Category category, const char* text, std::size_t textLength,
             std::int64_t timestampMs) noexcept {
        if (!enabled_) return false;
        char clean[maxStoredText]{};
        const std::size_t length = sanitize(text, textLength, clean, sizeof(clean));
        if (length == 0) return false;
        if (count_ == capacity) {
            start_ = (start_ + 1) % capacity;
            --count_;
            ++dropped_;
        }
        const std::size_t index = (start_ + count_) % capacity;
        auto& entry = entries_[index];
        entry = Entry{};
        entry.sequence = nextSequence_++;
        entry.timestampMs = timestampMs;
        entry.category = category;
        entry.length = static_cast<std::uint16_t>(length);
        std::memcpy(entry.text.data(), clean, length + 1);
        ++count_;
        return true;
    }

    const Entry& at(std::size_t chronologicalIndex) const noexcept {
        return entries_[(start_ + chronologicalIndex) % capacity];
    }

    static const char* categoryName(Category category) noexcept {
        switch (category) {
            case Category::system: return "system";
            case Category::recording: return "recording";
            case Category::routing: return "routing";
            case Category::fx: return "fx";
            case Category::preset: return "preset";
            case Category::error: return "error";
            case Category::timing: return "timing";
            case Category::command: return "command";
        }
        return "system";
    }

    // Bounded sanitizer applied to every stored message. Replaces private
    // path-like tokens with <path> and long opaque/audio-like tokens with
    // <redacted>; strips control characters and truncates deterministically.
    static std::size_t sanitize(const char* input, std::size_t inputLength,
                                char* output, std::size_t outputCapacity) noexcept {
        if (!output || outputCapacity == 0) return 0;
        output[0] = 0;
        if (!input || inputLength == 0) return 0;
        inputLength = inputLength > 4096 ? 4096 : inputLength;
        std::size_t out = 0;
        auto appendLiteral = [&](const char* text) noexcept {
            const std::size_t n = std::strlen(text);
            const std::size_t room = outputCapacity - 1 - out;
            const std::size_t take = n < room ? n : room;
            std::memcpy(output + out, text, take);
            out += take;
        };
        auto appendChar = [&](char c) noexcept {
            if (out + 1 < outputCapacity) output[out++] = c;
        };
        auto delimiter = [](char c) noexcept {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ','
                || c == ';' || c == '"' || c == '\'' || c == '(' || c == ')'
                || c == '[' || c == ']' || c == '{' || c == '}' || c == '='
                || c == '<' || c == '>' || c == '|';
        };
        const auto alpha = [](char c) noexcept {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        };
        const auto alnum = [&](char c) noexcept {
            return alpha(c) || (c >= '0' && c <= '9') || c == '+' || c == '/'
                || c == '=' || c == '_' || c == '-';
        };
        const auto pathExtension = [](const char* begin, std::size_t n) noexcept {
            auto endsWith = [&](const char* suffix) noexcept {
                const std::size_t m = std::strlen(suffix);
                if (n < m) return false;
                for (std::size_t i = 0; i < m; ++i) {
                    char a = begin[n - m + i];
                    char b = suffix[i];
                    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
                    if (a != b) return false;
                }
                return true;
            };
            return endsWith(".wav") || endsWith(".aionp") || endsWith(".alp")
                || endsWith(".aif") || endsWith(".aiff") || endsWith(".flac")
                || endsWith(".mp3") || endsWith(".ogg");
        };
        std::size_t i = 0;
        while (i < inputLength && out + 1 < outputCapacity) {
            const char c = input[i];
            if (c == '\r' || c == '\n' || c == '\t') {
                if (out > 0 && output[out - 1] != ' ') appendChar(' ');
                ++i;
                continue;
            }
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
                ++i;
                continue;
            }
            // Drive-letter, UNC and POSIX absolute paths (including optional
            // spaces) are consumed through their terminator and redacted.
            const bool drive = i + 2 < inputLength && alpha(input[i])
                && input[i + 1] == ':' && (input[i + 2] == '\\' || input[i + 2] == '/');
            const bool unc = i + 1 < inputLength
                && ((input[i] == '\\' && input[i + 1] == '\\')
                    || (input[i] == '/' && input[i + 1] == '/'));
            const bool rooted = (c == '/' && i + 1 < inputLength
                    && !delimiter(input[i + 1]) && input[i + 1] != '/')
                || (c == '~' && i + 1 < inputLength && input[i + 1] == '/');
            if (drive || unc || rooted) {
                appendLiteral("<path>");
                while (i < inputLength) {
                    const char p = input[i++];
                    if (p == '\r' || p == '\n' || static_cast<unsigned char>(p) < 0x20
                        || p == '"' || p == '\'' || p == ',' || p == ';'
                        || p == ')' || p == ']' || p == '}' || p == '|' || p == '>')
                        break;
                }
                continue;
            }
            if (delimiter(c)) {
                appendChar(c);
                ++i;
                continue;
            }
            // Scan one ordinary token. Private path characters, audio-ish
            // filenames and long opaque/base64-like payloads are redacted.
            std::size_t end = i;
            bool hasPath = false;
            bool opaque = true;
            while (end < inputLength && !delimiter(input[end])) {
                const char t = input[end];
                if (t == '\\' || t == '/') hasPath = true;
                if (!alnum(t) && t != '.' && t != ':') opaque = false;
                ++end;
            }
            const std::size_t n = end - i;
            if (hasPath || pathExtension(input + i, n)
                || (n >= 64 && opaque) || (n == 1 && (c == '/' || c == '\\'))) {
                appendLiteral(hasPath || pathExtension(input + i, n) ? "<path>" : "<redacted>");
            } else {
                const std::size_t room = outputCapacity - 1 - out;
                const std::size_t take = n < room ? n : room;
                std::memcpy(output + out, input + i, take);
                out += take;
            }
            i = end;
        }
        while (out > 0 && output[out - 1] == ' ') --out;
        output[out] = 0;
        return out;
    }

private:
    std::array<Entry, capacity> entries_{};
    std::size_t start_ = 0;
    std::size_t count_ = 0;
    std::uint64_t nextSequence_ = 1;
    std::uint64_t dropped_ = 0;
    std::uint64_t session_ = 0;
    bool enabled_ = false;
};
}
// Native diagnostics, never an IPC meter level or proof of audible playback.
struct MeterServiceStatus {
    std::uint32_t generation=0;
    std::uint64_t passes=0,examined=0,started=0,cleared=0,applied=0,rejected=0;
    unsigned cleanupRoutes=0,pendingCleanups=0,attachedGraphs=0; // Native ownership diagnostics only.
    std::uint64_t buffers=0,bufferApplied=0;
    std::uint64_t plays=0,playApplied=0;
    std::uint64_t stops=0,stopApplied=0;
    std::uint64_t queued=0,queueApplied=0;
    std::uint64_t windows=0,windowApplied=0,windowIgnored=0;
    std::uint64_t queuedDeferredPasses=0; // Full fact-batch deferrals, message thread only.
    unsigned pendingWindows=0,readyWindows=0;
    bool current=false,timerRunning=false;
};
class AionProcessor final : private aion::ProcessorMessageLifetime, public juce::AudioProcessor, public aion::vst3::OverflowSink, private juce::Timer {
public:
    using ExportDestination = std::function<void(const juce::String&, std::function<void(juce::File)>)>;
    // D2b28 save-only project archive status. The job is public so the archive
    // helper functions can operate on the bounded worker-owned snapshot without
    // adding another translation unit (CMake is owner-protected).
    enum class ProjectSaveState : std::uint8_t {idle,choosing,capturing,writing,saved,cancelled,failed};
    // D2b29 persistence S2a: read-only, non-mutating archive inspection. It never
    // applies PCM/state to the live session; only a bounded validation summary is
    // published. GUI LOAD remains disabled until the open transaction exists.
    enum class ProjectInspectState : std::uint8_t {idle,reading,validated,failed,cancelled};
    struct ProjectInspectTrackSummary {
        unsigned id=0;
        bool present=false;
        std::uint32_t length=0;
        unsigned channels=0;
        double sampleRate=0;
        juce::String name,pcmSha256;
    };
    // D2b31-1: every validated state section is retained in a detached staging
    // object built by the bounded reader. It never aliases APVTS, owner caches,
    // MIDI settings or live engine state.
    struct ProjectOpenStaged;
    struct ProjectInspectJob {
        juce::File target;
        std::uint32_t request=0;
        std::uint64_t archiveBytes=0,stateBytes=0,audioBytes=0;
        std::atomic<bool> cancel{false};
        std::atomic<bool> holdForTest{false},holdReached{false};
        std::atomic<int> injectedFailure{0};
        std::atomic<int> result{0}; // 0 pending, 1 validated, 2 failed, 3 cancelled.
        juce::String error,status;
        juce::String projectName,appVersion,createdUtc,stateSha256;
        std::uint64_t projectNameRevision=0; // Message-owned name identity captured at open admission.
        std::uint64_t recentIntent=0; // D2b35 admission identity for the recent-project pointer.
        int formatVersion=0;
        double sampleRate=0;
        std::int64_t snapshotFrame=0;
        std::uint32_t trackCount=0,presentTracks=0;
        std::array<ProjectInspectTrackSummary,aion::LoopBank::trackCount> tracks{};
        juce::var summary; // Message-owned publication after result==1.
        // D2b31: the same bounded reader can retain a reusable staged open. The
        // PCM/state/name banks stay worker-owned until the message owner consumes
        // the terminal id=1 result; inspect clears them before publication.
        bool forOpen=false;
        std::uint32_t generation=0;
        std::uint64_t cancellation=0,editRevision=0;
        std::array<aion::LoopBank::ProjectOpenPin,aion::LoopBank::trackCount> openPins{};
        std::array<aion::LoopBank::ProjectOpenTrack,aion::LoopBank::trackCount> openTracks{};
        std::array<juce::String,aion::LoopBank::trackCount> openNames{};
        juce::MemoryBlock openState;
        std::unique_ptr<ProjectOpenStaged> openStaged;
    };
    // Immutable sampler PCM travelling through the project save/open transaction.
    // The metadata subset is versioned in state.bin; this carries only audio.
    struct SamplerArchiveClip {
        bool present=false;
        // The source was mono. The manifest states sourceChannels 1 and the
        // project WAV is written with one channel, so a reload keeps the mono
        // equal-power pan law instead of silently becoming stereo.
        bool mono=false;
        double sampleRate=0;
        std::uint64_t clipId=0;
        std::vector<float> left,right;
    };
    using SamplerArchive = std::array<SamplerArchiveClip,aion::samplerCapacity>;
    struct ProjectSaveJob {
        juce::File target;
        bool overwriteAuthorized=false;
        juce::String projectName;
        // An omitted request name saves the current native owner; an explicit
        // name (including empty) is the manifest value and becomes the owner only
        // if this revision is still current when the save completes.
        bool projectNameExplicit=false;
        std::uint64_t projectNameRevision=0;
        juce::MemoryBlock state;
        std::array<juce::String,aion::LoopBank::trackCount> names{};
        std::array<std::uint64_t,aion::LoopBank::trackCount> nameSerials{};
        aion::EngineView expectedView{};
        aion::LoopBank::ProjectSnapshotResult snapshot{};
        SamplerArchive samplerClips{};
        std::uint32_t request=0,generation=0;
        std::uint64_t sequence=0;
        std::uint64_t recentIntent=0; // D2b35 admission identity for the recent-project pointer.
        // D2b36: a recovery/autosave job reuses this exact bounded snapshot and
        // versioned writer but never publishes the recent pointer or owner name.
        // It validates the completed sibling archive before the atomic replace.
        bool recovery=false;
        // A foreground SAVE admitted while autosave is active first lets the
        // background capture/writer settle its cancellation, then requests its
        // own snapshot. This is message-thread state, never read by audio.
        bool waitingForAutosave=false;
        AionProcessor* owner=nullptr;
        juce::String createdUtc;
        bool validationPending=false;
        std::atomic<bool> cancel{false},holdForTest{false},holdReached{false};
        std::atomic<bool> commitHoldForTest{false},commitReached{false};
        std::atomic<bool> publicationHoldForTest{false},publicationReached{false};
        std::atomic<int> injectedFailure{0},writeResult{0}; // 0 pending, 1 success, 2 failure, 3 cancelled.
        juce::String writeError,writeWarning;
    };
    using OutputLatencyReader = std::function<aion::DeviceOutputLatency()>; // Optional controlled prepare-time IO.
    using ProcessorClockReader = double (*)() noexcept; // Immutable native test seam, never IPC.
    // The optional metadata file is an isolated test/product injection point for
    // the ONE recent-project pointer. Empty selects the native user-settings file.
    explicit AionProcessor(ExportDestination = {},OutputLatencyReader = {},ProcessorClockReader = nullptr,
                           aion::DeviceCallbackBinding* controlledDeviceClockOwner = nullptr,
                           juce::File projectRecentMetadataFile = {},
                           juce::File projectRecoveryDirectory = {});
    ~AionProcessor() override;
    void prepareToPlay(double, int) override;
    void releaseResources() override;
    using juce::AudioProcessor::processBlock;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Aion-Looper"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;
    void releaseStutter() noexcept {engine.cancelStutter();}
    void cancelExport(); // Editor close cancels an unchosen destination.
    // Explicit master recording. Only an unchosen destination is retired by
    // navigation/editor close; an accepted take remains governed by stop/cancel.
    void cancelMasterRecordChooser();
    // Editor close/navigation also retires an unchosen .rpp destination. A
    // chooser callback that arrives after this cannot admit an export.
    void cancelReaperExportChooser();
    void cancelLoadChooser(); // Editor close cancels an unchosen WAV import.
    // D2b28 project save-only archive. One bounded asynchronous save intent is
    // shared by the GUI and CLI; the editor close only cancels an unchosen dialog.
    void cancelProjectSave();
    void cancelProjectSaveChooser();
    // Shared GUI/CLI project inspect. The bounded archive reader owns no audio
    // state and produces only a validation summary; it never restores a session.
    void cancelProjectInspect();
    // D2b31: shared GUI/CLI open. The archive is read once into bounded staged
    // banks, prevalidated state/effects are prepared off audio, then the accepted
    // core transaction installs every clip/control at one boundary. A rejected or
    // cancelled open restores the previous session settings and names.
    // D2b33: an explicit replace request may target an entirely idle stopped
    // session. A GUI-origin replacement pauses at awaitingReplace so the user can
    // confirm discarding that exact pinned session before preparation starts.
    enum class ProjectOpenState : std::uint8_t {idle,choosing,reading,awaitingReplace,preparing,committing,adopting,confirming,restoring,opened,cancelled,failed};
    enum class ProjectOpenInjectedFailure : int {none=0,outOfMemory=1,prepare=2,commit=3,publication=4};
    void cancelProjectOpen();
    void cancelProjectOpenChooser();
    void setProjectOpenDestinationForTest(std::function<void(const juce::String&,std::function<void(juce::File)>)> destination) {
        projectOpenDestination=std::move(destination);
    }
    void injectProjectOpenFailureForTest(ProjectOpenInjectedFailure failure) noexcept {
        projectOpenFailureInjection.store(static_cast<int>(failure),std::memory_order_release);
    }
    // A replacement chooser must pin its authorized session before opening. This
    // seam proves a capture failure refuses the chooser instead of continuing
    // with no witness (fail-closed admission).
    void injectProjectOpenWitnessFailureForTest(bool fail) noexcept {
        projectOpenWitnessFailureInjection.store(fail,std::memory_order_release);
    }
    void holdProjectOpenForTest(bool hold) noexcept {
        projectOpenHoldForTest.store(hold,std::memory_order_release);
        if(!hold)projectOpenHoldReached.store(false,std::memory_order_release);
        if(projectOpenJob){
            projectOpenJob->holdForTest.store(hold,std::memory_order_release);
            if(!hold)projectOpenJob->holdReached.store(false,std::memory_order_release);
        }
    }
    bool projectOpenHeldForTest() const noexcept {
        return projectOpenJob&&projectOpenJob->holdReached.load(std::memory_order_acquire);
    }
    // Deterministic preparation-stage holds: 1 = staged state validated but no
    // effects bank submitted; 2 = prepared effects bank waiting for the one
    // project install; 3 = audio committed, message adoption not yet run;
    // 4 = install request submitted to audio but its result not yet consumed.
    // Live PCM/settings/names/MIDI must be unchanged while held.
    void holdProjectOpenStageForTest(int stage) noexcept {
        projectOpenStageHold.store(stage,std::memory_order_release);
        if(stage==0)projectOpenStageReached.store(0,std::memory_order_release);
    }
    bool projectOpenStageHeldForTest() const noexcept {
        return projectOpenStageReached.load(std::memory_order_acquire)!=0;
    }
    void setProjectOpenBarrierDispatchHookForTest(std::function<void()> hook) {
        projectOpenBarrierDispatchHook=std::move(hook);
    }
    bool projectOpenIdleForTest() const noexcept {return projectOpenState==ProjectOpenState::idle;}
    // Exact project-save admission predicate (the same checks the save path
    // applies), so a test that waits for settlement cannot see a subset that
    // omits, for example, pending AFX values or a tempo acknowledgement.
    bool effectsAndPresetSettledForTest() {
        juce::String reason;
        return !projectSavePendingReason(reason);
    }
    // Deterministic core worker-prepare failure seams for the product open test.
    void failNextProjectOpenAllocationForTest(unsigned track) noexcept {
        engine.failNextProjectOpenAllocationForTest(track);
    }
    void failNextProjectOpenRegistrationForTest(unsigned track) noexcept {
        engine.failNextProjectOpenRegistrationForTest(track);
    }
    enum class ProjectInspectInjectedFailure : int {none=0,outOfMemory=1};
    void injectProjectInspectFailureForTest(ProjectInspectInjectedFailure failure) noexcept {
        projectInspectFailureInjection.store(static_cast<int>(failure),std::memory_order_release);
    }
    void holdProjectInspectForTest(bool hold) noexcept {
        projectInspectHoldForTest.store(hold,std::memory_order_release);
        if(!hold)projectInspectHoldReached.store(false,std::memory_order_release);
        if(projectInspectJob){
            projectInspectJob->holdForTest.store(hold,std::memory_order_release);
            if(!hold)projectInspectJob->holdReached.store(false,std::memory_order_release);
        }
    }
    bool projectInspectHeldForTest() const noexcept {
        return projectInspectJob&&projectInspectJob->holdReached.load(std::memory_order_acquire);
    }
    void setProjectSaveDestinationForTest(std::function<void(const juce::String&,bool,std::function<void(juce::File)>)> destination) {
        projectSaveDestination=std::move(destination);
    }
    // Test-host-only destination for the same native complete-performance .rpp
    // chooser completion/admission. The production FileChooser and every file
    // writer remain unchanged.
    void setReaperExportDestinationForTest(std::function<void(const juce::String&,std::function<void(juce::File)>)> destination) {
        reaperExportDestination=std::move(destination);
    }
    enum class ProjectSaveInjectedFailure : int {none=0,outOfMemory=1,encode=2,write=3,rename=4,publication=5,backupCleanup=6};
    void injectProjectSaveFailureForTest(ProjectSaveInjectedFailure failure) noexcept {
        projectSaveFailureInjection.store(static_cast<int>(failure),std::memory_order_release);
    }
    void holdProjectSaveWorkerForTest(bool hold) noexcept {
        projectSaveHoldForTest.store(hold,std::memory_order_release);
        if(!hold)projectSaveHoldReached.store(false,std::memory_order_release);
        for(auto* job:projectSaveJobs()){
            if(!job)continue;
            job->holdForTest.store(hold,std::memory_order_release);
            if(!hold)job->holdReached.store(false,std::memory_order_release);
        }
    }
    bool projectSaveWorkerHeldForTest() const noexcept {
        return (projectSaveJob&&projectSaveJob->holdReached.load(std::memory_order_acquire))
            ||(projectAutosaveJob&&projectAutosaveJob->holdReached.load(std::memory_order_acquire));
    }
    // Deterministic no-replace race seam: hold after the archive is written to
    // its temporary file and before the atomic publication point.
    void holdProjectSaveCommitForTest(bool hold) noexcept {
        projectSaveCommitHold.store(hold,std::memory_order_release);
        for(auto* job:projectSaveJobs()){
            if(!job)continue;
            job->commitHoldForTest.store(hold,std::memory_order_release);
            if(!hold)job->commitReached.store(false,std::memory_order_release);
        }
    }
    bool projectSaveCommitHeldForTest() const noexcept {
        return (projectSaveJob&&projectSaveJob->commitReached.load(std::memory_order_acquire))
            ||(projectAutosaveJob&&projectAutosaveJob->commitReached.load(std::memory_order_acquire));
    }
    // Deterministic post-publication seam: cancellation here cannot undo success.
    void holdProjectSavePublicationForTest(bool hold) noexcept {
        projectSavePublicationHold.store(hold,std::memory_order_release);
        for(auto* job:projectSaveJobs()){
            if(!job)continue;
            job->publicationHoldForTest.store(hold,std::memory_order_release);
            if(!hold)job->publicationReached.store(false,std::memory_order_release);
        }
    }
    bool projectSavePublicationHeldForTest() const noexcept {
        return (projectSaveJob&&projectSaveJob->publicationReached.load(std::memory_order_acquire))
            ||(projectAutosaveJob&&projectAutosaveJob->publicationReached.load(std::memory_order_acquire));
    }
    bool projectSnapshotReadyForTest() const noexcept {return engine.projectSnapshotReadyForTest();}
    void pauseProjectSaveValidationForTest(bool pause) noexcept {
        projectSaveValidationPause.store(pause,std::memory_order_release);
        if(!pause)projectSaveValidationReached.store(false,std::memory_order_release);
    }
    bool projectSaveValidationPausedForTest() const noexcept {return projectSaveValidationReached.load(std::memory_order_acquire);}
    // D2b36 bounded project autosave. The fixed recovery archive is never a
    // recent-project choice and never auto-loads. Debounce/retry seams are
    // message-thread only and exist for deterministic production-processor tests.
    enum class ProjectAutosaveState : std::uint8_t {idle,capturing,writing,published,deferred,failed};
    static const char* projectAutosaveStateName(ProjectAutosaveState) noexcept;
    void setProjectAutosaveDebounceForTest(int milliseconds) noexcept {
        projectAutosaveDebounceMs=juce::jlimit(0,3600000,milliseconds);
    }
    void setProjectAutosaveRetryDelayForTest(int milliseconds) noexcept {
        projectAutosaveRetryDelayMs=juce::jlimit(0,600000,milliseconds);
    }
    void triggerProjectAutosaveForTest() noexcept {
        noteProjectAutosaveDirty();projectAutosaveNotBefore=0;
    }
    unsigned projectAutosaveAttemptsForTest() const noexcept {return projectAutosaveAttempts;}
    std::uint64_t projectOpenEditRevisionForTest() const noexcept {return engine.projectOpenEditRevision();}
    // Message-only deterministic audio interleave seam for native tracker load.
    void setTrackerLoadDispatchHookForTest(std::function<void()> hook) {
        trackerLoadDispatchHook=std::move(hook);
    }
    unsigned projectAutosaveDeferredForTest() const noexcept {return projectAutosaveDeferred;}
    bool projectAutosaveActiveForTest() const noexcept {
        return projectAutosaveState==ProjectAutosaveState::capturing
            ||projectAutosaveState==ProjectAutosaveState::writing;
    }
    bool projectRecoveryAvailableForTest() const noexcept {return projectRecoveryAvailable;}
    juce::String projectRecoveryPathForTest() const {return projectRecoveryFile.getFullPathName();}
    void cancelProjectAutosave();
    // D2b35 deterministic recent-pointer ordering/read seam. Message thread only.
    bool rememberProjectRecentForTest(const juce::File& file,std::uint64_t intent){
        return rememberProjectRecent(file,intent);
    }
    void injectProjectRecentFailureForTest(aion::ProjectRecentStore::InjectedFailure failure) noexcept {
        projectRecent.injectFailureForTest(failure);
    }
    juce::String projectRecentPathForTest() const {return projectRecent.getPath();}
    juce::String projectRecentWarningForTest() const {return projectRecent.lastWarning();}
    // D2b20 native picker lifetime hooks. They drive the same completion path as
    // the OS dialog and never replace a dialog-visible test.
    unsigned beginLoadChooserForTest(unsigned track,std::uint64_t clearEpoch,std::uint32_t generation);
    void completeLoadChooserForTest(unsigned token,const juce::String& path);
    bool loadChooserOpenForTest();
    // Deterministic pause point after the bounded file read, before decode. It
    // proves the message owner keeps serving while preparation is in flight.
    void pauseLoadPreparationForTest(bool pause) noexcept {loadPauseForTest.store(pause,std::memory_order_release);}
    bool loadPreparationPausedForTest() const noexcept {return loadPauseReached.load(std::memory_order_acquire);}
    // A test-only gate that holds the worker (even across cancellation) before
    // its read, proving ordinary admission never joins a live preparation.
    void holdLoadPreparationForTest(bool hold) noexcept {loadHoldForTest.store(hold,std::memory_order_release);}
    bool loadPreparationHeldForTest() const noexcept {return loadHoldReached.load(std::memory_order_acquire);}
    bool loadPreparationIdleForTest() const noexcept {return loadWorkerState.load(std::memory_order_acquire)==0;}
    // Deterministic preparation allocation-failure boundary; consumed once.
    void failNextLoadAllocationForTest() noexcept {loadFailAllocationForTest.store(true,std::memory_order_release);}
    // Test-host-only destination for the same native chooser completion/admission.
    void setLoadPickerPathForTest(const juce::String& path) {loadPickerPathForTest=path;}
    // The same filename-to-label rule the native load receipt applies for GUI and
    // CLI. Exposed for the bounded invalid/overlong fallback check only.
    static juce::String loadedLoopNameForTest(const juce::String& fileName);
    // Test-only exact committed float PCM reference for the connected AFX
    // acceptance fixture. Message thread only; bounded worker copy through the
    // same pinned-export ownership as the product WAV route. No RPC/UI surface.
    bool exportClipFloatForTest(unsigned track);
    // true = consumed terminal result; an empty payload is a stale/failed export.
    bool takeClipFloatForTest(unsigned track,aion::WavExport& out);
    // Deterministic REAPER-export seams. Completion validation runs only after
    // the bounded encoder output is ready; the pause below keeps that output and
    // lets a test apply a stale session/clip change at the owner boundary.
    void pauseReaperExportCompletionForTest(bool pause) noexcept {
        reaperExportPauseForTest.store(pause,std::memory_order_release);
        if(!pause)reaperExportCompletionReached.store(false,std::memory_order_release);
    }
    bool reaperExportCompletionPausedForTest() const noexcept {
        return reaperExportCompletionReached.load(std::memory_order_acquire);
    }
    // Deterministic active master-export write checkpoint: after all media and
    // project temporaries are staged (and, for overwrite, after existing
    // destinations are backed up) but before the first publication. A cancel
    // or editor close while paused must roll back and restore the prior set.
    void pauseReaperMasterExportWriteForTest(bool pause) noexcept {
        reaperMasterWritePauseForTest.store(pause,std::memory_order_release);
        if(!pause)reaperMasterWriteReachedForTest.store(false,std::memory_order_release);
    }
    bool reaperMasterExportWritePausedForTest() const noexcept {
        return reaperMasterWriteReachedForTest.load(std::memory_order_acquire);
    }
    enum class ReaperExportInjectedFailure : int {none=0,mediaWrite=1,projectWrite=2,destinationAppears=3,projectPublish=4,mediaCleanup=5,mediaWriteLater=6,backupCleanup=7};
    void injectReaperExportFailureForTest(ReaperExportInjectedFailure failure) noexcept {
        reaperExportFailureInjection.store(static_cast<int>(failure),std::memory_order_release);
    }
    // A real rate change also advances the audio generation, which is refused
    // first. This isolates the independent captured-rate guard.
    void setReaperExportExpectedRateForTest(double rate) noexcept {reaperExportRate=rate;}
    // Deterministic RECORD MASTER chooser/writer seams. They exercise the same
    // admission/service paths as the GUI, never a second recorder.
    enum class MasterRecordState : std::uint8_t {idle,choosing,starting,recording,stopping,saved,failed,cancelled};
    void setMasterRecordDestinationForTest(std::function<void(const juce::String&,std::function<void(juce::File)>)> destination) {
        masterRecordDestination=std::move(destination);
    }
    // Deterministic unique local-take directory seam for immediate GUI recording.
    void setMasterRecordLocalStorageForTest(juce::File root) {masterRecordLocalStorageOverride=std::move(root);}
    void injectMasterRecordFailureForTest(int failure) noexcept {masterRecordFailureInjection.store(failure,std::memory_order_release);}
    void injectMasterRecordSaveFailureForTest(int failure) noexcept {masterRecordSaveFailureInjection.store(failure,std::memory_order_release);}
    void injectDroneExportFailureForTest(int failure) noexcept {droneExportFailureInjection.store(failure,std::memory_order_release);}
    void injectLoopExportFailureForTest(int failure) noexcept {loopExportFailureInjection.store(failure,std::memory_order_release);}
    enum class PluginScanFolderInjectedFailure : int {none=0,write=1,publication=2,backupCleanup=3};
    void injectPluginScanFolderFailureForTest(PluginScanFolderInjectedFailure failure) noexcept {
        pluginScanFolderFailureInjection.store(static_cast<int>(failure),std::memory_order_release);
    }
    MasterRecordState masterRecordStateForTest() const noexcept {return masterRecordState;}
    std::uint64_t masterRecordFramesForTest() const noexcept {return masterRecordFrames;}
    void cancelMidiLearn(); // MIDI performance continues without an editor.
    void programInputOverflow() noexcept override {vst3ProgramOverflow.store(true,std::memory_order_release);}
    aion::AudioInspection inspectAudioThread(std::uint32_t track=0) const noexcept {return engine.inspectAudioThread(track);}
    // Diagnostic/test-only reproduction of the retained hard output clamp.
    void setHardClampForTest(bool hard) noexcept {engine.setHardClampForTest(hard);}
    void setCompressorHandoffForTest(bool enabled) noexcept {engine.setCompressorHandoffForTest(enabled);}
    aion::LoopBank::AfxInspection inspectAfxAudioThread() const noexcept {return engine.inspectAfxAudioThread();}
    aion::CallbackClockStamp inspectCallbackClockAudioThread() const noexcept {return engine.inspectCallbackClockAudioThread();}
    // Message owner only. Reads this processor's coherent view, never a foreign
    // supplied stamp. Reported-latency estimate; not xrun/DAC calibration or IPC.
    bool readDevicePlayback(DevicePlaybackObservation&) noexcept;
    MeterServiceStatus inspectMeterServiceMessageThread() const noexcept;
    bool requestQueuedMeterWindowMessageThread(unsigned track) noexcept;
    bool requestQueuedMeterGraphMessageThread(unsigned track) noexcept;
    bool readQueuedMeterCallbackTimeMessageThread(unsigned track,aion::QueuedMeterCallbackTime&) noexcept;
    bool requestQueuedMeterGraphDueMessageThread(const aion::QueuedMeterCallbackTime&) noexcept;
    bool readMeterCleanupCallbackTimeMessageThread(unsigned track,aion::MeterStopCallbackTime&) noexcept;
    juce::var request(const juce::Array<juce::var>&); // Message thread only.
    // Internal D2b1 entry for tests/owner integration. No public RPC/UI/CLI.
    bool applyFullPresetTrack(unsigned track,std::string_view name); // Message thread.
    void serviceFullPreset();
    bool fullPresetPending() const noexcept {return fullPreset.active;}
    bool fullPresetAccepted() const noexcept {return fullPresetLastAccepted;}
    std::string fullPresetStatusText() const {return fullPresetStatus;}
    std::uint32_t fullPresetLastRequestId() const noexcept {return fullPresetLastRequest;}
    aion::ArpPreparationStatus fullPresetOwnerStatus() const noexcept {return arpOwner.restoreStatus();}
    bool fullPresetOwnerRestoring() const noexcept {return arpOwner.restoring();}
    std::uint32_t fullPresetRequestId() const noexcept {return fullPreset.active?fullPreset.request:0;}
    std::uint32_t fullPresetReceiptRequest() const noexcept {return arpOwner.restoreReceipt().requestId;}
    void serviceOwnersForTest() {serviceEqualizer();}
    // D2b31-2 deterministic post-audio-commit allocation gate: this runs the
    // exact message adoption once and is then a no-op until the open finishes.
    bool adoptProjectOpenMessageStateForTest();
    // Native test access only (no RPC or product control): occupy sampler clip
    // slots or command capacity so a project-adoption preflight can be forced to
    // refuse deterministically.
    void saturateSamplerSlotsForTest(unsigned count) {
        std::lock_guard guard(midiSettingsMutex);
        auto& bank=engine.samplerBank();
        for(unsigned n=0;n<count;++n){
            std::uint64_t id=0;
            (void)bank.loadClip(0,std::vector<float>(4,0.1f),{},48000.0,id);
        }
    }
    void saturateSamplerCommandsForTest() {
        std::lock_guard guard(midiSettingsMutex);
        auto& bank=engine.samplerBank();
        while(bank.control(aion::SamplerCommandType::volume,0,0.5f)){}
    }
    // Native sampler file-picker ownership. Message thread only: the OS dialog
    // and its completion live there, and the decoded clip is installed by the
    // ordinary sampler service. The test hooks drive the same completion path
    // without a dialog.
    void cancelSamplerChooser();
    // Native hosted-instrument test seam only; never exposed through IPC or state.
    void setHostedInstrumentTestFactoryForTest(
        std::function<std::unique_ptr<juce::AudioPluginInstance>(const aion::HostedPluginIdentity&,juce::String&)> factory,
        std::vector<aion::HostedPluginIdentity> identities={});
    void setHostedEffectTestFactoryForTest(
        std::function<std::unique_ptr<juce::AudioPluginInstance>(const aion::HostedPluginIdentity&,juce::String&)> factory,
        std::vector<aion::HostedPluginIdentity> identities={});
    // Native deterministic failure seams only; never exposed through IPC/state.
    void injectNextHostedChainConfigureFailureForTest() noexcept {hostedChainConfigureFailureForTest=true;}
    void injectNextHostedStatePublicationFailureForTest() noexcept {hostedStatePublicationFailureForTest=true;}
    void setSamplerPickerPathForTest(const juce::String& path) {samplerPickerPathForTest=path;}
    void setSamplerPickerBeforeLockHookForTest(std::function<void()> hook) {samplerPickerBeforeLockHook=std::move(hook);}
    void setSamplerFxAfterDelayStageHookForTest(std::function<void()> hook) {samplerFxAfterDelayStageHook=std::move(hook);}
    std::uint64_t beginSamplerChooserForTest(unsigned id);
    void completeSamplerChooserForTest(std::uint64_t token,const juce::String& path);
    bool samplerChooserOpenForTest();
    // AFX D1 message-owner diagnostics. Message thread only, like the owners.
    bool afxPending() const noexcept {return afxRestorePending||afxOwner.pending();}
    bool afxValuesPending() const noexcept {return afxOwner.pendingValues();}
    std::uint32_t afxLetterMask() const noexcept {return afxOwner.letterMask();}
    // AFX D2.2 native picker ownership. Message thread only: cancellation retires
    // the open dialog and any unconsumed selection without touching committed
    // effects. `userCancel` names an explicit GUI/CLI cancellation, which reports
    // the cancelled import stage; lifecycle cancellation (reload/editor close)
    // retires any caption instead so a new document never inherits it. The test
    // hooks drive the same owner path without an OS dialog.
    void cancelAfxChooser(bool userCancel=false);
    unsigned beginAfxChooserForTest(bool enabled);
    void completeAfxChooserForTest(unsigned token, const juce::String& path);
    bool afxChooserOpenForTest();
    juce::AudioProcessorValueTreeState parameters;
private:
    // Message-thread-only opt-in verbose diagnostics. Fixed-size heap-backed
    // storage owned by construction; never touched by processBlock/audio owners,
    // APVTS, project archives or network code.
    aion::DiagnosticLog diagnosticLog;
    bool diagnosticBaselineValid=false;
    std::uint32_t diagnosticGeneration=0;
    bool diagnosticAudioReady=false;
    bool diagnosticRejected=false,diagnosticPoolFull=false,diagnosticAudioReset=false;
    std::uint32_t diagnosticRejectedRequest=0;
    std::uint32_t diagnosticMidiOverflows=0,diagnosticMidiRejections=0;
    std::uint8_t diagnosticMasterRecordState=0;
    std::array<std::uint8_t,aion::LoopBank::trackCount> diagnosticTrackStates{};
    std::array<bool,aion::LoopBank::trackCount> diagnosticTrackFailed{};
    std::uint32_t diagnosticLastAppliedRequest=0;
    juce::var requestCore(const juce::Array<juce::var>&);
    bool diagnosticsRequest(const juce::var&,juce::DynamicObject&);
    void diagnosticsResetBaseline();
    void diagnosticsObserveView();
    void diagnosticsRecordRequest(const juce::var&,const juce::var&,double);
    aion::ProjectRecentStore projectRecent; // D2b35 message-owned recent pointer; never audio/state.
    friend struct AionDelayProcessorTestAccess; // Native test access only; no RPC or product control.
    friend struct AionJointEffectsProcessorTestAccess;
    friend struct AionReverbStateTestAccess;
    friend struct AionLoadProcessorTestAccess;
 friend struct AionSamplerProcessorTestAccess; // Native test access only; no RPC or product control.
    friend struct AionDroneProcessorTestAccess; // Native test access only; no RPC or product control.
    friend struct AionHostedInstrumentTestAccess; // Native hosted-instrument test access only.
    OutputLatencyReader outputLatencyReader; // Never invoked in processBlock or IPC.
    ProcessorClockReader processorClockReader=nullptr;
    aion::DeviceCallbackBinding* controlledDeviceClockOwner=nullptr; // Immutable controlled IO seam; never IPC.
    aion::DeviceCallbackBinding* deviceClockOwner=nullptr; // Replaced at prepare; audio lifecycle only.
    std::uint32_t deviceClockEpoch=0;
    std::atomic<std::uint32_t> activeDeviceClockEpoch{0}; // Private lifecycle guard, never telemetry.
    // A completed host prepare, independent of Standalone/device-clock ownership.
    // Zero during prepare and after release; never mutate message-owned meters here.
    std::atomic<std::uint32_t> preparedGeneration{0};
    void invalidateDeviceClock() noexcept;
    std::recursive_mutex midiSettingsMutex; // Non-audio configuration/state serialization only.
    aion::MidiSettings midiSettings;
    aion::MixerSettings mixerSettings; // Message-owned accepted mixer state; audio applies via queue.
    bool midiMixerRetry=false; // INPUT-strip MIDI intent awaiting a free audio mixer queue slot.
    aion::InputFxLibrary inputFxLibrary; // Message-owned FX-only preset library; never on audio callback.
    aion::HostedInstrumentState hostedInstrumentState; // Message-owned identity/state; never on audio callback.
    juce::String hostedInstrumentError; // Last message-owned load/restore/recapture error; never audio.
    enum class HostedInstrumentRecaptureState : std::uint8_t {
        none,idle,captured,failed,timeout,busy,stale
    };
    // Plain state plus fixed text keep post-commit project adoption free of
    // heap new/delete; snapshot/CLI format juce::String only when requested.
    HostedInstrumentRecaptureState hostedInstrumentRecaptureStatus{HostedInstrumentRecaptureState::none};
    static constexpr std::size_t hostedInstrumentRecaptureErrorCapacity=512;
    std::array<char,hostedInstrumentRecaptureErrorCapacity> hostedInstrumentRecaptureErrorText{};
    static const char* hostedInstrumentRecaptureStateName(HostedInstrumentRecaptureState) noexcept;
    void setHostedInstrumentRecaptureState(HostedInstrumentRecaptureState,const juce::String& error);
    std::unique_ptr<aion::HostedInstrumentHost> hostedInstrument; // JUCE instances; audio only begins/renders/ends.
    struct HostedPlacementRecord {
        aion::HostedEffectPlacementState state;
        int slot=-1;
        juce::String error;
        bool missing=false;
    };
    struct HostedChainStage {
        std::vector<HostedPlacementRecord> placements;
        std::vector<std::unique_ptr<aion::HostedRuntime>> runtimes; // parallel; null = no runtime publication
        std::vector<bool> replaceRuntime; // parallel; true => publish runtime/clear for this placement
        aion::InputChainOrder order{};
        std::uint64_t nextPlacementId=1;
        bool legacyMode=false;
        std::uint64_t legacyViewId=0;
        juce::String error;
    };
    std::vector<HostedPlacementRecord> hostedPlacements; // Message-owned InputId 0 hosted chain; never audio.
    std::uint64_t hostedNextPlacementId=1; // Durable per-input placement ID anchor.
    std::uint64_t hostedChainEpochCounter=0; // Monotonic runtime handoff epoch; never persisted.
    std::uint64_t hostedLegacyViewId=0; // Compatibility single-insert snapshot target.
    bool hostedChainMode=false; // Persist ordered HostedEffectChain instead of legacy HostedEffectState.
    bool hostedChainConfigureFailureForTest=false;
    bool hostedStatePublicationFailureForTest=false;
    std::unique_ptr<aion::HostedEffectChainHost> hostedEffect; // Bounded effect host slots; audio begins/renders/ends.
    aion::PluginLibraryState pluginLibrary; // Message-owned verified plugin library; never on audio callback.
    juce::String pluginLibraryStatus; // Last message-owned library/scan/load feedback; never audio.
    // Persistent user plugin scan folders (application settings beside the
    // recent-project metadata, never audio). Multiple recursive VST3/LV2 roots.
    std::vector<juce::String> pluginScanFolders;
    mutable std::atomic<int> pluginScanFolderFailureInjection{0};
    juce::File pluginScanFoldersFile() const;
    bool loadPluginScanFolders();
    bool savePluginScanFolders(juce::String& error) const;
    struct PluginScanJob {
        std::thread thread;
        std::atomic<bool> cancel{false};
        std::atomic<bool> finished{false};
        std::mutex mutex;
        juce::Array<juce::var> plugins;
        bool truncated=false,cancelled=false;
        juce::String error,status;
        std::uint64_t serial=0;
    };
    std::unique_ptr<PluginScanJob> pluginScanJob;
    juce::Array<juce::var> pluginScanLastResults;
    bool pluginScanLastTruncated=false,pluginScanActive=false;
    juce::String pluginScanLastError,pluginScanStatus{"Idle"};
    std::uint64_t pluginScanSerial=0,pluginScanCompletedSerial=0;
    std::shared_ptr<std::atomic<bool>> pluginScanChooserAlive=std::make_shared<std::atomic<bool>>(true);
    std::unique_ptr<juce::FileChooser> pluginScanChooser;
    bool pluginScanChooserOpen=false;
    juce::String pluginScanChooserStatus;
    void servicePluginScan();
    void stopPluginScanThread();
    juce::var pluginScanStateValue() const;
    bool startPluginScan(const juce::StringArray& paths);
    bool addPluginScanFolder(const juce::String& path,juce::String& error);
    bool removePluginScanFolder(const juce::String& path,juce::String& error);
    static juce::String pluginScanFolderKey(const juce::String& path);
    juce::var hostedInstrumentSnapshot(bool includeState);
    juce::var hostedEffectSnapshot(bool includeState);
    juce::var hostedEffectChainSnapshot(bool includeState);
    int hostedEffectChainReportedLatencyLocked() const noexcept;
    int hostedStageReportedLatencyLocked(const HostedChainStage& stage) const noexcept;
    bool hostedCombinedLatencyWithinBoundLocked(int instrumentLatency) const noexcept;
    juce::var pluginLibrarySnapshot();
    bool hostedEffectRequest(const juce::var&,juce::DynamicObject&);
    bool loadHostedEffectLocked(const aion::HostedPluginIdentity&,const std::vector<std::uint8_t>&,
        bool applyState,bool bypass,juce::String&);
    bool unloadHostedEffectLocked(juce::String& error);
    HostedPlacementRecord* findHostedPlacementLocked(std::uint64_t placementId) noexcept;
    const HostedPlacementRecord* findHostedPlacementLocked(std::uint64_t placementId) const noexcept;
    HostedPlacementRecord* hostedLegacyPlacementLocked() noexcept;
    juce::String inputChainOrderTextLocked() const;
    juce::Array<juce::var> hostedEffectsArrayLocked(bool includeState=false);
    juce::var hostedEffectChainSnapshotLocked(bool includeState=false);
    juce::var mixerSnapshotValueLocked(bool available);
    aion::HostedEffectChainState hostedChainStateLocked() const;
    std::uint64_t nextHostedChainEpochLocked() noexcept;
    bool prepareHostedChainRestore(const aion::HostedEffectChainState& saved,bool legacyMode,
        double sampleRate,HostedChainStage& stage,juce::String& error) const;
    bool stageInputChainOrderLocked(const std::string& order,
        const std::vector<aion::InputChainBinding>* bindings,aion::MixerSettings& next,
        HostedChainStage& stage,juce::String& error);
    bool stagePreservingNativeOrderLocked(const std::string& order,aion::MixerSettings& next,
        HostedChainStage& stage,juce::String& error);
    bool stageFullInputPresetLocked(const aion::InputFxPreset& preset,aion::MixerSettings& next,
        HostedChainStage& stage,juce::String& error);
    bool stageFactoryInputPresetLocked(const aion::InputFxChain& chain,aion::MixerSettings& next,
        HostedChainStage& stage,juce::String& error);
    bool commitHostedChainStageLocked(HostedChainStage& stage,aion::MixerSettings next,
        juce::String& error);
    void saveHostedEffect(juce::ValueTree&);
    static bool readHostedEffect(const juce::ValueTree&,aion::HostedEffectState&,juce::String&);
    static bool readHostedEffectChain(const juce::ValueTree&,aion::HostedEffectChainState&,juce::String&);
    bool hostedInstrumentRequest(const juce::var&,juce::DynamicObject&);
    bool pluginLibraryRequest(const juce::var&,juce::DynamicObject&);
    bool hostedInstrumentEnvelope(const juce::var&,juce::String&);
    void savePluginLibrary(juce::ValueTree&);
    static bool readPluginLibrary(const juce::ValueTree&,aion::PluginLibraryState&,juce::String&);
    bool effectiveInputAvailable();
    bool applyHostedInstrumentState(const aion::HostedInstrumentState& next,aion::MixerSettings nextMixer,
        bool updateMixer,std::unique_ptr<aion::HostedRuntime> runtime,juce::String& error);
    void serviceHostedInstrument() noexcept;
    void recaptureHostedInstrumentForSave();
    void saveHostedInstrument(juce::ValueTree&);
    static bool readHostedInstrument(const juce::ValueTree&,aion::HostedInstrumentState&,juce::String&);
    std::atomic<bool> vst3ProgramOverflow{false}; // Bounded wrapper input failed; reject its whole next callback.
    std::atomic<bool> midiInputReady{false}; // Device queries stay off processBlock.
    std::array<aion::MidiEvent,256> midiEvents{};
    std::optional<aion::MidiLearnResult> pendingMidiLearn;
    juce::String midiStatus;
    juce::String audioConfigStatus{"Audio device configuration ready"};
    juce::StringArray previousMidiDevices;
    double nextMidiDeviceCheck=0,midiLearnDeadline=0;
    juce::MidiDeviceListConnection midiDeviceChanges;
    bool midiDeviceWatchRequested=false; // Message-thread routing diagnostics, not hardware availability.
    bool updateMidi(aion::MidiSettings,const aion::MixerSettings* mixer=nullptr);
    void serviceMidi();
    void timerCallback() override;
    ExportDestination exportDestination; // Optional host-supplied file picker, never exposed through IPC.
    std::shared_ptr<int> exportLifetime=std::make_shared<int>(0);
    std::unique_ptr<juce::FileChooser> exportChooser;
    juce::ThreadPool exportWriter{1};
    std::shared_ptr<std::atomic<int>> exportWriteResult=std::make_shared<std::atomic<int>>(0);
    // Post-publication drone pair backup cleanup warning; written before the
    // terminal write result release and consumed by the message owner.
    std::shared_ptr<juce::String> exportWriteWarning=std::make_shared<juce::String>();
    std::atomic<int> droneExportFailureInjection{0};
    std::atomic<int> loopExportFailureInjection{0};
    bool exportBusy=false,exportEncoding=false,exportAbandoned=false;
    enum class WavExportOwner : std::uint8_t {none,loopClip,drone};
    WavExportOwner exportOwner=WavExportOwner::none;
    // Worker-owned drone dry/wet render. The job is shared with the worker and
    // dropped by the message owner on cancel/generation change; only the worker
    // renders, only the message owner opens choosers or mutates export state.
    struct DroneExportJob {
        std::atomic<int> state{0}; // 0 preparing, 1 ready, 2 failed, 3 cancelled.
        std::string error;
        std::vector<std::uint8_t> dryBytes,wetBytes;
        double sampleRate=0;
        std::uint64_t frames=0;
        std::uint32_t generation=0;
        int droneId=-1;
        bool freeze=false;
        aion::DroneSpectralFreeze::CaptureControl freezeControl{};
        std::vector<float> freezeLeft,freezeRight;
    };
    juce::ThreadPool droneExportWriter{1};
    std::shared_ptr<DroneExportJob> droneExportJob;
    std::shared_ptr<std::atomic<bool>> droneExportCancel;
    bool droneExportPreparing=false;
    juce::String exportDryPath,exportWetPath;
    // Spectral freeze integration for DroneId 0: message-owned model/fence and
    // one bounded pending handoff; audio renders it through the regular bus.
    struct DroneFreezeModel {
        bool active=false;
        bool originalPitch=true;
        unsigned scale=0;
        double midiNote=60.0;
        unsigned morphMs=0;
        unsigned sourceKind=0; // 0 loop, 1 sampler
        unsigned sourceTrack=0;
        std::uint64_t regionStart=0;
        std::uint64_t sourceRevision=0, sourceClearEpoch=0;
        double captureRate=48000.0;
        bool mono=false;
        std::vector<float> left, right;
        bool operator==(const DroneFreezeModel&) const = default;
    };
    struct PendingDroneFreeze {
        bool restore=false;
        bool waitingLoopResult=false;
        bool pinQueued=false;
        std::uint32_t loopRequestId=0;
        std::uint64_t fenceSerial=0; // Also the exact pin outcome token.
        aion::DroneSpectralFreeze::SourceIdentity identity{};
        aion::DroneSpectralFreeze::CaptureControl control{};
        DroneFreezeModel desired{};
    };
    std::unique_ptr<PendingDroneFreeze> droneFreezePending;
    std::uint64_t droneFreezeFenceSerial=0;
    std::uint64_t droneFreezeProjectEpoch=1;
    bool droneFreezeFenceValid=false;
    bool droneFreezeFenceDetached=false;
    aion::DroneSpectralFreeze::SourceIdentity droneFreezeFenceIdentity{};
    std::uint64_t droneFreezeRequestCounter=0;
    juce::String droneFreezeError;
    bool droneFreezeRestoreAwaitingPrepare=false;
    juce::ThreadPool droneFreezeWorker{1};
    std::atomic<bool> droneFreezeWorkerQueued{false};
    std::atomic<bool> droneFreezeWorkerStopping{false};
    std::atomic<bool> droneFreezeManualWorkerForTest{false};
    std::function<void()> droneFreezeAfterPinHookForTest;
    void serviceDroneFreezeLocked();
    void refreshDroneFreezeFenceLocked();
    bool computeDroneFreezeSourceIdentity(unsigned,unsigned,
        aion::DroneSpectralFreeze::SourceIdentity&);
    void kickDroneFreezeWorker();
    void runDroneFreezeWorkerJob();
    void cancelDroneFreezePendingLocked();
    void scheduleDroneFreezeRestoreLocked();
    void afterDroneSessionRestoreLocked();
    void prepareDroneFreezeForPrepareLocked(double sampleRate);
    bool startDroneFreezeLocked(const juce::var&,juce::DynamicObject&);
    bool stopDroneFreezeLocked(juce::DynamicObject&,bool clearModel);
    void droneFreezeStatusValue(juce::DynamicObject&);
    static void saveDroneFreeze(juce::ValueTree&,const DroneFreezeModel&);
    static bool readDroneFreeze(const juce::ValueTree&,DroneFreezeModel&);
    void serviceWavExport();
    void runDroneExportJob(std::shared_ptr<DroneExportJob>,aion::DroneRenderSettings,
                           unsigned,double,double,std::shared_ptr<std::atomic<bool>>);
    // Minimal REAPER project export. Admission and the RPP formatter are
    // message-owned; immutable WAV bytes and text are published by the existing
    // export writer. No audio callback, session state or GUI panel is involved,
    // and a refused request leaves every destination untouched. The single-loop
    // and complete-performance forms share admission helpers, completion
    // validation, destination refusal and the writer receipt.
    struct ReaperExportWriteResult {
        std::atomic<int> status{0}; // 0 pending, 1 saved, 2 failed, 3 cancelled
        std::atomic<bool> cancel{false};
        juce::String error;
        // Optional post-publication backup cleanup warning, written before the
        // terminal status release so the message owner sees it with saved status.
        juce::String cleanupWarning;
    };
    enum class ReaperExportMode : std::uint8_t {singleLoop,performance,masterPerformance};
    struct ReaperMasterSourceOutput {
        juce::File source;
        bool loopStem=false, droneStem=false, samplerStem=false, dryTap=true;
        unsigned trackId=0;
    };
    struct ReaperMasterTrack {
        juce::File source, media, temp;
        juce::String label;
        std::uint64_t expectedBytes=0;
    };
    struct ReaperPerformanceTrack {
        unsigned track=0;
        juce::String name;
        std::uint64_t waveformId=0,lengthFrames=0,offsetFrames=0;
        float volume=1,pan=5;
        bool muted=false;
        bool solo=false;
        juce::File mediaFile,tempFile;
    };
    void serviceReaperExport();
    void serviceReaperPerformanceExport();
    void serviceReaperMasterExport();
    void scheduleReaperPerformanceProjectWrite();
    bool validateReaperPerformanceCompletion(juce::String& error);
    bool collectReaperMasterTake(std::vector<ReaperMasterSourceOutput>& outputs,
        double& rate, std::uint64_t& frames, juce::String& error);
    bool reaperMasterPreflight(std::uint32_t generation, double& bpm, double& rate,
        std::uint64_t& frames, std::vector<ReaperMasterSourceOutput>& outputs,
        juce::String& error);
    bool admitReaperMasterExport(const juce::File& requested, std::uint32_t generation,
        bool overwrite, juce::String& error, juce::DynamicObject& result);
    bool beginReaperMasterChooser(const juce::var& generation, bool overwrite,
        juce::String& error, juce::DynamicObject& result);
    void clearReaperMasterState();
    // Complete-performance admission is shared by the existing path-taking IPC
    // and the native .rpp chooser. The preflight validates the exact live session
    // before a dialog opens and again when its destination arrives.
    bool reaperPerformancePreflight(std::uint32_t generation,
        std::array<juce::String,aion::LoopBank::trackCount>& names,
        std::array<aion::LoopView,aion::LoopBank::trackCount>& loops,
        std::vector<unsigned>& included,double& bpm,double& rate,juce::String& error);
    bool admitReaperPerformanceExport(const juce::File& requested,std::uint32_t generation,
        juce::String& error,juce::DynamicObject& result);
    bool beginReaperPerformanceChooser(const juce::var& generation,juce::String& error,
        juce::DynamicObject& result);
    bool launchReaperPerformanceChooser(std::uint64_t token,const juce::String& suggestedName,
        juce::String& error);
    void completeReaperPerformanceChooser(std::uint64_t token,const juce::File& selected);
    void failReaperExport(const juce::String& why);
    void clearReaperPerformanceState();
    static bool reaperDestinationsAvailable(const juce::File& project,
        const std::vector<juce::File>& media, juce::String& error);
    using ReaperExportDestination = std::function<void(const juce::String&,std::function<void(juce::File)>)>;
    ReaperExportDestination reaperExportDestination; // Optional host/test picker, never exposed through IPC.
    std::shared_ptr<int> reaperExportLifetime=std::make_shared<int>(0);
    std::unique_ptr<juce::FileChooser> reaperExportChooser;
    std::uint64_t reaperExportChooserToken=0;
    std::uint32_t reaperExportChooserGeneration=0;
    bool reaperExportChooserOpen=false;
    std::shared_ptr<ReaperExportWriteResult> reaperExportWrite;
    juce::File reaperExportProject,reaperExportMedia;
    juce::String reaperExportState{"idle"},reaperExportStatus,reaperExportProjectPath,reaperExportMediaPath;
    juce::String reaperExportName;
    ReaperExportMode reaperExportMode=ReaperExportMode::singleLoop;
    ReaperExportMode reaperExportChooserMode=ReaperExportMode::performance;
    bool reaperExportChooserOverwrite=false;
    std::vector<ReaperPerformanceTrack> reaperPerformanceTracks;
    juce::StringArray reaperExportMediaPaths;
    std::size_t reaperPerformanceNext=0;
    bool reaperPerformanceAwaitingWrite=false,reaperPerformancePendingExport=false;
    std::string reaperPerformanceProjectText;
    int reaperPerformanceFailureInjection=0;
    std::vector<ReaperMasterTrack> reaperMasterTracks;
    bool reaperMasterOverwrite=false;
    std::string reaperMasterProjectText;
    int reaperMasterFailureInjection=0;
    double reaperMasterSampleRate=0;
    std::uint64_t reaperMasterFrames=0;
    std::uint64_t reaperExportRequest=0;
    std::uint64_t reaperExportWaveform=0;
    std::uint32_t reaperExportGeneration=0;
    unsigned reaperExportTrack=0;
    double reaperExportBpm=0,reaperExportRate=0;
    std::uint64_t reaperExportLengthFrames=0,reaperExportOffsetFrames=0;
    bool reaperExportBusy=false;
    aion::WavExport reaperExportOutput;
    bool reaperExportOutputPending=false;
    std::atomic<bool> reaperExportPauseForTest{false},reaperExportCompletionReached{false};
    std::atomic<bool> reaperMasterWritePauseForTest{false},reaperMasterWriteReachedForTest{false};
    std::atomic<int> reaperExportFailureInjection{0};
    // D2b28 native project save-only archive. The destination chooser and
    // admission fence are message-owned; snapshot encode/ZIP/write run on one
    // bounded worker. The audio callback only pins immutable clip leases and
    // copies fixed metadata through the accepted S0 snapshot path.
    using ProjectSaveDestination = std::function<void(const juce::String&,bool,std::function<void(juce::File)>)>;
    ProjectSaveDestination projectSaveDestination; // Optional host/test picker, never exposed through IPC.
    static const char* projectSaveStateName(ProjectSaveState) noexcept;
    static bool projectSaveAvailable(ProjectSaveState) noexcept;
    std::shared_ptr<ProjectSaveJob> projectSaveJob;
    std::shared_ptr<int> projectSaveLifetime=std::make_shared<int>(0);
    std::unique_ptr<juce::FileChooser> projectSaveChooser;
    juce::ThreadPool projectWriter{1};
    ProjectSaveState projectSaveState=ProjectSaveState::idle;
    juce::String projectSaveStatus,projectSaveChooserName;
    // Message-owned project-name metadata. All admission/adoption/publication is
    // on the message thread; no audio callback or state block is involved.
    juce::String projectName;
    std::uint64_t projectNameRevision=0;
    bool projectSaveChooserNameExplicit=false;
    std::uint64_t projectSaveChooserNameRevision=0; // Owner revision pinned with the chooser name.
    std::uint32_t projectSaveRequest=0,projectSaveGeneration=0,projectSaveChooserToken=0;
    std::uint64_t projectSaveSequence=0;
    // D2b35 ordered by admitted intent identity, shared by save and open, so an
    // older asynchronous completion can never overwrite a newer accepted choice.
    std::uint64_t projectRecentIntent=0,projectRecentAcceptedIntent=0;
    // Last explicit forget outcome, published in the ordinary project snapshot.
    bool projectReopenForgetSucceeded=false;
    juce::String projectReopenForgetStatus;
    bool projectSaveChooserOpen=false,projectSaveCancelRequested=false;
    std::uint32_t projectSaveChooserGeneration=0;
    std::atomic<int> projectSaveFailureInjection{0};
    std::atomic<bool> projectSaveHoldForTest{false},projectSaveHoldReached{false};
    std::atomic<bool> projectSaveCommitHold{false},projectSavePublicationHold{false};
    std::atomic<bool> projectSaveValidationPause{false},projectSaveValidationReached{false};
    // D2b29 read-only inspect state. The reader runs on one owned background
    // thread; the message thread only admits/cancels and publishes its terminal
    // summary. No file bytes, strings or validation ever reach the audio callback.
    static const char* projectInspectStateName(ProjectInspectState) noexcept;
    static bool projectInspectAvailable(ProjectInspectState) noexcept;
    std::shared_ptr<ProjectInspectJob> projectInspectJob;
    juce::ThreadPool projectReader{1};
    ProjectInspectState projectInspectState=ProjectInspectState::idle;
    juce::String projectInspectStatus,projectInspectPath;
    juce::var projectInspectSummary;
    std::uint32_t projectInspectRequest=0;
    std::atomic<bool> projectInspectCancelRequested{false};
    std::atomic<int> projectInspectFailureInjection{0};
    std::atomic<bool> projectInspectHoldForTest{false},projectInspectHoldReached{false};
    // D2b31 open state. The reader job is the same bounded type as inspect; only
    // one of inspect/open may own projectReader. All staged PCM/state remain on
    // that job until the message owner consumes the terminal result.
    static const char* projectOpenStateName(ProjectOpenState) noexcept;
    static bool projectOpenAvailable(ProjectOpenState) noexcept;
    std::shared_ptr<ProjectInspectJob> projectOpenJob;
    ProjectOpenState projectOpenState=ProjectOpenState::idle;
    juce::String projectOpenStatus,projectOpenPath;
    std::uint32_t projectOpenRequest=0,projectOpenGeneration=0,projectOpenChooserToken=0;
    double projectOpenRate=0,projectOpenDeadline=0;
    std::uint64_t projectOpenCancellation=0,projectOpenSequence=0;
    std::atomic<bool> projectOpenCancelRequested{false};
    // D2b31-1 detached staging and one deferred effects/Arp bank. No live
    // APVTS/MIDI/FX/name mutation happens before the core install is accepted.
    std::unique_ptr<ProjectOpenStaged> projectOpenStaged;
    std::unique_ptr<aion::HostedRuntime> projectOpenHostedRuntime;
    HostedChainStage projectOpenHostedEffectStage;
    std::uint64_t projectOpenHostedEffectEpoch=0;
    bool projectOpenHostedEffectPublished=false;
    bool projectOpenHostedEffectCommitted=false;
    std::uint32_t projectOpenBankRequest=0;
    bool projectOpenBankSubmitted=false,projectOpenBankDrain=false;
    bool projectOpenInstalled=false;
    bool projectOpenMessageAdopted=false;
    aion::LoopBank::ProjectOpenResult projectOpenInstalledResult{};
    struct ProjectOpenControl {
        float volume=1,feedback=0.8f,pan=5,playbackRate=1;
        double startDelay=0,originalBpm=0;
        bool muted=false,reverse=false,dynamicRecorded=false;
    };
    // D2b33: one coherent message+audio witness of the session being replaced.
    // It fixes names, APVTS/owner settings and every stored-take identity so a
    // chooser/confirmation only ever authorizes this exact session. The witness
    // is captured with the existing bounded view/state APIs; no new audio read.
    struct ProjectOpenWitness {
        juce::MemoryBlock state;
        aion::EngineView view{};
        std::array<std::uint64_t,aion::LoopBank::trackCount> nameSerials{};
        juce::String projectName;
        std::uint64_t projectNameRevision=0;
        std::uint32_t generation=0;
        double sampleRate=0;
        std::uint64_t cancellation=0;
    };
    std::array<aion::LoopBank::ProjectOpenPin,aion::LoopBank::trackCount> projectOpenPins{};
    std::array<ProjectOpenControl,aion::LoopBank::trackCount> projectOpenAdmissionControls{};
    juce::MemoryBlock projectOpenAdmissionState;
    std::array<std::uint64_t,aion::LoopBank::trackCount> projectOpenAdmissionNameSerials{};
    std::array<std::uint64_t,aion::LoopBank::trackCount> projectOpenAdmissionClearEpochs{};
    std::array<std::uint64_t,aion::LoopBank::trackCount> projectOpenAdmissionArpRevisions{};
    std::array<std::uint64_t,aion::LoopBank::trackCount> projectOpenAdmissionDelayRevisions{};
    std::array<std::uint64_t,aion::LoopBank::trackCount> projectOpenAdmissionReverbRevisions{};
    std::array<std::uint64_t,aion::LoopBank::trackCount> projectOpenAdmissionDuskRevisions{};
    std::array<std::uint64_t,aion::LoopBank::trackCount> projectOpenAdmissionZigZRevisions{};
    std::array<std::uint64_t,aion::LoopBank::trackCount> projectOpenAdmissionGrizRevisions{};
    std::array<std::uint64_t,aion::LoopBank::trackCount> projectOpenAdmissionFxSerials{};
    ProjectOpenWitness projectOpenAdmissionWitness;
    ProjectOpenWitness projectOpenChooserWitness;
    bool projectOpenChooserWitnessActive=false;
    bool projectOpenChooserReplace=false;
    bool projectOpenReplace=false;
    bool projectOpenNeedsConfirmation=false;
    bool projectOpenGui=false;
    // Once the install is submitted, mutation commands are explicitly refused
    // until the transaction is terminal. This is the well-defined commit
    // boundary that prevents an accepted edit from being erased by adoption.
    // Atomic because a host may call setStateInformation from another thread.
    std::atomic<bool> projectOpenCommitFence{false};
    // Normalized APVTS values captured at submission. If a host/automation edit
    // changes one after the audio boundary, adoption keeps the newer value.
    std::vector<float> projectOpenCommitParameterNormalized;
    // D2b33-2: priority barriers (STOP ALL/DEL/DEL ALL) remain available while a
    // replacement owns the commit boundary. A fixed bound keeps all ownership on
    // the message thread; nothing here is touched by the audio callback. A clear
    // accepted before the audio install is executed after the pending install is
    // cancelled; one accepted after the install waits for message adoption so the
    // archived names/settings cannot revive over the newer clear.
    struct ProjectOpenBarrier {
        aion::LoopAction action=aion::LoopAction::stopAll;
        std::uint32_t track=0;
        std::uint32_t requestId=0;
        std::uint32_t generation=0;
        float value=0;
        bool afterAdoption=false;
        // D2b33-5: an acknowledged clear stays owned until audio reports that
        // this exact request was applied and message reconciliation has consumed
        // that view. A generic clear-epoch advance, FIFO admission, unrelated or
        // MIDI clear, saturated telemetry or a later panic is not proof.
        bool dispatched=false;
    };
    static constexpr std::size_t projectOpenBarrierCapacity=64;
    std::array<ProjectOpenBarrier,projectOpenBarrierCapacity> projectOpenBarriers{};
    std::size_t projectOpenBarrierCount=0;
    std::function<void()> projectOpenBarrierDispatchHook; // Message-only deterministic audio interleave seam.
    std::function<void()> trackerLoadDispatchHook; // Message-only deterministic audio interleave seam.
    bool dispatchLoopBarrier(aion::LoopAction,std::uint32_t,std::uint32_t,std::uint32_t,float,bool preserveTracker=false);
    bool dispatchAndOwnProjectOpenBarrier(ProjectOpenBarrier);
    bool queueProjectOpenBarrier(const ProjectOpenBarrier&);
    bool flushProjectOpenBarriers(bool includeAfterAdoption);
    bool projectOpenBarrierAppliedLocked(const ProjectOpenBarrier&) const noexcept;
    void retireAcknowledgedProjectOpenBarriersLocked();
    void serviceProjectOpenBarrierReceipts();
    void serviceProjectOpenBarriers();
    bool hasPendingProjectOpenBarriers() const noexcept {return projectOpenBarrierCount!=0;}
    void cancelProjectOpenForBarrier();
    std::atomic<bool> projectOpenWitnessFailureInjection{false};
    using ProjectOpenDestination=std::function<void(const juce::String&,std::function<void(juce::File)>)>;
    ProjectOpenDestination projectOpenDestination; // Optional host/test picker, never exposed through IPC.
    std::unique_ptr<juce::FileChooser> projectOpenChooser;
    std::shared_ptr<int> projectOpenLifetime=std::make_shared<int>(0);
    std::atomic<int> projectOpenFailureInjection{0};
    std::atomic<bool> projectOpenHoldForTest{false},projectOpenHoldReached{false};
    std::atomic<int> projectOpenStageHold{0},projectOpenStageReached{0};
    void publishProjectStatus(juce::DynamicObject&);
    bool admitProjectInspect(const juce::File&,juce::DynamicObject&);
    void serviceProjectInspect();
    void finishProjectInspect(ProjectInspectState,const juce::String&);
    bool admitProjectOpen(const juce::File&,juce::DynamicObject&,bool replace,bool fromChooser);
    unsigned beginProjectOpenChooser(bool replace);
    void launchProjectOpenChooser(unsigned token);
    void completeProjectOpenChooser(unsigned token,const juce::File&);
    bool projectOpenPendingReason(juce::String&,bool ignoreCurrentOpen=false,bool replace=false);
    bool captureProjectOpenWitness(ProjectOpenWitness&);
    static bool projectOpenWitnessesMatch(const ProjectOpenWitness&,const ProjectOpenWitness&,juce::String&);
    static bool projectOpenSessionEmpty(const aion::EngineView&) noexcept;
    void serviceProjectOpen();
    void serviceProjectOpenConfirming();
    void finishProjectOpen(ProjectOpenState,const juce::String&);
    void abortProjectOpen(const juce::String&);
    void noteProjectOpenEdit() noexcept {engine.noteProjectOpenEdit();}
    static bool projectOpenReadOnlyRequest(const juce::String& operation,const juce::String& action);
    bool projectOpenRevisionEditRequest(const juce::String& operation,const juce::String& action,const juce::var& request);
    bool adoptProjectOpenMessageState();
    bool submitProjectOpenEffects();
    void drainProjectOpenBank();
    bool projectOpenEffectsSettled() const noexcept;
    bool parseProjectStateBlock(const void*,int,ProjectOpenStaged*,juce::String&);
    static void runProjectInspectWorker(AionProcessor*,std::shared_ptr<ProjectInspectJob>) noexcept;
    bool projectRequest(const juce::var&,juce::DynamicObject&);
    static bool validProjectName(const juce::String&,juce::String&);
    bool admitProjectSave(const juce::File&,bool overwriteAuthorized,const juce::String& projectName,
                          bool projectNameExplicit,std::uint64_t projectNameRevision,
                          juce::DynamicObject&);
    unsigned beginProjectSaveChooser(const juce::String& suggestedName,bool projectNameExplicit);
    void launchProjectSaveChooser(unsigned token,const juce::String& suggestedName);
    void completeProjectSaveChooser(unsigned token,const juce::File& selected);
    void serviceProjectSave();
    void finishProjectSave(ProjectSaveState,const juce::String&);
    bool projectSavePendingReason(juce::String&);
    bool captureProjectMessageState(juce::MemoryBlock&,std::array<juce::String,aion::LoopBank::trackCount>&,
                                    std::array<std::uint64_t,aion::LoopBank::trackCount>&);
    bool validateProjectSnapshot(const ProjectSaveJob&,juce::String&);
    bool rememberProjectRecent(const juce::File&,std::uint64_t intent);
    static void runProjectSaveWorker(std::shared_ptr<ProjectSaveJob>) noexcept;
    std::array<ProjectSaveJob*,2> projectSaveJobs() noexcept {
        return {projectSaveJob.get(),projectAutosaveJob.get()};
    }
    void noteProjectAutosaveDirty() noexcept;
    // Foreground SAVE/INSPECT/OPEN cancels an in-flight background recovery and
    // takes the project transaction boundary. An admitted SAVE may wait for the
    // cancellation to settle before requesting its snapshot. Message thread only.
    void yieldProjectAutosaveForForeground();
    void serviceProjectAutosave();
    bool projectAutosaveSessionSettled();
    void serviceProjectRecoveryInspection();
    bool validateProjectArchiveFile(const juce::File&,juce::String&);
    void finishProjectAutosave(ProjectAutosaveState,const juce::String&);
    std::shared_ptr<ProjectSaveJob> projectAutosaveJob;
    ProjectAutosaveState projectAutosaveState=ProjectAutosaveState::idle;
    juce::String projectAutosaveStatus;
    std::uint32_t projectAutosaveRequest=0;
    // Autosave dirtiness is message-owned: accepted GUI/CLI durable edits, MIDI
    // binding changes, project names and successful opens bump this revision.
    // Audio/MIDI-only performance changes (a MIDI-owned record/finalize, CC
    // mixer moves) are deliberately not observed here: they never allocate or
    // scan PCM on audio and are captured by the next explicit SAVE, open or
    // message-owned edit. The exclusion is asserted by the processor tests.
    std::uint64_t projectAutosaveEditRevision=0,projectAutosavePublishedRevision=0;
    std::uint64_t projectAutosaveAttemptRevision=0;
    double projectAutosaveNotBefore=0,projectRecoveryNextCheck=0;
    int projectAutosaveDebounceMs=30000,projectAutosaveRetryDelayMs=1000;
    unsigned projectAutosaveAttempts=0,projectAutosaveDeferred=0;
    juce::File projectRecoveryFile;
    bool projectRecoveryAvailable=false;
    juce::String projectRecoveryDisplayName,projectRecoveryCreatedUtc,projectRecoveryStatus;
    std::uint64_t projectRecoveryBytes=0;
    std::shared_ptr<ProjectInspectJob> projectRecoveryCheck;
    std::uint32_t projectRecoveryCheckRequest=0;
    bool projectRecoveryCheckReading=false;
    bool projectOpenRecovery=false;
    bool clipFloatBusy=false; // Test-only exact float reference request ownership.
    unsigned clipFloatTrack=0;
    std::uint32_t clipFloatGeneration=0;
    std::uint64_t clipFloatWaveform=0;
    std::uint32_t exportGeneration=0;
    std::uint64_t exportSequence=0;
    juce::String exportFilename,exportStatus;
    // Explicit RECORD MASTER: one native take writes the performed master plus
    // input 0 DRY/WET stems (EXP INPUT) and DRY/WET stems for each audible
    // committed loop track and active committed drone track selected at
    // admission (EXP ALL loop/drone slices). Admission opens temporary siblings
    // of the chosen destination and derived stem names; the audio owner
    // publishes exact start/stop frames and the message timer drains bounded
    // prepared frames to streaming float32 writers. Only fully finalized temp
    // files are published as a complete set; failures/cancel publish no partial
    // set.
    enum MasterRecordOutputIndex : std::size_t {masterOutput=0,inputDryOutput=1,inputWetOutput=2};
    struct MasterRecordOutput {
        juce::File target;
        juce::String path;
        std::unique_ptr<juce::TemporaryFile> temp;
        std::unique_ptr<aion::WavFloat32StreamWriter> writer;
        bool loopStem=false;
        bool droneStem=false;
        bool samplerStem=false;
        bool dryTap=true;
        unsigned trackId=0;
    };
    // Metadata of the last successfully finalized local take. It is kept
    // separately from an in-progress candidate so a failed or cancelled new take
    // never destroys the recoverable completed take.
    struct MasterRecordOutputInfo {
        juce::File target;
        juce::String path;
        bool loopStem=false;
        bool droneStem=false;
        bool samplerStem=false;
        bool dryTap=true;
        unsigned trackId=0;
    };
    struct MasterRecordCompletedTake {
        bool valid=false;
        std::vector<MasterRecordOutputInfo> outputs;
        juce::File localDirectory;
        bool limitReached=false;
        std::uint32_t generation=0;
        double captureRate=0;
        std::uint64_t frames=0,startFrame=0;
        aion::LoopTrackMask loopMask=0;
        std::array<unsigned,aion::loopTrackMaskCount> loopTracks{};
        unsigned loopTrackCount=0;
        aion::DroneStemMask droneMask=0;
        std::array<unsigned,aion::droneCapacity> droneTracks{};
        unsigned droneTrackCount=0;
        aion::SamplerStemMask samplerMask=0;
        std::array<unsigned,aion::samplerCapacity> samplerTracks{};
        unsigned samplerTrackCount=0;
        juce::String status;
    };
    // Explicit save/export of the completed local take: copy sources to
    // transactional destination temporaries in bounded message-service chunks.
    struct MasterRecordSaveOutput {
        juce::File source,target;
        juce::String path,label;
        std::unique_ptr<juce::TemporaryFile> temp;
        std::unique_ptr<juce::FileInputStream> input;
        std::unique_ptr<juce::FileOutputStream> output;
        std::uint64_t totalBytes=0,copiedBytes=0;
    };
    MasterRecordState masterRecordState=MasterRecordState::idle;
    juce::String masterRecordStatus;
    std::vector<MasterRecordOutput> masterRecordOutputs=std::vector<MasterRecordOutput>(3);
    std::unique_ptr<juce::FileChooser> masterRecordChooser;
    std::function<void(const juce::String&,std::function<void(juce::File)>)> masterRecordDestination;
    std::shared_ptr<int> masterRecordLifetime=std::make_shared<int>(0);
    std::uint64_t masterRecordToken=0,masterRecordFrames=0,masterRecordStartFrame=0;
    std::uint32_t masterRecordGeneration=0;
    std::atomic<std::uint32_t> masterRecordChooserToken{0};
    bool masterRecordChooserOpen=false,masterRecordAudioStopped=false,masterRecordLimitReached=false;
    bool masterRecordCancelRequested=false,masterRecordOverwrite=false,masterRecordStemOverwrite=false;
    // Unique local take storage for immediate GUI recording. Destination choice
    // is deferred to the explicit save/export transaction.
    juce::File masterRecordLocalStorageOverride,masterRecordLocalDirectory;
    bool masterRecordLocalTake=false,masterRecordLocalFinalized=false;
    MasterRecordCompletedTake masterRecordCompletedLocalTake;
    bool masterRecordChooserForSave=false;
    bool masterRecordSaving=false,masterRecordSaveOverwrite=false,masterRecordSaveStemOverwrite=false;
    std::vector<MasterRecordSaveOutput> masterRecordSaveOutputs;
    std::size_t masterRecordSaveIndex=0;
    std::vector<char> masterRecordSaveBuffer;
    std::uint32_t masterRecordSaveId=0;
    int masterRecordSaveOutcome=0; // 0 idle, 1 saving, 2 saved, 3 failed, 4 cancelled.
    std::atomic<int> masterRecordSaveFailureInjection{0};
    double masterRecordCaptureRate=0;
    juce::String masterRecordExportPath;
    juce::Array<juce::var> masterRecordExportStems;
    std::vector<std::vector<float>> masterRecordChunkLeft=std::vector<std::vector<float>>(3);
    std::vector<std::vector<float>> masterRecordChunkRight=std::vector<std::vector<float>>(3);
    aion::LoopTrackMask masterRecordLoopMask=0;
    std::array<unsigned,aion::loopTrackMaskCount> masterRecordLoopTracks{};
    unsigned masterRecordLoopTrackCount=0;
    aion::DroneStemMask masterRecordDroneMask=0;
    std::array<unsigned,aion::droneCapacity> masterRecordDroneTracks{};
    unsigned masterRecordDroneTrackCount=0;
    aion::SamplerStemMask masterRecordSamplerMask=0;
    std::array<unsigned,aion::samplerCapacity> masterRecordSamplerTracks{};
    unsigned masterRecordSamplerTrackCount=0;
    std::atomic<int> masterRecordFailureInjection{0};
    // Device release/prepare may run on the audio/host thread. They publish only
    // lock-free terminal requests; the message timer owns chooser/file cleanup.
    std::atomic<bool> masterRecordReleaseRequested{false};
    std::atomic<bool> masterRecordPrepareRequested{false};
    void serviceMasterRecord();
    juce::Array<juce::var> masterRecordStemSnapshot() const;
    void appendMasterRecordStem(juce::Array<juce::var>& stems,const MasterRecordOutput& output,
        std::size_t index,const juce::String& path) const;
    juce::File masterRecordLocalStorageRoot() const;
    void discardMasterRecordOutputs() noexcept;
    void clearMasterRecordOutputMetadata() noexcept;
    void storeCompletedLocalTake();
    void restoreCompletedLocalTake(const juce::String& status);
    void rejectMasterRecordAdmission(const juce::String& error);
    void failMasterRecordSaveAdmission(const juce::String& error);
    bool ensureCompletedLocalTakeActive();
    bool beginMasterRecordChooser(std::uint32_t generation,juce::String& error);
    bool beginMasterRecordLocal(std::uint32_t generation,juce::String& error);
    bool beginMasterRecordSaveChooser(juce::String& error);
    void launchMasterRecordChooser(std::uint32_t generation);
    void completeMasterRecordChooser(std::uint32_t chooserToken,const juce::File& selected);
    void completeMasterRecordSaveChooser(std::uint32_t chooserToken,const juce::File& selected);
    bool beginMasterRecord(const juce::File& target,bool overwriteAuthorized,bool overwriteStemsAuthorized,
        std::uint32_t generation,juce::String& error);
    bool beginMasterRecordSave(const juce::File& destination,bool overwriteMasterAuthorized,
        bool overwriteStemsAuthorized,juce::String& error);
    void serviceMasterRecordSave();
    void publishMasterRecordSave();
    void failMasterRecordSave(const juce::String& status);
    void cancelMasterRecordSave();
    bool stopMasterRecord(juce::String& error);
    void cancelMasterRecord(bool userCancel);
    void abortMasterRecord(const juce::String& status,bool userCancel=false);
    bool drainMasterRecordWriter();
    void finishMasterRecordWriter();
    // D2b20 WAV import. The chooser and admission are message-owned. Bounded
    // file reading/decoding/allocation run on one owned worker; completion is
    // revalidated against the immutable admitted generation/rate/epoch before
    // the single Engine admission. Feedback is presentation only.
    std::shared_ptr<int> loadLifetime=std::make_shared<int>(0);
    std::unique_ptr<juce::FileChooser> loadChooser;
    bool loadBusy=false,loadChooserOpen=false;
    std::uint32_t loadChooserToken=0,loadChooserGeneration=0,loadChooserTrack=0,loadRequestCounter=0;
    std::uint64_t loadChooserEpoch=0,loadSequence=0,loadChooserCancellation=0;
    std::uint32_t loadRequest=0,loadGeneration=0,loadTrack=0;
    // Name-intent serial captured when the import was admitted (picker opening or
    // direct CLI/GUI admission). Never recaptured at audio completion.
    std::uint64_t loadNameSerial=0;
    // One bounded intent for an accepted source whose coherent telemetry has not
    // arrived yet. It is consumed only by the matching generation/clear epoch/
    // waveform/length; newer names, clears, reconfigures and replacements retire
    // it instead of renaming another loop.
    struct PendingLoadName {
        bool active=false;
        std::uint32_t request=0,generation=0,track=0,length=0;
        std::uint64_t clearEpoch=0,waveformId=0,nameSerial=0;
        juce::String name;
    };
    PendingLoadName pendingLoadName;
    std::uint64_t loadWaveformId=0;
    std::uint32_t loadLength=0;
    double loadRate=0;
    std::uint8_t loadSourceChannels=2;
    juce::String loadStatus,loadName;
    std::unique_ptr<LoadPreparation> loadPreparation; // Message owner; worker sees a stable raw pointer.
    std::thread loadWorker;
    std::atomic<unsigned> loadWorkerState{0}; // 0 idle, 1 preparing, 2 terminal.
    std::atomic<bool> loadWorkerCancel{false},loadWorkerStale{false};
    std::atomic<bool> loadPauseForTest{false},loadPauseReached{false};
    std::atomic<bool> loadHoldForTest{false},loadHoldReached{false},loadFailAllocationForTest{false};
    juce::String loadPickerPathForTest; // Message-thread-only native test destination.
    bool beginLoadFile(unsigned track,std::uint64_t clearEpoch,std::uint32_t generation,const juce::String& path,
        std::optional<std::uint64_t> pinnedBarrier=std::nullopt,std::optional<std::uint64_t> pinnedNameSerial=std::nullopt);
    unsigned beginLoadChooserInternal(unsigned track,std::uint64_t clearEpoch,std::uint32_t generation,bool launch);
    void launchLoadChooser(unsigned token);
    void completeLoadChooser(unsigned token,const juce::File& selected);
    void runLoadPreparation() noexcept;
    void readLoadPreparation(LoadPreparation& preparation);
    void joinLoadWorker() noexcept;
    void serviceLoadPreparation();
    void serviceLoadResult();
    void serviceLoadNaming();
    // Caller holds midiSettingsMutex. Reconciles clear/reconfigure epochs against
    // the latest message-visible view without recapturing rename authority.
    void reconcileLoopNamesLocked();
    void serviceLoadNameLocked();
    aion::Engine engine{aion::MeterEventScope::acceptedPlayback,aion::QueuedStartMode::messageCallback};
    using MeterOwners=std::array<std::optional<aion::LoopMeterLifecycle>,aion::LoopBank::trackCount>;
    std::unique_ptr<MeterOwners> meterOwners; // Construction heap; owners outlive timers and dispatcher.
    using MeterTimers=std::array<std::optional<aion::LoopMeterCleanupTimer>,aion::LoopBank::trackCount>;
    std::unique_ptr<MeterTimers> meterTimers; // Construction heap; timer objects emplaced by message service.
    std::optional<aion::LoopMeterClearDispatcher> meterDispatcher; // Destroyed before its timer routes.
    std::unique_ptr<aion::LocalCommandServer> cliServer; // Standalone only; message thread, destroyed before Engine.
    MeterServiceStatus meterServiceStatus{};
    bool meterPrepared() const noexcept;
    void serviceMeters(bool deliverQueued=false) noexcept;
    std::atomic<float>* master = nullptr;
    std::atomic<float>* monitor = nullptr;
    std::atomic<float>* autoPlay = nullptr;
    std::atomic<float> *syncMode=nullptr,*syncBpm=nullptr,*syncBars=nullptr,*syncNum=nullptr,*syncDen=nullptr,*countIn=nullptr,*countInAudio=nullptr;
    std::atomic<float> *metroEnabled=nullptr,*metroVolume=nullptr;
    // Message-owner monotonic tap timing. Guarded by midiSettingsMutex and reset
    // by manual BPM edits, prepare/reconfigure and state restore. Never touched by
    // processBlock or the audio callback.
    aion::TapTempo tapTempo;
    void applySyncBpmLocked(double value); // Caller holds midiSettingsMutex.
    std::array<aion::WaveformEvent,aion::LoopBank::trackCount> waveformCache{}; // Message thread only.
    aion::LiveInputEvent latestLiveInput{};
    aion::EngineView latest{}; // Message-thread cached, coherent audio snapshot.
    // Session labels belong to the message thread, never the audio callback.
    std::array<juce::String, aion::LoopBank::trackCount> trackNames{};
    std::array<std::uint64_t, aion::LoopBank::trackCount> nameClearEpochs{};
    std::uint32_t nameGeneration = 0;
    std::uint32_t nextRequest = 0;
    // Non-audio intent/state owner under midiSettingsMutex. The message thread
    // alone publishes commands. A host restore never becomes a second producer.
    using EqBank=std::array<aion::EqSettings,aion::LoopBank::trackCount>;
    EqBank eqSettings{};
    bool eqRestorePending=false;
    std::array<std::uint32_t,aion::LoopBank::trackCount> eqPending{};
    std::array<bool,aion::LoopBank::trackCount> eqClearing{};
    struct EffectsRestore {
        aion::ArpBankResult terminal{};
        aion::DelaySettingsOwner::Bank delays{};
        aion::LoopBank::DelayEpochs delayEpochs{},delayRevisions{};
        aion::ReverbSettingsOwner::Bank reverbs{};
        aion::LoopBank::ReverbEpochs reverbEpochs{},reverbRevisions{};
        std::array<aion::DuskSettings,aion::LoopBank::trackCount> dusks{};
        aion::LoopBank::ArpEpochs duskEpochs{},duskRevisions{};
        bool includesDusks=false;
        std::array<aion::ZigZSettings,aion::LoopBank::trackCount> zigZs{};
        aion::LoopBank::ArpEpochs zigZEpochs{},zigZRevisions{};
        bool includesZigZs=false;
        std::array<aion::GrizSettings,aion::LoopBank::trackCount> grizs{};
        aion::LoopBank::ArpEpochs grizEpochs{},grizRevisions{};
        bool includesGrizs=false;
        std::uint64_t intent=0;
        std::uint32_t request=0,generation=0;
        bool active=false,completed=false;
        bool retainDelayOnFailure=false,retainReverbOnFailure=false,includesReverbs=false;
    } effectsRestore{}; // Non-audio, under midiSettingsMutex; sole message result consumer.
    // Accepted target-scoped FX intent order. Every accepted native FX command
    // (chain/EQ/compressor/drive/D/B/Arp/Dusk/ZigZ/Griz edit or clear) increments
    // its own track's serial on the message thread, before the audio-side effect
    // serial or revision can catch up. A full-preset recipe is only authoritative
    // while its target's serial is unchanged; otherwise a newer accepted edit owns
    // that target and the recipe must never be re-saved or replayed over it.
    std::array<std::uint64_t,aion::LoopBank::trackCount> targetIntentSerials{};
    // Message thread, with midiSettingsMutex held. Never called from processBlock.
    void noteAcceptedTargetIntent(unsigned track) noexcept {
        if(track<aion::LoopBank::trackCount)++targetIntentSerials[track];
    }
    struct FullPresetPending {
        bool active=false,accepted=false;
        unsigned track=0;std::uint32_t request=0,generation=0;
        aion::LoopView admission{};aion::LoopFxSettings candidate{};aion::ArpOwnedSettings arp{};std::string name{};std::uint64_t nameSerial=0;
        // Accepted-order serial of the target when this request was admitted.
        std::uint64_t intentSerial=0;
        // Exact matched bank receipt, latched where the sole Arp consumer publishes
        // it. A later tempo/maintenance or newer shared-bank request can replace the
        // owner's reusable receipt, but never this admitted request's audio fact.
        aion::ArpBankResult receipt{};bool receiptLatched=false;
    } fullPreset{};
    // One fixed non-audio completion record. It keeps the last terminal fact
    // (original request/target/generation, status, acceptance) and the exact
    // audio evidence that produced it, so a later prepare/restore/maintenance can
    // never erase a real commit or re-label uncommitted work as adopted. It is
    // only ever read as a whole: a request's identity, status and audio evidence
    // always travel together.
    struct FullPresetCompletion {
        std::uint32_t request=0,generation=0;unsigned track=0;
        bool accepted=false,audioReady=false;std::uint64_t callbackSerial=0;
        bool present=false;std::string status{"idle"};
        // Exact candidate an accepted ready completion adopted. The snapshot
        // publishes an authoritative match against the current confirmed caches,
        // so a historical commit can never label newer manual/MIDI settings as
        // the factory preset. Only a ready+accepted terminal remembers settings.
        aion::LoopFxSettings adopted{};aion::ArpOwnedSettings adoptedArp{};
        bool settingsRemembered=false;
    } fullPresetCompletion{};
    // Message thread only. True only while the current confirmed settings equal
    // the exact candidate an accepted ready completion adopted.
    bool fullPresetSettingsMatchCurrent() const noexcept;
    std::string fullPresetStatus{"idle"};std::uint32_t fullPresetLastRequest=0;bool fullPresetLastAccepted=false;
    // Single bounded terminal path for every admitted full-preset outcome.
    void completeFullPreset(std::string_view status,bool accepted,bool audioReady,std::uint64_t callbackSerial);
    // Deferred full-preset intent carried by host state. It is admitted later as a
    // NEW request in the restored instance's current generation, so serialized
    // request IDs, callback serials or audio evidence never become fresh proof.
    // One fixed bounded record; it holds the exact compile input, never settings
    // reconstructed from render floats.
    struct RestoredFullPreset {
        bool present=false;unsigned track=0;std::string name{};
        double bpm=120;std::uint32_t seed=1;aion::ArpVoicing voicing=aion::ArpVoicing::original;
        // Accepted-order serial of the target at host-load time. A newer accepted
        // edit/command drops this record rather than letting it replay later.
        std::uint64_t intentSerial=0;
    } restoredFullPreset{};
    // Shared admission entry for a user command and a restored intent.
    bool admitFullPreset(unsigned track,std::string_view name,double bpm,std::uint32_t seed,aion::ArpVoicing voicing);
    // Message service: admit a restored intent once the restored banks settle.
    void serviceRestoredFullPreset();
    // Versioned, fully validated before any state is mutated.
    void saveFullPresetIntent(juce::ValueTree&) const;
    bool parseFullPresetIntent(const juce::ValueTree&,RestoredFullPreset&) const;
    // Message-thread-only factory availability projection shared by snapshot()
    // and the CLI "fullPreset list" action. compileFullPreset still runs for
    // every admission; this bounded last-input cache only avoids rebuilding the
    // UI/CLI availability array while the compile input is unchanged. The JSON
    // projection is retained with it, so an unchanged poll does no catalog
    // compilation or per-preset allocation.
    juce::var fullPresetCatalogArray();
    static juce::var buildFullPresetCatalogArray(const aion::FullPresetAvailabilityEntry*,std::size_t);
    aion::FullPresetAvailabilityCache fullPresetCatalogCache{};
    std::uint64_t fullPresetCatalogJsonRefresh=0;
    juce::var fullPresetCatalogJson;
    // Captures the admitted preset's exact matched bank receipt while the sole Arp
    // consumer's current result still describes it. Message thread only, with
    // midiSettingsMutex held. It adds no consumer, queue or allocation.
    bool latchFullPresetReceipt();
    std::array<std::uint64_t,aion::LoopBank::trackCount> nameSerials{};
    std::uint64_t effectsIntent=0;
    std::uint32_t lastEffectsRequest=0;
    std::uint32_t lastOrdinaryRequest=0; // Arp preparation/bank IDs are not ordinary FIFO acknowledgements.
    bool serviceEffectsRestore();
    // Seeds the admitted single-track preset's original Delay/Reverb member
    // values from its exact matched receipt before a newer member command derives
    // a candidate base or consumes a member receipt. Message thread only, with
    // midiSettingsMutex held; never enqueues DSP work or fabricates a receipt.
    bool syncFullPresetMemberBase();
    aion::DelaySettingsOwner delayOwner{engine}; // Sole non-audio D producer/result consumer.
    aion::DelaySettingsOwner::Bank delaySettings{}; // Confirmed settings / prepare-time restore intent.
    bool delayRestorePending=false,delayRestoreFailed=false;
    std::uint32_t delayShadowGeneration=0;
    aion::LoopBank::DelayEpochs delayShadowEpochs{};
    struct PendingDelayClear {std::uint32_t request=0,generation=0;std::uint64_t epoch=0;};
    std::array<PendingDelayClear,aion::LoopBank::trackCount> pendingDelayClears{};
    // Called with midiSettingsMutex held, never by processBlock. Restore
    // submission belongs exclusively to serviceEffectsRestore.
    void serviceDelay();
    void delayCleared(unsigned track,bool all,std::uint32_t request);
    aion::ArpSettingsOwner arpOwner{engine,true}; // Sole consumer; fresh product instances select loose once.
    aion::ArpSettingsOwner::Bank arpSettings=[]{aion::ArpSettingsOwner::Bank b{};for(auto& s:b)s.fresh=true;return b;}(); // Exact accepted intent.
    bool arpRestorePending=false;
    using ArpTiming=std::array<float,8>;
    ArpTiming arpTiming{}; // Message/state owner only; APVTS values themselves are atomic.
    std::uint64_t arpTempoIntent=0,arpTempoSeen=0;
    struct ArpTempo {std::uint64_t intent=0;std::uint32_t request=0,generation=0;bool active=false;} arpTempo{};
    ArpTiming readArpTiming() const noexcept;
    void observeArpTempo(bool gesture=false);
    void serviceArpTempo(bool submit);
    void saveArps(juce::ValueTree&);
    static bool readArps(const juce::ValueTree&,aion::ArpSettingsOwner::Bank&);
    void saveDelays(juce::ValueTree&);
    static bool readDelays(const juce::ValueTree&,aion::DelaySettingsOwner::Bank&);
    void delaySnapshot(juce::DynamicObject&,unsigned);
    bool delayRequest(const juce::var&,juce::DynamicObject&);
    // Independent B owner; not part of the joint Q/C/chain/A/D bank. Message
    // thread/mutex only, never processBlock.
    aion::ReverbSettingsOwner reverbOwner{engine};
    aion::ReverbSettingsOwner::Bank reverbSettings{};
    bool reverbRestorePending=false,reverbRestoreFailed=false;
    std::uint32_t reverbShadowGeneration=0,nextReverbRequest=0,lastReverbRequest=0;
    aion::LoopBank::ReverbEpochs reverbShadowEpochs{};
    struct PendingReverbClear {std::uint32_t request=0,generation=0;std::uint64_t epoch=0;};
    std::array<PendingReverbClear,aion::LoopBank::trackCount> pendingReverbClears{};
    // Latest shape-control CC per track (duration, decay), applied by the
    // message owner after off-audio preparation. Fixed storage, no audio work.
    struct PendingReverbShape {aion::ReverbMidiShapeRequest request{};bool active=false;};
    std::array<std::array<PendingReverbShape,2>,aion::LoopBank::trackCount> pendingReverbShapes{};
    void clearPendingReverbShapes(unsigned track,bool all);
    void serviceReverb();
    void reverbCleared(unsigned track,bool all,std::uint32_t request);
    void saveReverbs(juce::ValueTree&);
    static bool readReverbs(const juce::ValueTree&,aion::ReverbSettingsOwner::Bank&);
    void reverbSnapshot(juce::DynamicObject&,unsigned);
    bool reverbRequest(const juce::var&,juce::DynamicObject&);
    using DuskBank=std::array<aion::DuskSettings,aion::LoopBank::trackCount>;
    DuskBank duskSettings{};
    bool duskRestorePending=false,duskRestoreFailed=false;
    struct DuskPending {std::uint32_t request=0,generation=0;std::uint64_t epoch=0,revision=0;std::uint16_t mask=0;bool clearing=false;};
    std::array<DuskPending,aion::LoopBank::trackCount> duskPending{};
    std::array<std::uint32_t,aion::LoopBank::trackCount> duskLastRequest{};
    std::array<bool,aion::LoopBank::trackCount> duskAccepted{};
    void serviceDusk();
    void duskCleared(unsigned,bool,std::uint32_t);
    void saveDusks(juce::ValueTree&);
    static bool readDusks(const juce::ValueTree&,DuskBank&);
    void duskSnapshot(juce::DynamicObject&,unsigned);
    bool duskRequest(const juce::var&,juce::DynamicObject&);
    using ZigZBank=std::array<aion::ZigZSettings,aion::LoopBank::trackCount>;
    ZigZBank zigZSettings{};
    bool zigZRestorePending=false,zigZRestoreFailed=false;
    struct ZigZPending {std::uint32_t request=0,generation=0;std::uint64_t epoch=0,revision=0;std::uint16_t mask=0;bool clearing=false;};
    std::array<ZigZPending,aion::LoopBank::trackCount> zigZPending{};
    std::array<std::uint32_t,aion::LoopBank::trackCount> zigZLastRequest{};
    std::array<bool,aion::LoopBank::trackCount> zigZAccepted{};
    void serviceZigZ();
    void zigZCleared(unsigned,bool,std::uint32_t);
    void saveZigZs(juce::ValueTree&);
    static bool readZigZs(const juce::ValueTree&,ZigZBank&);
    void zigZSnapshot(juce::DynamicObject&,unsigned);
    bool zigZRequest(const juce::var&,juce::DynamicObject&);
    using GrizBank=std::array<aion::GrizSettings,aion::LoopBank::trackCount>;
    GrizBank grizSettings{};
    bool grizRestorePending=false,grizRestoreFailed=false;
    struct GrizPending {std::uint32_t request=0,generation=0;std::uint64_t epoch=0,revision=0;std::uint16_t mask=0;bool clearing=false;};
    std::array<GrizPending,aion::LoopBank::trackCount> grizPending{};
    std::array<std::uint32_t,aion::LoopBank::trackCount> grizLastRequest{};
    std::array<bool,aion::LoopBank::trackCount> grizAccepted{};
    void serviceGriz();void grizCleared(unsigned,bool,std::uint32_t);void saveGriz(juce::ValueTree&);static bool readGriz(const juce::ValueTree&,GrizBank&);void grizSnapshot(juce::DynamicObject&,unsigned);bool grizRequest(const juce::var&,juce::DynamicObject&);
    void arpSnapshot(juce::DynamicObject&,unsigned);
    bool arpRequest(const juce::var&,juce::DynamicObject&);
    void serviceEqualizer();
    void equalizerCleared(unsigned track,bool all,std::uint32_t requestId);
    void equalizerSnapshot(juce::DynamicObject&,unsigned track);
    bool equalizerRequest(const juce::var&,juce::DynamicObject&);
    void saveEqualizers(juce::ValueTree&);
    static bool readEqualizers(const juce::ValueTree&,EqBank&);
    using ChainBank=std::array<aion::SignalChain,aion::LoopBank::trackCount>;
    ChainBank chainSettings{};
    bool chainRestorePending=false;
    std::array<std::uint32_t,aion::LoopBank::trackCount> chainPending{};
    std::array<bool,aion::LoopBank::trackCount> chainClearing{};
    void serviceChains();
    // AFX D1: file-defined effects. This processor is the sole message owner and
    // result consumer; the shared Engine command installs the prepared registry
    // all-or-nothing and the audio acknowledgement commits it. No duplicate DSP.
    aion::AfxRegistryOwner afxOwner{engine};
    struct AfxRestored {
        std::array<aion::afx::EffectSpec,aion::afx::effectCapacity> specs{};
        std::uint8_t count=0;
        std::uint32_t letterMask=0;
    } afxSettings{};
    bool afxRestorePending=false,afxRestoreFailed=false,afxRestoreSubmitted=false;
    void serviceAfx();
    // D2 import surface. The picker, the file read and the UTF-8/size validation
    // run on the message thread and never on the audio callback; both the picker
    // and `tools/aion.py afx import` hand the same bounded document to
    // `afxOwner.import`, so there is exactly one parse/prepare/admit/receipt path.
    void serviceAfxPicker();
    // The optional `document` receives the exact validated bytes that were handed
    // to the owner, so a letter decision can retain them instead of ever
    // rereading a file that may have changed by confirmation time.
    bool afxImportFile(const juce::String& path, char letter, bool enabled, aion::AfxImportOutcome& outcome,
                       std::string* document = nullptr);
    // One asynchronous picker intent. `token` fences a late completion; the audio
    // generation and host-restore epoch captured when it opened fence a selection
    // that outlived a reconfigure or a host state load.
    unsigned beginAfxChooser(bool enabled);
    void launchAfxChooser(unsigned token);
    void completeAfxChooser(unsigned token, const juce::File& selected);
    void retireAfxChooserLocked() noexcept; // caller holds afxPickerMutex
    void closeAfxChooserLocked() noexcept;  // mark dialog for message-thread cleanup
    void closeAfxChooser(); // detach under the picker lock; destroy outside it
    std::unique_ptr<juce::FileChooser> afxChooser;
    std::mutex afxPickerMutex;
    juce::String afxPickerPath;
    bool afxPickerEnabled=false,afxPickerOpen=false;
    bool afxChooserNeedsClose=false;
    unsigned afxPickerSerial=0,afxPickerSeen=0;
    unsigned afxChooserToken=0;
    std::uint64_t afxChooserGeneration=0;
    unsigned afxChooserRestoreEpoch=0;
    // Host state load authority, guarded by midiSettingsMutex (the picker service
    // and the host setter both run under it).
    unsigned afxPickerRestoreEpoch=0;
    juce::String afxPickerMessage; // Last native picker/file-route outcome, never HTML.
    // D2.3 bounded, sequence-owned import feedback for the generated GUI. This is
    // the single presentation authority for one picker import intent: it advances
    // choosing -> queued -> ready/refused (or cancelled) only from native owner
    // evidence, and a terminal stage must name its own install request and audio
    // generation. `serial` makes every transition observable; a presenter never
    // infers success from admission. All fields stay bounded machine text: never
    // a path, HTML or a file-provided label/CSS value. Guarded by
    // midiSettingsMutex (the snapshot and every publisher hold it).
    enum class AfxImportStage : std::uint8_t {none,choosing,queued,ready,refused,cancelled,needsDecision};
    struct AfxImportFeedback {
        std::uint64_t serial=1;
        std::uint64_t generation=0;
        std::uint32_t request=0;
        AfxImportStage stage=AfxImportStage::none;
        juce::String reason,effect;
        char letter=0;
    } afxImport;
    void publishAfxImportLocked(AfxImportStage,std::uint64_t generation,
                                std::uint32_t request=0,const juce::String& reason={},
                                const juce::String& effect={},char letter=0);
    void serviceAfxImportLocked();
    void retireAfxImportFeedbackLocked();
    static const char* afxImportStageText(AfxImportStage) noexcept;
    static juce::String afxBoundedText(const juce::String&,int maxBytes);
    // D2.4 one pending single-effect chain-letter decision. It owns the exact
    // validated document (never the path), its identity, the occupied requested
    // letter, the currently available custom letters and the picker token,
    // audio generation and host-restore epoch that were authoritative when the
    // decision was created. Confirmation is a separate explicit request; it
    // revalidates all of that and re-runs the ordinary owner admission, so a
    // changed registry/file/authority can never silently import. All fields are
    // message-thread bounded state under midiSettingsMutex; nothing here touches
    // audio or the callback.
    struct AfxLetterDecision {
        bool active=false;
        std::uint64_t serial=1;
        std::uint64_t generation=0;
        unsigned restoreEpoch=0;
        unsigned token=0;
        std::string document; // exact validated bytes, <= defaultLimits.documentBytes
        std::string effect;   // bounded accepted identity
        std::string letters;  // bounded A-Z availability projection
        juce::String reason;  // bounded machine reason (letter_in_use/letter_changed/busy/...)
        char requested=0,suggested=0;
        bool enabled=false;
    } afxDecision;
    bool createAfxDecisionLocked(const std::string& document,const aion::AfxImportOutcome&,
                                 bool enabled,unsigned token);
    bool refreshAfxDecisionLettersLocked();
    void retireAfxDecisionLocked();
    void serviceAfxDecisionLocked();
    void publishAfxDecisionStageLocked(const juce::String& reason);
    // D2.5 scoped cancellation for a decision-specific gesture. Validated before
    // ordinary request service can consume a newer selected path; the legacy
    // no-serial afx cancel stays global for CLI callers.
    bool cancelAfxDecisionScoped(const juce::var& request,juce::DynamicObject& result);
    // Set by an OS Cancel completion (picker mutex) and consumed by the message
    // service under midiSettingsMutex; a completion with no file is a real stage.
    bool afxPickerCancelled=false;
    std::shared_ptr<std::atomic<bool>> afxPickerAlive=std::make_shared<std::atomic<bool>>(true);
    void afxSnapshot(juce::DynamicObject&);
    bool afxRequest(const juce::var&,juce::DynamicObject&);
    void saveAfx(juce::ValueTree&) const;
    static bool readAfx(const juce::ValueTree&,AfxRestored&);
    void chainCleared(unsigned track,bool all,std::uint32_t request);
    void chainSnapshot(juce::DynamicObject&,unsigned track);
    bool chainRequest(const juce::var&,juce::DynamicObject&);
    void saveChains(juce::ValueTree&);
    static bool readChains(const juce::ValueTree&,ChainBank&,std::uint32_t customLetters=0);
    using CompressorBank=std::array<aion::CompressorSettings,aion::LoopBank::trackCount>;
    CompressorBank compressorSettings{};
    bool compressorRestorePending=false;
    std::array<std::uint32_t,aion::LoopBank::trackCount> compressorPending{};
    std::array<bool,aion::LoopBank::trackCount> compressorClearing{};
    void serviceCompressor();
    void compressorCleared(unsigned track,bool all,std::uint32_t requestId);
    void compressorSnapshot(juce::DynamicObject&,unsigned track);
    bool compressorRequest(const juce::var&,juce::DynamicObject&);
    void saveCompressors(juce::ValueTree&);
    static bool readCompressors(const juce::ValueTree&,CompressorBank&);
    using DriveBanks=aion::LoopBank::DriveBanks;
    DriveBanks driveSettings=aion::LoopBank::defaultDriveBanks();
public:
    // D2b31-1 detached staging. Filled exclusively by the bounded reader after
    // every section has validated; consumed once by the message commit after the
    // audio boundary accepted the PCM + prepared FX transaction.
    // Message-owned native drone session. The renderable subset is published to
    // the audio owner through Engine's wait-free snapshot; legacy FX metadata is
    // retained verbatim here for complete copy and exact state roundtrip.
    struct DroneModel {
        aion::DroneRenderSettings render{};
        juce::String name, signalChain{"QCATFODBVKZG"};
        // Last recalled preset name (factory, saved user preset or an older/
        // unknown saved name kept verbatim); empty means no preset label. Never
        // used as DSP authority.
        juce::String synthPreset;
        // Monotonic message-owned revision fencing synth parameter/preset edits.
        std::uint32_t paramRevision=0;
        juce::var fxParams, activePresets;
        int fxStateMask=0;
        bool midiEnabled=false;
    };
    // Bounded message-owned user synth preset library. A preset captures only
    // the synth timbre/performance parameters below; notes, sequence timing/scale,
    // FX chain/settings and transport stay with the drone. Stable monotonic IDs
    // are never reused after deletion; names are unique UTF-8 user labels.
    inline static constexpr std::size_t droneSynthPresetCapacity=32;
    inline static constexpr std::size_t droneSynthPresetNameBytes=64;
    inline static constexpr std::size_t droneSynthPresetParamCount=38;
    struct DroneSynthPresetModel {
        std::uint32_t id=0;
        std::string name;
        std::array<float,droneSynthPresetParamCount> values{};
    };
    struct DroneSynthPresetLibraryModel {
        std::uint32_t nextPresetId=1;
        std::array<DroneSynthPresetModel,droneSynthPresetCapacity> presets{};
        std::size_t count=0;
    };
    struct DroneSession {
        std::array<DroneModel,aion::droneCapacity> drones{};
        DroneFreezeModel freeze{};
        unsigned count=aion::droneDefaultCount;
        // Transient exclusive drone solo id (reference DroneSynth.soloInstanceId);
        // -1 clears. Never saved: project/host restoration and page reload clear it.
        int soloId=-1;
        std::uint32_t editEpoch=0;
        // Monotonic FX revision; every chain edit publishes a fresh value so the
        // audio owner applies the complete new settings exactly once.
        std::uint32_t chainRevision=0;
        // Monotonic synth-parameter/preset revision base (never saved; restores
        // allocate fresh values so stale pre-restore requests cannot apply).
        std::uint32_t paramRevision=0;
        // User synth preset catalog and its message-owned revision fence.
        DroneSynthPresetLibraryModel synthPresets{};
        std::uint32_t userPresetRevision=0;
    };
    // Message-owned sampler model. Stable IDs 0..9 match the preserved reference
    // inventory; audio PCM lives in the audio-owned SamplerBank clip pool.
    struct SamplerModel {
        juce::String name;
        float speed=1.0f, volume=0.8f;
        int pan=5;
        bool muted=false, looping=true, playing=false;
        // Per-sampler regular FX chain with isolated settings and revision.
        aion::SamplerFxSettings fx{};
        // Audio-published take identity: (command serial << 1) | playing. Only a
        // stamp at or after this model's last issued transport command may
        // overwrite `playing`, so an old one-shot completion cannot clear a
        // newer take.
        std::uint64_t transportSerial=0;
    };
    struct SamplerSession {
        SamplerSession(){
            for(unsigned id=0;id<aion::samplerCapacity;++id)
                samplers[id].name="Sampler "+juce::String(id+1);
        }
        std::array<SamplerModel,aion::samplerCapacity> samplers{};
        int soloId=-1;
        // Monotonic message-owned FX revision; every accepted chain edit publishes
        // a fresh value so the audio owner applies the complete settings once.
        std::uint32_t chainRevision=0;
    };

    // Message-owned native tracker song (guarded by midiSettingsMutex, since
    // host-thread state restores replace it). Playback is driven by the Engine's
    // sample clock; this session is the editable source and saved state.
    struct TrackerSession {
        aion::TrackerSong song;
        bool songMode=true;
        unsigned selectedPattern=0;
        std::uint32_t revision=0;
        // Monotonic native restore/content generation, never persisted. Project
        // and host restores can reuse the archived revision with different cells;
        // the frontend status key compares this epoch to refresh the grid.
        std::uint32_t contentEpoch=0;
    };
    struct ProjectOpenStaged {
        EqBank eq{};
        CompressorBank compressors{};
        ChainBank chains{};
        DriveBanks drives=aion::LoopBank::defaultDriveBanks();
        aion::ArpSettingsOwner::Bank arps{};
        aion::DelaySettingsOwner::Bank delays{};
        aion::ReverbSettingsOwner::Bank reverbs{};
        DuskBank dusks{};
        ZigZBank zigZs{};
        GrizBank grizs{};
        AfxRestored afx{};
        aion::MidiSettings midi{};
        aion::MixerSettings mixer{};
        aion::InputFxLibrary inputFxLibrary{};
        aion::HostedInstrumentState hostedInstrument{};
        juce::String retiredHostedInstrumentError; // Swapped out of adoption for off-gate release.
        aion::HostedEffectChainState hostedEffect{};
        bool hostedEffectLegacyMode=false;
        aion::PluginLibraryState pluginLibrary{};
        DroneSession drone{};
        SamplerSession sampler{};
        SamplerArchive samplerClips{};
        TrackerSession tracker{};
        RestoredFullPreset intent{};
        aion::LoopBank::EffectsBank effects{};
        aion::LoopBank::ArpBank arpRender{};
        std::vector<float> parameterNormalized; // getParameters() order at parse.
    };
private:
    // Message-owner telemetry only. Published objects are immutable, so old
    // replies retain their values while unchanged polling reuses the same tree.
    DriveBanks driveSnapshotSettings=aion::LoopBank::defaultDriveBanks();
    std::array<juce::var,aion::LoopBank::trackCount> driveSnapshotCache{};
    bool driveRestorePending=false;
    std::array<std::uint32_t,aion::LoopBank::trackCount> drivePending{};
    std::array<bool,aion::LoopBank::trackCount> driveClearing{};
    void serviceDrives();
    void driveCleared(unsigned,bool,std::uint32_t);
    void driveSnapshot(juce::DynamicObject&,unsigned);
    bool driveRequest(const juce::var&,juce::DynamicObject&);
    void saveDrives(juce::ValueTree&);
    static bool readDrives(const juce::ValueTree&,DriveBanks&);
    // Native drone session (message-owned, guarded by midiSettingsMutex).
    DroneSession droneSession;
    // Drones whose restored D repeat mode/count, B Reverb shape or A Arp storage
    // could not be rendered by this session's prepared storage and were refused.
    // Bit id, message-owned, never saved.
    std::uint32_t droneDelayRestoreRefused=0, droneReverbRestoreRefused=0, droneArpRestoreRefused=0;
    // Deferred complete FX edit waiting for the audio owner to adopt freshly
    // prepared D ring / B Reverb candidate(s). Message-owned under midiSettingsMutex.
    struct PendingDroneFx {
        bool active=false;
        aion::DroneFxSettings desired{};
        bool waitingDelay=false, waitingReverb=false;
    };
    std::array<PendingDroneFx,aion::droneCapacity> pendingDroneFx{};
    // Restored D/B settings still waiting for the single pending drone slot.
    // Queued by the restore, then promoted one at a time as each candidate
    // commits. Message-owned under midiSettingsMutex and never saved.
    struct DeferredDroneFx {
        bool active=false, delay=false, reverb=false;
        aion::DroneFxSettings desired{};
    };
    std::array<DeferredDroneFx,aion::droneCapacity> deferredDroneFx{};
    // Fast message-side check so the 25ms timer only takes the settings mutex
    // while a D/B handoff is actually outstanding.
    std::atomic<bool> droneFxServicePending{false};
    void serviceDroneFxReplacements();
    void discardDroneFxReplacements();
    bool prepareDeferredDroneFx();
    std::uint64_t droneRandomSeed=0x2545f4914f6cdd1dull;
    void publishDroneSettings();
    void droneSnapshot(juce::DynamicObject&);
    bool droneRequest(const juce::var&,juce::DynamicObject&);
    void saveDrones(juce::ValueTree&);
    static bool readDrones(const juce::ValueTree&,DroneSession&);
    static void assignDroneFxRevisions(DroneSession&,std::uint32_t baseRevision);
    static void assignDroneParamRevisions(DroneSession&,std::uint32_t baseRevision);
    void reconcileRestoredDroneEffects(DroneSession&);
    void reconcilePreparedDroneArpLocked();
    // Native sampler foundation (message-owned, guarded by midiSettingsMutex).
    SamplerSession samplerSession;
    // Last SamplerBank prepare generation the message owner synchronised with,
    // and a retry flag for a control batch that did not fully fit the queue.
    std::uint32_t samplerGeneration=0;
    bool samplerControlsDirty=false;
    // A host state restore carries sampler metadata only. The old session's
    // takes are retired asynchronously through the audio owner; these fields
    // keep that retire intent alive across a prepare or a saturated queue.
    bool samplerRetirePending=false;
    std::uint32_t samplerRetireGeneration=0;
    std::uint64_t samplerRetireSerial=0, samplerRetireObserved=0;
    // Native sampler WAV picker. Every field is message-owned: the dialog and
    // its completion run there, and serviceSamplers consumes the selection
    // under midiSettingsMutex after re-checking the audio generation.
    std::unique_ptr<juce::FileChooser> samplerChooser;
    std::shared_ptr<int> samplerChooserLifetime=std::make_shared<int>(0);
    std::uint64_t samplerChooserToken=0;
    bool samplerChooserOpen=false;
    int samplerChooserId=-1;
    std::uint32_t samplerChooserGeneration=0;
    juce::String samplerChoicePath;
    juce::String samplerChooserStatus;
    juce::String samplerPickerPathForTest; // Message-thread-only native test destination.
    // Presentation cache for the pad waveform. Recomputed only when the adopted
    // clip identity changes; never copies PCM on every poll.
    std::array<std::uint64_t,aion::samplerCapacity> samplerPeakClipId{};
    std::array<std::vector<float>,aion::samplerCapacity> samplerPeaks{};
    // Message-owned cache of full-preset applicability for sampler chains.
    double samplerFullPresetBpm=-1;
    juce::var samplerFullPresetJson;
    double musicalPresetCatalogBpm=-1;
    juce::var musicalPresetCatalogJson;
    juce::Array<juce::var> inputFullPresetCache;
    juce::var droneFullPresetCatalogJson;
    // Host restores and project adoptions supersede a picker intent captured
    // under the previous session even when the audio generation is unchanged.
    std::atomic<std::uint32_t> samplerPickerRestoreEpoch{0};
    std::uint32_t samplerChooserRestoreEpoch=0;
    std::function<void()> samplerPickerBeforeLockHook; // Message-only deterministic restore interleave seam.
    void serviceSamplerPicker();
    void requestSamplerRetireLocked();
    void serviceSamplerRetire();
    void publishSamplerControls();
    // Per-sampler FX chain publication and prepared Delay/Reverb handoffs.
    struct PendingSamplerFx {
        bool active=false;
        aion::SamplerFxSettings desired{};
        bool waitingDelay=false, waitingReverb=false;
        bool published=false;
    };
    std::array<PendingSamplerFx,aion::samplerCapacity> pendingSamplerFx{};
    std::function<void()> samplerFxAfterDelayStageHook; // Message-only deterministic test seam.
    void publishSamplerFx();
    void discardSamplerFxReplacements();
    void restoreSamplerFx(std::uint32_t baseRevision);
    void serviceSamplerFxReplacements();
    bool applySamplerFxSettings(unsigned id,aion::SamplerFxSettings next,juce::DynamicObject& result);
    void samplerSnapshot(juce::DynamicObject&);
    bool samplerRequest(const juce::var&,juce::DynamicObject&);
    bool loadSamplerFile(unsigned id,const juce::String& path,juce::String& error);
    bool beginSamplerChooser(unsigned id,juce::DynamicObject&,bool launch=true);
    void launchSamplerChooser(std::uint64_t token);
    void completeSamplerChooser(std::uint64_t token,const juce::File&);
    void captureSamplerArchive(SamplerArchive&);
    bool installSamplerArchive(SamplerArchive&,juce::String& error);
    // Caller holds midiSettingsMutex. Validates the whole archive and proves the
    // SamplerBank can take it (free slots, command capacity, load records) without
    // publishing anything, so a project adoption can refuse before it mutates any
    // other session state.
    bool preflightSamplerArchive(const SamplerArchive&,juce::String& error);
    void saveSamplers(juce::ValueTree&);
    static bool readSamplers(const juce::ValueTree&,SamplerSession&);
    void serviceSamplers();
    // Native tracker: message-owned bounded song, sample-clock playback in Engine.
    TrackerSession trackerSession;
    bool publishTrackers();
    juce::var trackerStatusValue(const aion::TrackerView&) const;
    juce::var trackerSongValue() const;
    bool trackerRequest(const juce::var&,juce::DynamicObject&,const aion::TrackerView&);
    void saveTracker(juce::ValueTree&);
    static bool readTracker(const juce::ValueTree&,TrackerSession&);
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AionProcessor)
};
