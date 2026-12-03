// SPDX-License-Identifier: AGPL-3.0-only
#include "core/AfxDefinition.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <system_error>
namespace aion::afx {
namespace {
constexpr std::uint64_t fnv1a(std::string_view text) noexcept {
    std::uint64_t hash=1469598103934665603ull;
    for(unsigned char byte:text){hash^=byte;hash*=1099511628211ull;}
    return hash;
}
bool printable(std::string_view text) noexcept {
    for(unsigned char byte:text)
        if(byte<0x20||byte==0x7F)return false;
    return true;
}
bool identity(std::string_view text) noexcept {return !text.empty()&&printable(text);}

// A minimal bounded JSON value. Duplicate keys are rejected by the reader, so
// an object is a flat member list; lookups are linear because node counts are
// capped. Offline only: this module never runs from the audio callback.
struct Json {
    enum class Type : std::uint8_t {null,boolean,number,string,array,object};
    Type type=Type::null;
    bool boolean=false;
    double number=0;
    std::string string;
    std::string key;            // set when this value is an object member
    std::vector<Json> array;    // array items
    std::vector<Json> object;   // object members, `key` identifies each
    std::size_t offset=0;
    const Json* find(std::string_view name) const noexcept {
        if(type!=Type::object)return nullptr;
        for(const auto& member:object)
            if(member.key==name)return &member;
        return nullptr;
    }
};
class Reader {
public:
    Reader(std::string_view source,const Limits& limits,ParseError& error) noexcept
        :text(source),limits(limits),error(error) {}
    bool parse(Json& out) {
        if(text.size()>=3&&static_cast<unsigned char>(text[0])==0xEF&&
           static_cast<unsigned char>(text[1])==0xBB&&static_cast<unsigned char>(text[2])==0xBF)
            position=3;
        skipSpace();
        if(!value(out,limits.depth))return false;
        skipSpace();
        if(position!=text.size())return fail(ParseErrorCode::malformedJson,"trailing characters");
        return true;
    }
private:
    bool fail(ParseErrorCode code,std::string detail) {
        error.code=code;
        error.offset=position;
        error.detail=std::move(detail);
        return false;
    }
    char peek() const noexcept {return position<text.size()?text[position]:'\0';}
    void skipSpace() noexcept {
        while(position<text.size()){
            const char c=text[position];
            if(c==' '||c=='\t'||c=='\n'||c=='\r')++position;
            else break;
        }
    }
    bool value(Json& out,unsigned depth) {
        if(depth==0)return fail(ParseErrorCode::limitExceeded,"nesting depth");
        if(++nodes>limits.nodes)return fail(ParseErrorCode::limitExceeded,"node count");
        skipSpace();
        if(position>=text.size())return fail(ParseErrorCode::malformedJson,"unexpected end of document");
        out.offset=position;
        const char c=text[position];
        if(c=='{')return object(out,depth);
        if(c=='[')return array(out,depth);
        if(c=='"'){
            out.type=Json::Type::string;
            return string(out.string);
        }
        if(c=='-'||(c>='0'&&c<='9')){
            out.type=Json::Type::number;
            return number(out.number);
        }
        if(text.substr(position,4)=="true"){position+=4;out.type=Json::Type::boolean;out.boolean=true;return true;}
        if(text.substr(position,5)=="false"){position+=5;out.type=Json::Type::boolean;out.boolean=false;return true;}
        if(text.substr(position,4)=="null"){position+=4;out.type=Json::Type::null;return true;}
        return fail(ParseErrorCode::malformedJson,"unexpected character");
    }
    bool object(Json& out,unsigned depth) {
        out.type=Json::Type::object;
        ++position;
        skipSpace();
        if(peek()=='}'){++position;return true;}
        for(;;){
            if(peek()!='"')return fail(ParseErrorCode::malformedJson,"expected object key");
            std::string key;
            if(!string(key))return false;
            for(const auto& member:out.object)
                if(member.key==key)return fail(ParseErrorCode::duplicateKey,"duplicate key '"+key+"'");
            skipSpace();
            if(peek()!=':')return fail(ParseErrorCode::malformedJson,"expected ':'");
            ++position;
            skipSpace();
            Json child;
            if(!value(child,depth-1))return false;
            child.key=std::move(key);
            out.object.push_back(std::move(child));
            skipSpace();
            if(peek()==','){++position;skipSpace();continue;}
            if(peek()=='}'){++position;return true;}
            return fail(ParseErrorCode::malformedJson,"expected ',' or '}'");
        }
    }
    bool array(Json& out,unsigned depth) {
        out.type=Json::Type::array;
        ++position;
        skipSpace();
        if(peek()==']'){++position;return true;}
        for(;;){
            Json child;
            if(!value(child,depth-1))return false;
            out.array.push_back(std::move(child));
            skipSpace();
            if(peek()==','){++position;skipSpace();continue;}
            if(peek()==']'){++position;return true;}
            return fail(ParseErrorCode::malformedJson,"expected ',' or ']'");
        }
    }
    bool string(std::string& out) {
        out.clear();
        if(peek()!='"')return fail(ParseErrorCode::malformedJson,"expected string");
        ++position;
        for(;;){
            if(position>=text.size())return fail(ParseErrorCode::malformedJson,"unterminated string");
            const unsigned char c=static_cast<unsigned char>(text[position++]);
            if(c=='"')return true;
            if(c=='\\'){
                if(position>=text.size())return fail(ParseErrorCode::malformedJson,"unterminated escape");
                const char escape=text[position++];
                switch(escape){
                case '"':out.push_back('"');break;
                case '\\':out.push_back('\\');break;
                case '/':out.push_back('/');break;
                case 'b':out.push_back('\b');break;
                case 'f':out.push_back('\f');break;
                case 'n':out.push_back('\n');break;
                case 'r':out.push_back('\r');break;
                case 't':out.push_back('\t');break;
                case 'u':{
                    unsigned codePoint=0;
                    if(!hex4(codePoint))return false;
                    if(codePoint>=0xD800&&codePoint<=0xDBFF){
                        if(position+1>=text.size()||text[position]!='\\'||text[position+1]!='u')
                            return fail(ParseErrorCode::invalidValue,"lone high surrogate");
                        position+=2;
                        unsigned low=0;
                        if(!hex4(low))return false;
                        if(low<0xDC00||low>0xDFFF)
                            return fail(ParseErrorCode::invalidValue,"invalid low surrogate");
                        codePoint=0x10000+((codePoint-0xD800)<<10)+(low-0xDC00);
                    }else if(codePoint>=0xDC00&&codePoint<=0xDFFF){
                        return fail(ParseErrorCode::invalidValue,"lone low surrogate");
                    }
                    appendUtf8(codePoint,out);
                    break;
                }
                default:return fail(ParseErrorCode::invalidValue,"invalid escape");
                }
            }else{
                if(c<0x20)return fail(ParseErrorCode::invalidValue,"control character in string");
                // Raw JSON text must encode Unicode scalars, just like \u
                // escapes. Reject malformed bytes before they become identity
                // keys that a later UTF-8 consumer could silently replace.
                if(c>=0x80){
                    unsigned remaining=0,codePoint=0,minimum=0;
                    if(c>=0xC2&&c<=0xDF){remaining=1;codePoint=c&0x1F;minimum=0x80;}
                    else if(c>=0xE0&&c<=0xEF){remaining=2;codePoint=c&0x0F;minimum=0x800;}
                    else if(c>=0xF0&&c<=0xF4){remaining=3;codePoint=c&0x07;minimum=0x10000;}
                    else return fail(ParseErrorCode::malformedJson,"invalid UTF-8 lead byte");
                    const auto start=position-1;
                    for(unsigned i=0;i<remaining;++i){
                        if(position>=text.size())
                            return fail(ParseErrorCode::malformedJson,"truncated UTF-8 scalar");
                        const auto next=static_cast<unsigned char>(text[position++]);
                        if((next&0xC0)!=0x80)
                            return fail(ParseErrorCode::malformedJson,"invalid UTF-8 continuation");
                        codePoint=(codePoint<<6)|(next&0x3F);
                    }
                    if(codePoint<minimum||codePoint>0x10FFFF||
                       (codePoint>=0xD800&&codePoint<=0xDFFF))
                        return fail(ParseErrorCode::malformedJson,"invalid UTF-8 scalar");
                    out.append(text.substr(start,position-start));
                }else{
                    out.push_back(static_cast<char>(c));
                }
            }
            if(out.size()>limits.jsonStringBytes)
                return fail(ParseErrorCode::limitExceeded,"JSON string exceeds limit");
        }
    }
    bool hex4(unsigned& out) {
        out=0;
        for(unsigned i=0;i<4;++i){
            if(position>=text.size())return fail(ParseErrorCode::malformedJson,"truncated \\u escape");
            const char c=text[position++];
            unsigned digit=0;
            if(c>='0'&&c<='9')digit=static_cast<unsigned>(c-'0');
            else if(c>='a'&&c<='f')digit=static_cast<unsigned>(c-'a'+10);
            else if(c>='A'&&c<='F')digit=static_cast<unsigned>(c-'A'+10);
            else return fail(ParseErrorCode::invalidValue,"invalid \\u escape");
            out=(out<<4)|digit;
        }
        return true;
    }
    static void appendUtf8(unsigned codePoint,std::string& out) {
        if(codePoint<0x80){
            out.push_back(static_cast<char>(codePoint));
        }else if(codePoint<0x800){
            out.push_back(static_cast<char>(0xC0|(codePoint>>6)));
            out.push_back(static_cast<char>(0x80|(codePoint&0x3F)));
        }else if(codePoint<0x10000){
            out.push_back(static_cast<char>(0xE0|(codePoint>>12)));
            out.push_back(static_cast<char>(0x80|((codePoint>>6)&0x3F)));
            out.push_back(static_cast<char>(0x80|(codePoint&0x3F)));
        }else{
            out.push_back(static_cast<char>(0xF0|(codePoint>>18)));
            out.push_back(static_cast<char>(0x80|((codePoint>>12)&0x3F)));
            out.push_back(static_cast<char>(0x80|((codePoint>>6)&0x3F)));
            out.push_back(static_cast<char>(0x80|(codePoint&0x3F)));
        }
    }
    bool number(double& out) {
        const std::size_t start=position;
        if(peek()=='-')++position;
        if(peek()=='0')++position;
        else if(peek()>='1'&&peek()<='9'){while(peek()>='0'&&peek()<='9')++position;}
        else return fail(ParseErrorCode::malformedJson,"invalid number");
        if(peek()=='.'){
            ++position;
            if(!(peek()>='0'&&peek()<='9'))return fail(ParseErrorCode::malformedJson,"invalid fraction");
            while(peek()>='0'&&peek()<='9')++position;
        }
        if(peek()=='e'||peek()=='E'){
            ++position;
            if(peek()=='+'||peek()=='-')++position;
            if(!(peek()>='0'&&peek()<='9'))return fail(ParseErrorCode::malformedJson,"invalid exponent");
            while(peek()>='0'&&peek()<='9')++position;
        }
        const auto token=text.substr(start,position-start);
        double parsed=0;
        const auto result=std::from_chars(token.data(),token.data()+token.size(),parsed);
        if(result.ec!=std::errc{}||result.ptr!=token.data()+token.size())
            return fail(ParseErrorCode::invalidValue,"number is not representable");
        out=parsed;
        return true;
    }
    std::string_view text;
    const Limits& limits;
    ParseError& error;
    std::size_t position=0;
    unsigned nodes=0;
};

struct Decoder {
    const Limits& limits;
    ParseError& error;
    Definition& definition;
    bool fail(ParseErrorCode code,std::string detail,std::size_t offset=0) {
        error.code=code;
        error.offset=offset;
        error.detail=std::move(detail);
        return false;
    }
};
bool readString(Decoder& decoder,const Json& object,std::string_view key,std::string& out,
                std::size_t maxBytes,bool required,bool* present=nullptr) {
    const Json* member=object.find(key);
    if(present)*present=member!=nullptr;
    if(!member){
        if(required)return decoder.fail(ParseErrorCode::invalidValue,"missing '"+std::string(key)+"'",object.offset);
        return true;
    }
    if(member->type==Json::Type::null&&!required){
        out.clear();
        return true;
    }
    if(member->type!=Json::Type::string)
        return decoder.fail(ParseErrorCode::invalidType,"'"+std::string(key)+"' must be a string",member->offset);
    if(member->string.size()>maxBytes)
        return decoder.fail(ParseErrorCode::limitExceeded,"'"+std::string(key)+"' exceeds "+std::to_string(maxBytes)+" bytes",member->offset);
    if(!printable(member->string))
        return decoder.fail(ParseErrorCode::invalidValue,"'"+std::string(key)+"' has control characters",member->offset);
    out=member->string;
    return true;
}
bool readNumber(Decoder& decoder,const Json& object,std::string_view key,
                std::optional<double>& out,bool& wasNull) {
    wasNull=false;
    const Json* member=object.find(key);
    if(!member){
        out.reset();
        return true;
    }
    if(member->type==Json::Type::null){
        wasNull=true;
        out.reset();
        return true;
    }
    if(member->type!=Json::Type::number)
        return decoder.fail(ParseErrorCode::invalidType,"'"+std::string(key)+"' must be a number",member->offset);
    if(!std::isfinite(member->number))
        return decoder.fail(ParseErrorCode::invalidValue,"'"+std::string(key)+"' must be finite",member->offset);
    out=member->number;
    return true;
}
// Resolve an original range key and its observed Harmony-style alias. A conflict
// is reported as a decision, never resolved by silently preferring one spelling.
bool resolveRange(Decoder& decoder,const Json& object,std::string_view primary,
                  std::string_view alias,std::optional<double>& value,bool& fromAlias,
                  std::vector<std::string>& notes,std::vector<std::string>& decisions) {
    std::optional<double> direct,aliased;
    bool directNull=false,aliasNull=false;
    if(!readNumber(decoder,object,primary,direct,directNull))return false;
    if(!readNumber(decoder,object,alias,aliased,aliasNull))return false;
    if(directNull)notes.push_back("null_"+std::string(primary)+"_normalized_absent");
    if(aliasNull)notes.push_back("null_"+std::string(alias)+"_normalized_absent");
    fromAlias=false;
    if(direct&&aliased){
        if(*direct!=*aliased)decisions.push_back("conflicting_"+std::string(primary)+"_alias");
        else notes.push_back("duplicate_"+std::string(primary)+"_alias_equal");
        value=*direct;
    }else if(direct){
        value=*direct;
    }else if(aliased){
        value=*aliased;
        fromAlias=true;
        notes.push_back(std::string(primary)+"_from_"+std::string(alias)+"_alias");
    }
    return true;
}
bool decodeParameter(Decoder& decoder,const Json& value,Parameter& parameter) {
    if(value.type!=Json::Type::object)
        return decoder.fail(ParseErrorCode::invalidType,"parameter must be an object",value.offset);
    if(!readString(decoder,value,"name",parameter.name,decoder.limits.effectNameBytes,true))return false;
    if(!identity(parameter.name))
        return decoder.fail(ParseErrorCode::invalidValue,"parameter name must not be empty",value.offset);
    if(!readString(decoder,value,"label",parameter.label,decoder.limits.labelBytes,false))return false;
    bool wasNull=false;
    if(!readNumber(decoder,value,"defaultValue",parameter.defaultValue,wasNull))return false;
    if(wasNull)parameter.notes.push_back("null_default_normalized_absent");
    if(!resolveRange(decoder,value,"min","minValue",parameter.min,parameter.minFromAlias,
                     parameter.notes,parameter.decisions))return false;
    if(!resolveRange(decoder,value,"max","maxValue",parameter.max,parameter.maxFromAlias,
                     parameter.notes,parameter.decisions))return false;
    if(!readNumber(decoder,value,"step",parameter.step,wasNull))return false;
    if(wasNull)parameter.notes.push_back("null_step_normalized_absent");
    if(parameter.min&&parameter.max){
        if(*parameter.min==*parameter.max)parameter.decisions.push_back("degenerate_range");
        else if(*parameter.min>*parameter.max)parameter.decisions.push_back("min_exceeds_max");
    }
    if(parameter.step&&!(*parameter.step>0))parameter.decisions.push_back("non_positive_step");
    if(parameter.defaultValue&&parameter.min&&parameter.max&&
       (*parameter.defaultValue<*parameter.min||*parameter.defaultValue>*parameter.max))
        parameter.decisions.push_back("default_out_of_range");
    if(!parameter.defaultValue)parameter.decisions.push_back("missing_default");
    if(!parameter.min)parameter.decisions.push_back("missing_min");
    if(!parameter.max)parameter.decisions.push_back("missing_max");
    if(!parameter.step)parameter.decisions.push_back("missing_step");
    // A control needs a finite, ordered domain; these are native strictness
    // results, not claims about the original panel.
    return true;
}
bool decodeEffect(Decoder& decoder,const Json& value,std::string_view bundleKey,
                  EffectCandidate& effect) {
    if(value.type!=Json::Type::object)
        return decoder.fail(ParseErrorCode::invalidType,"effect must be an object",value.offset);
    if(!readString(decoder,value,"name",effect.name,decoder.limits.effectNameBytes,true))return false;
    if(!identity(effect.name))
        return decoder.fail(ParseErrorCode::invalidValue,"effect name must not be empty",value.offset);
    bool hasId=false;
    if(!readString(decoder,value,"id",effect.id,decoder.limits.effectNameBytes,false,&hasId))return false;
    if(hasId){
        if(!identity(effect.id))
            return decoder.fail(ParseErrorCode::invalidValue,"effect id must not be empty",value.offset);
        if(effect.id!=effect.name)effect.notes.push_back("identity_differs_from_name");
    }else{
        // Legacy/reference files have no `id`; name is the only stable key they
        // offer, so record that fallback explicitly instead of implying a
        // permanent identity rule.
        effect.id=effect.name;
        effect.notes.push_back("identity_derived_from_name");
    }
    if(!readString(decoder,value,"code",effect.requestedCode,decoder.limits.codeBytes,true))return false;
    if(effect.requestedCode.empty())
        return decoder.fail(ParseErrorCode::invalidValue,"effect code must not be empty",value.offset);
    const char first=effect.requestedCode.front();
    const char upper=(first>='a'&&first<='z')?static_cast<char>(first-'a'+'A'):first;
    if(upper>='A'&&upper<='Z')effect.requestedLetter=upper;
    else effect.notes.push_back("code_has_no_ascii_letter");
    if(effect.requestedCode.size()>1)effect.notes.push_back("code_has_extra_characters");
    if(first!=upper)effect.notes.push_back("code_uppercased_first_letter");
    if(!readString(decoder,value,"processorName",effect.processorName,
                   decoder.limits.processorNameBytes,true))return false;
    if(!identity(effect.processorName))
        return decoder.fail(ParseErrorCode::invalidValue,"processorName must not be empty",value.offset);
    if(!readString(decoder,value,"color",effect.color,decoder.limits.labelBytes,false))return false;
    const Json* source=value.find("workletCode");
    if(source&&source->type!=Json::Type::null){
        if(source->type!=Json::Type::string)
            return decoder.fail(ParseErrorCode::invalidType,"workletCode must be a string",source->offset);
        if(source->string.size()>decoder.limits.workletSourceBytes)
            return decoder.fail(ParseErrorCode::limitExceeded,"workletCode exceeds limit",source->offset);
        if(source->string.empty())
            return decoder.fail(ParseErrorCode::invalidValue,"workletCode must not be empty",source->offset);
        // Retained as size + reference hash only: opaque source evidence, not
        // executable native DSP and not copied into the prepared model.
        effect.hasWorkletSource=true;
        effect.workletSourceBytes=source->string.size();
        effect.workletSourceHash=fnv1a(source->string);
        effect.notes.push_back("worklet_source_recorded_as_evidence");
    }
    if(!readString(decoder,value,"nativeBackend",effect.declaredBackend,
                   decoder.limits.backendIdBytes,false))return false;
    if(value.find("nativeBackend")&&effect.declaredBackend.empty()&&
       value.find("nativeBackend")->type!=Json::Type::null)
        return decoder.fail(ParseErrorCode::invalidValue,"nativeBackend must not be empty",value.offset);
    if(!effect.declaredBackend.empty())effect.notes.push_back("native_backend_declared");
    // Optional declared backend version. Absent means "the only compiled version
    // of that id"; a declared value is compared exactly before any preparation.
    std::optional<double> backendVersion;
    bool versionNull=false;
    if(!readNumber(decoder,value,"nativeBackendVersion",backendVersion,versionNull))return false;
    if(versionNull)effect.notes.push_back("null_native_backend_version_normalized_absent");
    if(backendVersion){
        if(!(*backendVersion>=1.0)||*backendVersion>1.0e9||std::floor(*backendVersion)!=*backendVersion)
            return decoder.fail(ParseErrorCode::invalidValue,
                                "nativeBackendVersion must be a positive integer",value.offset);
        effect.backendVersion=static_cast<std::uint32_t>(*backendVersion);
        effect.notes.push_back("native_backend_version_declared");
    }
    if(!bundleKey.empty()&&bundleKey!=effect.id)effect.notes.push_back("bundle_key_differs_from_name");
    const Json* parameters=value.find("parameters");
    if(!parameters||parameters->type==Json::Type::null){
        effect.notes.push_back(parameters?"parameters_null_normalized_empty":"parameters_missing_normalized_empty");
    }else if(parameters->type!=Json::Type::array){
        return decoder.fail(ParseErrorCode::invalidType,"parameters must be an array",parameters->offset);
    }else{
        if(parameters->array.size()>decoder.limits.parameters)
            return decoder.fail(ParseErrorCode::limitExceeded,"too many parameters",parameters->offset);
        for(const auto& item:parameters->array){
            Parameter parameter;
            if(!decodeParameter(decoder,item,parameter))return false;
            for(const auto& existing:effect.parameters)
                if(existing.name==parameter.name)
                    return decoder.fail(ParseErrorCode::duplicateParameter,
                        "duplicate parameter '"+parameter.name+"'",item.offset);
            effect.parameters.push_back(std::move(parameter));
        }
    }
    return true;
}
bool decodeChainPresets(Decoder& decoder,const Json& root,Definition& definition) {
    const Json* library=root.find("fxChainPresets");
    if(!library||library->type==Json::Type::null)return true;
    if(library->type!=Json::Type::object)
        return decoder.fail(ParseErrorCode::invalidType,"fxChainPresets must be an object",library->offset);
    if(library->object.size()>decoder.limits.libraryEntries)
        return decoder.fail(ParseErrorCode::limitExceeded,"too many chain presets",library->offset);
    for(const auto& entry:library->object){
        if(entry.key.empty()||entry.key.size()>decoder.limits.libraryNameBytes)
            return decoder.fail(ParseErrorCode::limitExceeded,"chain preset name exceeds limit",entry.offset);
        if(entry.type!=Json::Type::string)
            return decoder.fail(ParseErrorCode::invalidType,"chain preset must be a string",entry.offset);
        if(entry.string.empty())
            return decoder.fail(ParseErrorCode::invalidValue,"chain preset must not be empty",entry.offset);
    }
    definition.libraries.push_back({LibraryReference::Kind::chainPresets,"fxChainPresets",
        library->object.size(),LibraryReference::Status::referenceOnly});
    return true;
}
bool decodeGlobalPresets(Decoder& decoder,const Json& root,Definition& definition) {
    const Json* library=root.find("globalPresets");
    if(!library||library->type==Json::Type::null)return true;
    if(library->type!=Json::Type::object)
        return decoder.fail(ParseErrorCode::invalidType,"globalPresets must be an object",library->offset);
    if(library->object.size()>decoder.limits.libraryEntries)
        return decoder.fail(ParseErrorCode::limitExceeded,"too many global presets",library->offset);
    for(const auto& entry:library->object){
        if(entry.key.empty()||entry.key.size()>decoder.limits.libraryNameBytes)
            return decoder.fail(ParseErrorCode::limitExceeded,"global preset name exceeds limit",entry.offset);
        const Json& preset=entry;
        if(preset.type!=Json::Type::object)
            return decoder.fail(ParseErrorCode::invalidType,"global preset must be an object",preset.offset);
        const Json* chain=preset.find("chain");
        const Json* active=preset.find("active");
        const Json* params=preset.find("params");
        if(!chain||chain->type!=Json::Type::string)
            return decoder.fail(ParseErrorCode::invalidValue,"global preset needs a chain string",preset.offset);
        if(!active||active->type!=Json::Type::object)
            return decoder.fail(ParseErrorCode::invalidValue,"global preset needs an active object",preset.offset);
        if(!params||params->type!=Json::Type::object)
            return decoder.fail(ParseErrorCode::invalidValue,"global preset needs a params object",preset.offset);
    }
    definition.libraries.push_back({LibraryReference::Kind::globalPresets,"globalPresets",
        library->object.size(),LibraryReference::Status::referenceOnly});
    return true;
}
bool knownEffectLibrary(std::string_view name) noexcept {
    constexpr std::string_view known[]={"compressor","delay","distortion","fuzz","overdrive",
        "machineReverb","arpDelay","harmony","reverb","dusk","griz","zigZ","eq"};
    for(auto entry:known)if(entry==name)return true;
    return false;
}
bool decodeEffectPresets(Decoder& decoder,const Json& root,Definition& definition) {
    const Json* library=root.find("effectPresets");
    if(!library||library->type==Json::Type::null)return true;
    if(library->type!=Json::Type::object)
        return decoder.fail(ParseErrorCode::invalidType,"effectPresets must be an object",library->offset);
    if(library->object.size()>decoder.limits.libraryEntries)
        return decoder.fail(ParseErrorCode::limitExceeded,"too many effect libraries",library->offset);
    for(const auto& entry:library->object){
        if(entry.key.empty()||entry.key.size()>decoder.limits.libraryNameBytes)
            return decoder.fail(ParseErrorCode::limitExceeded,"effect library name exceeds limit",entry.offset);
        if(entry.type!=Json::Type::object)
            return decoder.fail(ParseErrorCode::invalidType,"effect library payload must be an object",entry.offset);
        if(entry.object.size()>decoder.limits.libraryEntries)
            return decoder.fail(ParseErrorCode::limitExceeded,"too many presets in effect library",entry.offset);
        LibraryReference::Status status=LibraryReference::Status::unknownTarget;
        if(entry.key=="harmony")status=LibraryReference::Status::deferredOwnerDecision;
        else if(knownEffectLibrary(entry.key))status=LibraryReference::Status::referenceOnly;
        definition.libraries.push_back({LibraryReference::Kind::effectPresets,entry.key,
            entry.object.size(),status});
    }
    return true;
}
bool decodeBundle(Decoder& decoder,const Json& root) {
    Definition& definition=decoder.definition;
    definition.kind=DefinitionKind::bundle;
    const Json* nativeSource=root.find("nativeWorkletCode");
    if(nativeSource&&nativeSource->type!=Json::Type::null){
        if(nativeSource->type!=Json::Type::string)
            return decoder.fail(ParseErrorCode::invalidType,"nativeWorkletCode must be a string",nativeSource->offset);
        if(nativeSource->string.size()>decoder.limits.workletSourceBytes)
            return decoder.fail(ParseErrorCode::limitExceeded,"nativeWorkletCode exceeds limit",nativeSource->offset);
        definition.hasNativeWorkletCode=true;
        definition.nativeWorkletCodeBytes=nativeSource->string.size();
        definition.nativeWorkletCodeHash=fnv1a(nativeSource->string);
        definition.notes.push_back("native_worklet_source_recorded_as_evidence");
    }
    const Json* effects=root.find("customEffects");
    if(effects&&effects->type!=Json::Type::null){
        if(effects->type!=Json::Type::object)
            return decoder.fail(ParseErrorCode::invalidType,"customEffects must be an object",effects->offset);
        if(effects->object.size()>decoder.limits.effects)
            return decoder.fail(ParseErrorCode::limitExceeded,"too many custom effects",effects->offset);
        for(const auto& entry:effects->object){
            if(entry.key.size()>decoder.limits.libraryNameBytes)
                return decoder.fail(ParseErrorCode::limitExceeded,"customEffects key exceeds limit",entry.offset);
            EffectCandidate effect;
            if(!decodeEffect(decoder,entry,entry.key,effect))return false;
            for(const auto& existing:definition.effects)
                if(existing.id==effect.id)
                    return decoder.fail(ParseErrorCode::duplicateEffect,
                        "duplicate effect identity '"+effect.id+"'",entry.offset);
            definition.effects.push_back(std::move(effect));
        }
    }
    if(!decodeChainPresets(decoder,root,definition))return false;
    if(!decodeGlobalPresets(decoder,root,definition))return false;
    if(!decodeEffectPresets(decoder,root,definition))return false;
    return true;
}
} // namespace

std::string_view toString(ParseErrorCode code) noexcept {
    switch(code){
    case ParseErrorCode::none:return "none";
    case ParseErrorCode::tooLarge:return "too_large";
    case ParseErrorCode::malformedJson:return "malformed_json";
    case ParseErrorCode::unsupportedShape:return "unsupported_shape";
    case ParseErrorCode::limitExceeded:return "limit_exceeded";
    case ParseErrorCode::invalidType:return "invalid_type";
    case ParseErrorCode::invalidValue:return "invalid_value";
    case ParseErrorCode::duplicateKey:return "duplicate_key";
    case ParseErrorCode::duplicateParameter:return "duplicate_parameter";
    case ParseErrorCode::duplicateEffect:return "duplicate_effect";
    }
    return "unknown";
}
std::string_view toString(Compatibility value) noexcept {
    switch(value){
    case Compatibility::available:return "available";
    case Compatibility::unavailable:return "unavailable";
    case Compatibility::legacyWorklet:return "legacy_worklet";
    case Compatibility::noPayload:return "no_payload";
    case Compatibility::processorMismatch:return "processor_mismatch";
    }
    return "unknown";
}
std::string_view toString(PlanStatus value) noexcept {
    switch(value){
    case PlanStatus::ready:return "ready";
    case PlanStatus::needsDecision:return "needs_decision";
    case PlanStatus::unsupported:return "unsupported";
    case PlanStatus::rejected:return "rejected";
    }
    return "unknown";
}
std::string_view toString(MemberStatus value) noexcept {
    switch(value){
    case MemberStatus::ready:return "ready";
    case MemberStatus::needsDecision:return "needs_decision";
    case MemberStatus::unsupported:return "unsupported";
    case MemberStatus::rejected:return "rejected";
    }
    return "unknown";
}
ParseResult parseDefinition(std::string_view document,const Limits& limits) {
    ParseResult result;
    if(document.size()>limits.documentBytes){
        result.error={ParseErrorCode::tooLarge,0,
            "document exceeds "+std::to_string(limits.documentBytes)+" bytes"};
        return result;
    }
    Reader reader(document,limits,result.error);
    Json root;
    if(!reader.parse(root))return result;
    Decoder decoder{limits,result.error,result.definition};
    if(root.type!=Json::Type::object){
        decoder.fail(ParseErrorCode::unsupportedShape,".afx document must be an object",root.offset);
        return result;
    }
    const Json* type=root.find("type");
    const bool bundle=type&&type->type==Json::Type::string&&
        (type->string=="ascii_looper_bundle"||type->string=="ascii_looper_fx_bundle");
    bool ok=false;
    if(bundle){
        ok=decodeBundle(decoder,root);
    }else if(root.find("name")&&root.find("code")&&root.find("processorName")){
        result.definition.kind=DefinitionKind::single;
        EffectCandidate effect;
        ok=decodeEffect(decoder,root,"",effect);
        if(ok)result.definition.effects.push_back(std::move(effect));
    }else{
        decoder.fail(ParseErrorCode::unsupportedShape,"Unrecognized .afx format",root.offset);
    }
    if(!ok){
        // A rejected document never exposes a partial candidate set, even when
        // an earlier bundle member decoded successfully.
        result.definition=Definition{};
        return result;
    }
    result.definition.notes.push_back("parse_validity_is_not_dsp_compatibility");
    result.ok=true;
    return result;
}
Compatibility compatibilityOf(const EffectCandidate& effect,const BackendCatalog& catalog) noexcept {
    if(!effect.declaredBackend.empty()){
        for(const auto& backend:catalog.entries){
            if(backend.id!=effect.declaredBackend)continue;
            if(!backend.implemented)return Compatibility::unavailable;
            if(!backend.processorName.empty()&&!effect.processorName.empty()&&
               backend.processorName!=effect.processorName)
                return Compatibility::processorMismatch;
            return Compatibility::available;
        }
        return Compatibility::unavailable;
    }
    if(effect.hasWorkletSource)return Compatibility::legacyWorklet;
    return Compatibility::noPayload;
}
RegistrationPlan planRegistration(const Definition& definition,const RegistryView& view,
                                  const BackendCatalog& catalog) {
    RegistrationPlan plan;
    // The supplied view is evidence; an internally inconsistent view cannot
    // produce a trustworthy plan.
    for(std::size_t i=0;i<view.customEffects.size();++i){
        if(!identity(view.customEffects[i].id)||!view.customEffects[i].letter){
            plan.reasons.push_back("invalid_registry_entry");
            plan.status=PlanStatus::rejected;
            return plan;
        }
        for(std::size_t j=0;j<i;++j){
            if(view.customEffects[j].id==view.customEffects[i].id||
               view.customEffects[j].letter==view.customEffects[i].letter){
                plan.reasons.push_back("invalid_registry_ambiguity");
                plan.status=PlanStatus::rejected;
                return plan;
            }
        }
    }
    std::size_t count=view.customEffects.size();
    bool anyRejected=false,anyUnsupported=false,anyNeeds=false;
    for(const auto& effect:definition.effects){
        PlannedEffect planned;
        planned.id=effect.id;
        planned.requestedLetter=effect.requestedLetter;
        planned.compatibility=compatibilityOf(effect,catalog);
        bool reject=false;
        // Stable identity is independent of display name and assigned letter.
        const auto existing=std::find_if(view.customEffects.begin(),view.customEffects.end(),
            [&effect](const RegistryEntry& entry){return entry.id==effect.id;});
        planned.replacesExisting=existing!=view.customEffects.end();
        for(const auto& earlier:plan.effects)
            if(earlier.id==effect.id){
                planned.reasons.push_back("duplicate_identity");
                reject=true;
            }
        const auto reserved=[&view](const std::string& value){
            return std::find(view.reservedNames.begin(),view.reservedNames.end(),value)!=view.reservedNames.end();
        };
        if(!reject){
            if(reserved(effect.id)){
                planned.reasons.push_back("reserved_name");
                reject=true;
            }else if(effect.name!=effect.id&&reserved(effect.name)){
                // Display text cannot impersonate a factory effect either.
                planned.reasons.push_back("reserved_display_name");
                reject=true;
            }
        }
        if(!reject){
            // Capacity is checked before a letter is published; the count is
            // incremented only once this member is known not to be rejected.
            if(!planned.replacesExisting&&count>=view.maxCustomEffects){
                planned.reasons.push_back("capacity");
                reject=true;
            }
        }
        bool letterConflict=false;
        if(!reject){
            if(effect.requestedLetter==0){
                planned.reasons.push_back("invalid_letter");
                reject=true;
            }else{
                const auto conflict=[&](char code){
                    if(view.builtinLetters.find(code)!=std::string_view::npos)return true;
                    if(view.reservedLetters.find(code)!=std::string_view::npos)return true;
                    for(const auto& entry:view.customEffects){
                        if(entry.letter!=code)continue;
                        if(planned.replacesExisting&&entry.id==effect.id)continue;
                        return true;
                    }
                    for(const auto& earlier:plan.effects)
                        if(earlier.assignedLetter==code)return true;
                    return false;
                };
                if(!conflict(effect.requestedLetter)){
                    planned.assignedLetter=effect.requestedLetter;
                }else{
                    char freeLetter=0;
                    for(char code:view.freeLetters)
                        if(!conflict(code)){freeLetter=code;break;}
                    if(definition.kind==DefinitionKind::bundle){
                        // Matches the reference bundle path (skipPrompt): every
                        // member is assigned the first free letter.
                        if(!freeLetter){
                            planned.reasons.push_back("no_free_letter");
                            reject=true;
                        }else{
                            planned.assignedLetter=freeLetter;
                            planned.letterReassigned=true;
                            planned.reasons.push_back("letter_reassigned");
                        }
                    }else{
                        // The original prompts interactively; a plan cannot. It
                        // reports the conflict and the letter that would be free.
                        planned.suggestedLetter=freeLetter;
                        planned.reasons.push_back("letter_in_use");
                        letterConflict=true;
                    }
                }
            }
        }
        if(reject){
            planned.status=MemberStatus::rejected;
            anyRejected=true;
        }else{
            bool needs=letterConflict;
            bool unsupported=false;
            switch(planned.compatibility){
            case Compatibility::available:break;
            case Compatibility::processorMismatch:
                planned.reasons.push_back("processor_identity_mismatch");
                needs=true;
                break;
            case Compatibility::unavailable:
                planned.reasons.push_back("native_backend_unavailable");
                unsupported=true;
                break;
            case Compatibility::legacyWorklet:
                planned.reasons.push_back("legacy_worklet_not_native_dsp");
                unsupported=true;
                break;
            case Compatibility::noPayload:
                planned.reasons.push_back("no_executable_payload");
                unsupported=true;
                break;
            }
            for(const auto& parameter:effect.parameters)
                for(const auto& decision:parameter.decisions){
                    planned.reasons.push_back(parameter.name+": "+decision);
                    needs=true;
                }
            if(unsupported){
                planned.status=MemberStatus::unsupported;
                anyUnsupported=true;
            }else if(needs){
                planned.status=MemberStatus::needsDecision;
                anyNeeds=true;
            }else{
                planned.status=MemberStatus::ready;
            }
            if(!planned.replacesExisting)++count;
        }
        plan.effects.push_back(std::move(planned));
    }
    plan.customEffectCount=count;
    if(definition.effects.empty()){
        plan.reasons.push_back("no_effects");
        anyRejected=true;
    }
    if(!definition.libraries.empty()){
        plan.reasons.push_back("library_payload_not_imported");
        anyNeeds=true;
    }
    if(anyRejected)plan.status=PlanStatus::rejected;
    else if(anyUnsupported)plan.status=PlanStatus::unsupported;
    else if(anyNeeds)plan.status=PlanStatus::needsDecision;
    else plan.status=PlanStatus::ready;
    plan.publishable=plan.status==PlanStatus::ready;
    return plan;
}
}
