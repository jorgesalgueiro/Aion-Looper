#include "core/Wav.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <limits>
#include <new>
#include <numeric>
#include <stdexcept>
namespace aion {
static_assert(sizeof(float)==4&&std::numeric_limits<float>::is_iec559,
    "WAV IEEE float import requires 32-bit IEEE-754 binary32");
namespace {
constexpr float wavFloatAmplitudeLimit=16.0f;
constexpr double pi=3.14159265358979323846264338327950288;
constexpr unsigned rateConversionHalfWidth=80;
constexpr double rateConversionKaiserBeta=8.0;
constexpr double rateConversionCutoff=0.94;
std::uint32_t read32(const std::uint8_t* data) noexcept {
    return static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1])<<8)
        | (static_cast<std::uint32_t>(data[2])<<16) | (static_cast<std::uint32_t>(data[3])<<24);
}
std::uint16_t read16(const std::uint8_t* data) noexcept {
    return static_cast<std::uint16_t>(data[0]) | static_cast<std::uint16_t>(data[1]<<8);
}
// Signed little-endian 24-bit value: assemble unsigned bytes, then subtract the
// 2^24 radix for the negative half. No signed left shift or narrowing conversion.
std::int32_t read24(const std::uint8_t* data) noexcept {
    const auto raw=static_cast<std::uint32_t>(data[0])
        |(static_cast<std::uint32_t>(data[1])<<8)
        |(static_cast<std::uint32_t>(data[2])<<16);
    auto value=static_cast<std::int32_t>(raw);
    if(raw&0x800000u)value-=0x1000000;
    return value;
}
bool tag(const std::uint8_t* data,const char* expected) noexcept {
    for(unsigned i=0;i<4;++i)if(data[i]!=static_cast<std::uint8_t>(expected[i]))return false;
    return true;
}
struct RateRatio {std::uint32_t up=0,down=0;};
bool rateConversionRatio(double sourceRate,double targetRate,RateRatio& ratio) noexcept {
    // Validate the supported pair before narrowing: an arbitrary finite target
    // can exceed uint32 range, where floating-to-integer conversion is undefined.
    if(!((sourceRate==44100.0&&targetRate==48000.0)
        ||(sourceRate==48000.0&&targetRate==44100.0)))return false;
    const auto source=static_cast<std::uint32_t>(sourceRate);
    const auto target=static_cast<std::uint32_t>(targetRate);
    const auto divisor=std::gcd(source,target);
    ratio.up=target/divisor;
    ratio.down=source/divisor;
    return true;
}
double besselI0(double value) noexcept {
    const double squaredQuotient=value*value*0.25;
    double sum=1.0,term=1.0;
    for(unsigned order=1;order<128;++order){
        term*=squaredQuotient/(double(order)*double(order));
        sum+=term;
        if(term<=sum*1e-17)break;
    }
    return sum;
}
double rateConversionKernel(double distance,double cutoff,double windowDenominator) noexcept {
    if(std::fabs(distance)>double(rateConversionHalfWidth))return 0.0;
    const double normalized=distance/double(rateConversionHalfWidth);
    const double windowArgument=rateConversionKaiserBeta
        *std::sqrt(std::max(0.0,1.0-normalized*normalized));
    const double window=besselI0(windowArgument)/windowDenominator;
    const double angle=pi*cutoff*distance;
    const double sinc=std::fabs(angle)<1e-12?1.0:std::sin(angle)/angle;
    return cutoff*sinc*window;
}
WavDecodeStatus resampleWav(const WavData& source,double targetRate,const RateRatio& ratio,
                            std::uint32_t maxFrames,WavData& output,
                            const std::atomic<bool>* cancel) noexcept {
    output={};
    const auto sourceFrames=source.left.size();
    if(!sourceFrames||source.channels<1||source.channels>2
        ||(source.channels==2&&source.right.size()!=sourceFrames)
        ||!std::isfinite(source.sampleRate)||source.sampleRate<=0
        ||!ratio.up||!ratio.down)return WavDecodeStatus::sampleRateMismatch;
    // Nearest-frame duration: round(sourceFrames * target / source), half up.
    // The converted length is bounded before either output channel is allocated.
    const auto scaled=static_cast<std::uint64_t>(sourceFrames)*ratio.up+ratio.down/2u;
    const auto outputFrames64=scaled/ratio.down;
    if(!outputFrames64||outputFrames64>maxFrames
        ||outputFrames64>std::numeric_limits<std::uint32_t>::max()
        ||outputFrames64>std::numeric_limits<std::size_t>::max()/sizeof(float))
        return WavDecodeStatus::tooManyFrames;
    if(cancel&&cancel->load(std::memory_order_acquire))return WavDecodeStatus::cancelled;
    const auto outputFrames=static_cast<std::uint32_t>(outputFrames64);
    // Kaiser-windowed sinc through 0.90 of the lower Nyquist, with the declared
    // stopband from 0.98. The cutoff is below the lower Nyquist for both ratios.
    const double cutoff=rateConversionCutoff*std::min(1.0,targetRate/source.sampleRate);
    const auto jMin=-static_cast<int>(rateConversionHalfWidth);
    const auto jMax=static_cast<int>(rateConversionHalfWidth)+static_cast<int>(ratio.down);
    const auto stride=static_cast<std::size_t>(jMax-jMin+1);
    const double phaseStep=double(ratio.down)/double(ratio.up);
    const double windowDenominator=besselI0(rateConversionKaiserBeta);
    std::vector<double> coefficients;
    try {
        coefficients.resize(static_cast<std::size_t>(ratio.up)*stride);
        for(std::uint32_t phase=0;phase<ratio.up;++phase){
            const double fractional=double(phase)*phaseStep;
            auto* row=coefficients.data()+static_cast<std::size_t>(phase)*stride;
            for(int offset=jMin;offset<=jMax;++offset)
                row[static_cast<std::size_t>(offset-jMin)]=
                    rateConversionKernel(fractional-double(offset),cutoff,windowDenominator);
        }
        output.channels=source.channels;
        output.sampleRate=targetRate;
        output.left.resize(outputFrames);
        if(source.channels==2)output.right.resize(outputFrames);
        for(std::uint32_t frame=0;frame<outputFrames;++frame){
            if(cancel&&(frame&0xfffu)==0&&cancel->load(std::memory_order_acquire)){
                output={};
                return WavDecodeStatus::cancelled;
            }
            const auto quotient=frame/ratio.up;
            const auto phase=frame%ratio.up;
            const auto inputBase=static_cast<std::int64_t>(quotient)
                *static_cast<std::int64_t>(ratio.down)+jMin;
            const auto* row=coefficients.data()+static_cast<std::size_t>(phase)*stride;
            const auto first=std::max<std::int64_t>(0,-inputBase);
            const auto last=std::min<std::int64_t>(static_cast<std::int64_t>(stride)-1,
                static_cast<std::int64_t>(sourceFrames)-1-inputBase);
            double left=0.0,right=0.0;
            for(auto index=first;index<=last;++index){
                const auto coefficient=row[static_cast<std::size_t>(index)];
                const auto sample=static_cast<std::size_t>(inputBase+index);
                left+=double(source.left[sample])*coefficient;
                if(source.channels==2)right+=double(source.right[sample])*coefficient;
            }
            output.left[frame]=static_cast<float>(left);
            if(source.channels==2)output.right[frame]=static_cast<float>(right);
        }
    } catch(const std::bad_alloc&) {
        output={};
        return WavDecodeStatus::allocationFailure;
    }
    return WavDecodeStatus::ok;
}
}
const char* wavDecodeStatusName(WavDecodeStatus status) noexcept {
    switch(status) {
        case WavDecodeStatus::ok: return "ok";
        case WavDecodeStatus::empty: return "empty_file";
        case WavDecodeStatus::truncated: return "truncated";
        case WavDecodeStatus::notRiff: return "not_riff";
        case WavDecodeStatus::notWave: return "not_wave";
        case WavDecodeStatus::malformedChunk: return "malformed_chunk";
        case WavDecodeStatus::missingFormat: return "missing_format";
        case WavDecodeStatus::missingData: return "missing_data";
        case WavDecodeStatus::unsupportedFormat: return "unsupported_format";
        case WavDecodeStatus::unsupportedBitDepth: return "unsupported_bit_depth";
        case WavDecodeStatus::unsupportedChannels: return "unsupported_channels";
        case WavDecodeStatus::invalidSampleRate: return "invalid_sample_rate";
        case WavDecodeStatus::sampleRateMismatch: return "sample_rate_mismatch";
        case WavDecodeStatus::emptyData: return "empty_data";
        case WavDecodeStatus::dataMisaligned: return "data_misaligned";
        case WavDecodeStatus::floatOutOfRange: return "float_out_of_range";
        case WavDecodeStatus::tooManyFrames: return "too_many_frames";
        case WavDecodeStatus::allocationFailure: return "allocation_failure";
        case WavDecodeStatus::cancelled: return "cancelled";
    }
    return "invalid";
}
static WavDecodeStatus decodeWavPcmImpl(std::span<const std::uint8_t> bytes,double requiredSampleRate,
                                 std::uint32_t maxFrames,WavData& output,
                                 const std::atomic<bool>* cancel,bool pcm16Only,
                                 bool acceptAnyRate=false,bool projectFloat32=false) noexcept {
    output = {};
    if(bytes.empty())return WavDecodeStatus::empty;
    if(bytes.size()<12)return WavDecodeStatus::truncated;
    if(!tag(bytes.data(),"RIFF"))return WavDecodeStatus::notRiff;
    if(!tag(bytes.data()+8,"WAVE"))return WavDecodeStatus::notWave;
    const auto riffSize=read32(bytes.data()+4);
    if(riffSize<4)return WavDecodeStatus::truncated;
    const auto riffEnd=static_cast<std::size_t>(riffSize)+8u;
    if(riffEnd>bytes.size())return WavDecodeStatus::truncated;
    // A project entry is written as one exact canonical RIFF container; hidden
    // trailing bytes would make its declared hash length ambiguous.
    if(projectFloat32&&riffEnd!=bytes.size())return WavDecodeStatus::malformedChunk;
    bool haveFormat=false,haveData=false;
    std::uint16_t channels=0,bits=0,blockAlign=0,format=0;
    std::uint32_t sampleRate=0,byteRate=0,dataBytes=0;
    std::size_t dataOffset=0;
    for(std::size_t position=12;position<riffEnd;) {
        if(riffEnd-position<8)return WavDecodeStatus::truncated;
        const auto* header=bytes.data()+position;
        const auto size=read32(header+4);
        const auto payload=position+8u;
        if(static_cast<std::size_t>(size)>riffEnd-payload)return WavDecodeStatus::truncated;
        if((size&1u)&&payload+size>=riffEnd)return WavDecodeStatus::truncated;
        if(tag(header,"fmt ")) {
            if(haveFormat||size<16)return WavDecodeStatus::malformedChunk;
            haveFormat=true;
            const auto* formatChunk=bytes.data()+payload;
            format=read16(formatChunk);
            channels=read16(formatChunk+2);
            sampleRate=read32(formatChunk+4);
            byteRate=read32(formatChunk+8);
            blockAlign=read16(formatChunk+12);
            bits=read16(formatChunk+14);
            if(format!=1&&format!=3)return WavDecodeStatus::unsupportedFormat;
            // The strict helper remains PCM16-only. Format 3 is only IEEE
            // binary32 here; other depths are unsupported formats, preserving
            // the previous rejection of malformed format-3 chunks.
            if(pcm16Only&&format!=1)return WavDecodeStatus::unsupportedFormat;
            // Project archives are always canonical float32; a PCM entry is a
            // format error, never silently converted.
            if(projectFloat32&&format!=3)return WavDecodeStatus::unsupportedFormat;
            if(format==3){
                if(bits!=32)return WavDecodeStatus::unsupportedFormat;
            } else if(bits!=16&&bits!=24){
                return WavDecodeStatus::unsupportedBitDepth;
            }
            if(pcm16Only&&bits!=16)return WavDecodeStatus::unsupportedBitDepth;
            if(channels<1||channels>2)return WavDecodeStatus::unsupportedChannels;
            const auto bytesPerSample=static_cast<unsigned>(bits/8u);
            if(!sampleRate||blockAlign!=channels*bytesPerSample||byteRate!=sampleRate*blockAlign)
                return WavDecodeStatus::malformedChunk;
            if(requiredSampleRate<=0||!std::isfinite(requiredSampleRate)
                ||(!acceptAnyRate&&static_cast<double>(sampleRate)!=requiredSampleRate))
                return WavDecodeStatus::sampleRateMismatch;
        } else if(tag(header,"data")) {
            if(haveData)return WavDecodeStatus::malformedChunk;
            haveData=true;dataOffset=payload;dataBytes=size;
        }
        position=payload+size+(size&1u);
    }
    if(!haveFormat)return WavDecodeStatus::missingFormat;
    if(!haveData)return WavDecodeStatus::missingData;
    if(!channels||!blockAlign)return WavDecodeStatus::malformedChunk;
    if(dataBytes%blockAlign)return WavDecodeStatus::dataMisaligned;
    const auto frames=dataBytes/blockAlign;
    if(!frames)return WavDecodeStatus::emptyData;
    if(frames>maxFrames)return WavDecodeStatus::tooManyFrames;
    try {
        output.channels=channels;
        output.sampleRate=static_cast<double>(sampleRate);
        output.left.resize(frames);
        if(channels==2)output.right.resize(frames);
        const auto* data=bytes.data()+dataOffset;
        const auto bytesPerSample=static_cast<unsigned>(bits/8u);
        const auto decodeFrames=[&](auto reader){
            for(std::uint32_t i=0;i<frames;++i) {
                if(cancel&&(i&0xffffu)==0&&cancel->load(std::memory_order_acquire)){
                    output={};
                    return false;
                }
                const auto* frame=data+static_cast<std::size_t>(i)*blockAlign;
                output.left[i]=reader(frame);
                if(channels==2)output.right[i]=reader(frame+bytesPerSample);
            }
            return true;
        };
        bool invalidFloat=false;
        const bool complete=bits==16
            ?decodeFrames([](const std::uint8_t* sample){
                return static_cast<float>(static_cast<std::int16_t>(read16(sample)))/32768.0f;})
            :bits==24
            ?decodeFrames([](const std::uint8_t* sample){
                return static_cast<float>(read24(sample))/8388608.0f;})
            :decodeFrames([&](const std::uint8_t* sample){
                const auto value=std::bit_cast<float>(read32(sample));
                if(!std::isfinite(value)||(!projectFloat32&&std::fabs(value)>wavFloatAmplitudeLimit)){
                    invalidFloat=true;
                    return 0.0f;
                }
                return value;
            });
        if(!complete)return WavDecodeStatus::cancelled;
        if(invalidFloat){
            output={};
            return WavDecodeStatus::floatOutOfRange;
        }
    } catch(const std::bad_alloc&) {
        output={};
        return WavDecodeStatus::allocationFailure;
    }
    return WavDecodeStatus::ok;
}
WavDecodeStatus decodeWavPcm(std::span<const std::uint8_t> bytes,double requiredSampleRate,
                             std::uint32_t maxFrames,WavData& output,
                             const std::atomic<bool>* cancel) noexcept {
    return decodeWavPcmImpl(bytes,requiredSampleRate,maxFrames,output,cancel,false);
}
WavDecodeStatus decodeWavPcm16(std::span<const std::uint8_t> bytes,double requiredSampleRate,
                               std::uint32_t maxFrames,WavData& output,
                               const std::atomic<bool>* cancel) noexcept {
    return decodeWavPcmImpl(bytes,requiredSampleRate,maxFrames,output,cancel,true);
}
WavDecodeStatus decodeWavProjectFloat32(std::span<const std::uint8_t> bytes,double requiredSampleRate,
                                        std::uint32_t maxFrames,WavData& output,
                                        const std::atomic<bool>* cancel) noexcept {
    return decodeWavPcmImpl(bytes,requiredSampleRate,maxFrames,output,cancel,false,false,true);
}
WavDecodeStatus decodeWavPcmForRate(std::span<const std::uint8_t> bytes,double requiredSampleRate,
                                    std::uint32_t maxFrames,WavData& output,
                                    const std::atomic<bool>* cancel) noexcept {
    output={};
    WavData source;
    const auto status=decodeWavPcmImpl(bytes,requiredSampleRate,maxFrames,source,cancel,false,true);
    if(status!=WavDecodeStatus::ok)return status;
    if(source.sampleRate==requiredSampleRate){
        output=std::move(source);
        return WavDecodeStatus::ok;
    }
    RateRatio ratio{};
    if(!rateConversionRatio(source.sampleRate,requiredSampleRate,ratio))return WavDecodeStatus::sampleRateMismatch;
    return resampleWav(source,requiredSampleRate,ratio,maxFrames,output,cancel);
}

static std::vector<std::uint8_t> encodeWavFloat32(std::span<const float> left,std::span<const float> right,
                                                  double sampleRate,unsigned channels) {
    if(channels<1||channels>2||(channels==2&&right.size()!=left.size())
        ||left.size()>(std::numeric_limits<std::uint32_t>::max()-48u)/(4u*channels))
        throw std::length_error("WAV exceeds RIFF capacity");
    for(std::size_t i=0;i<left.size();++i){
        if(!std::isfinite(left[i])||(channels==2&&!std::isfinite(right[i])))
            throw std::domain_error("WAV float export requires finite samples");
    }
    if(!std::isfinite(sampleRate))sampleRate=44100;
    // DataView.setUint32 truncates and wraps, rather than rounding.
    const auto uint32=[](double n){if(!std::isfinite(n))return std::uint32_t{0};double value=std::fmod(std::trunc(n),4294967296.0);if(value<0)value+=4294967296.0;return static_cast<std::uint32_t>(value);};
    const auto dataLength=static_cast<std::uint32_t>(left.size()*channels*4);
    const auto frames=static_cast<std::uint32_t>(left.size());
    std::vector<std::uint8_t> bytes(56ull+dataLength);
    const auto put=[&](std::size_t offset,std::uint32_t value,unsigned count){for(unsigned i=0;i<count;++i)bytes[offset+i]=static_cast<std::uint8_t>(value>>(i*8));};
    const auto text=[&](unsigned offset,const char* value){for(unsigned i=0;i<4;++i)bytes[offset+i]=static_cast<std::uint8_t>(value[i]);};
    text(0,"RIFF");put(4,48+dataLength,4);text(8,"WAVE");
    text(12,"fmt ");put(16,16,4);put(20,3,2);put(22,channels,2);
    put(24,uint32(sampleRate),4);put(28,uint32(sampleRate*channels*4),4);put(32,channels*4,2);put(34,32,2);
    text(36,"fact");put(40,4,4);put(44,frames,4);
    text(48,"data");put(52,dataLength,4);
    std::size_t offset=56;
    for(std::size_t i=0;i<left.size();++i)for(unsigned c=0;c<channels;++c){
        put(offset,std::bit_cast<std::uint32_t>(c?right[i]:left[i]),4);offset+=4;
    }
    return bytes;
}
std::vector<std::uint8_t> encodeWav(std::span<const float> left,std::span<const float> right,double sampleRate,unsigned channels,WavEncoding encoding) {
    if(encoding==WavEncoding::float32)return encodeWavFloat32(left,right,sampleRate,channels);
    if(channels<1||channels>2||(channels==2&&right.size()!=left.size())||left.size()>(std::numeric_limits<std::uint32_t>::max()-36u)/(2u*channels))
        throw std::length_error("WAV exceeds RIFF capacity");
    if(!std::isfinite(sampleRate))sampleRate=44100;
    // DataView.setUint32 truncates and wraps, rather than rounding.
    const auto uint32=[](double n){if(!std::isfinite(n))return std::uint32_t{0};double value=std::fmod(std::trunc(n),4294967296.0);if(value<0)value+=4294967296.0;return static_cast<std::uint32_t>(value);};
    const auto length=static_cast<std::uint32_t>(left.size()*channels*2);
    std::vector<std::uint8_t> bytes(44ull+length);
    const auto put=[&](std::size_t offset,std::uint32_t value,unsigned count){for(unsigned i=0;i<count;++i)bytes[offset+i]=static_cast<std::uint8_t>(value>>(i*8));};
    const auto text=[&](unsigned offset,const char* value){for(unsigned i=0;i<4;++i)bytes[offset+i]=static_cast<std::uint8_t>(value[i]);};
    text(0,"RIFF");put(4,36+length,4);text(8,"WAVE");text(12,"fmt ");put(16,16,4);put(20,1,2);put(22,channels,2);
    put(24,uint32(sampleRate),4);put(28,uint32(sampleRate*channels*2),4);put(32,channels*2,2);put(34,16,2);text(36,"data");put(40,length,4);
    std::size_t offset=44;
    for(std::size_t i=0;i<left.size();++i)for(unsigned c=0;c<channels;++c){
        const double raw=c?right[i]:left[i],sample=std::isfinite(raw)?std::clamp(raw,-1.0,1.0):0;
        const auto value=static_cast<std::int16_t>(sample*(sample<0?32768:32767));
        put(offset,static_cast<std::uint16_t>(value),2);offset+=2;
    }
    return bytes;
}
WavFloat32StreamWriter::~WavFloat32StreamWriter(){close();}
bool WavFloat32StreamWriter::write32(std::uint32_t value) noexcept {
    const std::uint8_t bytes[4]{static_cast<std::uint8_t>(value),static_cast<std::uint8_t>(value>>8),
        static_cast<std::uint8_t>(value>>16),static_cast<std::uint8_t>(value>>24)};
    stream.write(reinterpret_cast<const char*>(bytes),4);
    return stream.good();
}
bool WavFloat32StreamWriter::writePlaceholderHeader() noexcept {
    const auto tag=[&](const char* text){
        stream.write(text,4);return stream.good();
    };
    return tag("RIFF")&&write32(0)&&tag("WAVE")&&tag("fmt ")&&write32(16)
        &&[&]{const std::uint8_t fmt[2]{3,0};stream.write(reinterpret_cast<const char*>(fmt),2);return stream.good();}()
        &&[&]{const std::uint8_t channels[2]{2,0};stream.write(reinterpret_cast<const char*>(channels),2);return stream.good();}()
        &&write32(static_cast<std::uint32_t>(rate))&&write32(static_cast<std::uint32_t>(rate*8.0))
        &&[&]{const std::uint8_t align[2]{8,0};stream.write(reinterpret_cast<const char*>(align),2);return stream.good();}()
        &&[&]{const std::uint8_t bits[2]{32,0};stream.write(reinterpret_cast<const char*>(bits),2);return stream.good();}()
        &&tag("fact")&&write32(4)&&write32(0)&&tag("data")&&write32(0);
}
bool WavFloat32StreamWriter::open(const std::string& utf8Path,double sampleRate) noexcept {
    close();
    if(utf8Path.empty()||!std::isfinite(sampleRate)||sampleRate<=0
        ||sampleRate>static_cast<double>((std::numeric_limits<std::uint32_t>::max()-48u)/8u)){failure=true;return false;}
    try {
        scratch.resize(16384u*8u);
        std::u8string utf8;
        utf8.reserve(utf8Path.size());
        for(const auto byte:utf8Path)utf8.push_back(static_cast<char8_t>(static_cast<unsigned char>(byte)));
        stream.open(std::filesystem::path(utf8),std::ios::binary|std::ios::trunc);
    } catch(...) {failure=true;return false;}
    rate=sampleRate;frames=0;failure=false;
    if(!stream.is_open()||!writePlaceholderHeader()){failure=true;return false;}
    return true;
}
bool WavFloat32StreamWriter::append(const float* left,const float* right,unsigned count) noexcept {
    if(failure)return false;
    if(!stream.is_open()){failure=true;return false;}
    if(!count)return true;
    if(!left||!right){failure=true;return false;}
    if(frames+count>((std::uint64_t{0xffffffffu}-48u)/8u)){failure=true;return false;}
    while(count){
        const auto chunk=static_cast<unsigned>(std::min<std::size_t>(count,scratch.size()/8u));
        std::size_t offset=0;
        for(unsigned i=0;i<chunk;++i){
            const float pair[2]{left[i],right[i]};
            for(const float value:pair){
                if(!std::isfinite(value)){failure=true;return false;}
                const auto bits=std::bit_cast<std::uint32_t>(value);
                for(unsigned byte=0;byte<4;++byte)scratch[offset++]=static_cast<std::uint8_t>(bits>>(byte*8));
            }
        }
        stream.write(reinterpret_cast<const char*>(scratch.data()),static_cast<std::streamsize>(offset));
        if(!stream.good()){failure=true;return false;}
        frames+=chunk;left+=chunk;right+=chunk;count-=chunk;
    }
    return true;
}
bool WavFloat32StreamWriter::patchHeader() noexcept {
    const auto dataBytes=static_cast<std::uint32_t>(frames*8u);
    const auto factFrames=static_cast<std::uint32_t>(frames);
    stream.seekp(4,std::ios::beg);if(!write32(48u+dataBytes))return false;
    stream.seekp(44,std::ios::beg);if(!write32(factFrames))return false;
    stream.seekp(52,std::ios::beg);if(!write32(dataBytes))return false;
    stream.seekp(0,std::ios::end);
    stream.flush();
    return stream.good();
}
bool WavFloat32StreamWriter::finalize() noexcept {
    if(failure||!stream.is_open())return false;
    if(!patchHeader()){failure=true;return false;}
    stream.close();
    if(stream.fail()){failure=true;return false;}
    return true;
}
void WavFloat32StreamWriter::close() noexcept {
    if(stream.is_open())stream.close();
    scratch.clear();
}
}
