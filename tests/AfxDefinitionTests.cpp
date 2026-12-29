// SPDX-License-Identifier: AGPL-3.0-only
// Bounded .afx definition/planning contracts. Everything here is offline: no
// Engine, no processor, no audio callback and no product registry is created.
#include "core/AfxDefinition.h"
#include "core/PluginChain.h"
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>
using namespace aion;
using namespace aion::afx;
namespace {
int failures=0;
void check(bool condition,const std::string& message) {
    if(condition)return;
    std::cerr<<"FAIL: "<<message<<'\n';
    ++failures;
}
template<class T>
bool contains(const std::vector<T>& values,const T& value) {
    for(const auto& item:values)if(item==value)return true;
    return false;
}
std::string join(const std::vector<std::string>& values,std::string_view separator) {
    std::string out;
    for(std::size_t i=0;i<values.size();++i){
        if(i)out+=separator;
        out+=values[i];
    }
    return out;
}
std::string effectJson(std::string_view id,std::string_view code,
                       std::string_view processor="ValidatorProcessor",
                       std::string_view parameters="[]",std::string_view extra={}) {
    std::string out="{\"name\":\""+std::string(id)+"\",\"code\":\""+std::string(code)+
        "\",\"processorName\":\""+std::string(processor)+"\",\"parameters\":"+std::string(parameters);
    if(!extra.empty())out+=","+std::string(extra);
    out+="}";
    return out;
}
std::string single(std::string_view body) {return "{"+std::string(body)+"}";}
std::string bundleJson(const std::vector<std::string>& effects,std::string_view extras={}) {
    std::vector<std::string> members;
    for(std::size_t i=0;i<effects.size();++i)
        members.push_back("\"member"+std::to_string(i)+"\":"+effects[i]);
    std::string out="{\"type\":\"ascii_looper_bundle\",\"customEffects\":{"+join(members,",")+"}";
    if(!extras.empty())out+=","+std::string(extras);
    out+="}";
    return out;
}
std::string parameterJson(std::string_view name,double defaultValue,double min,double max,double step) {
    std::ostringstream out;
    out<<"{\"name\":\""<<name<<"\",\"defaultValue\":"<<defaultValue<<",\"min\":"<<min
       <<",\"max\":"<<max<<",\"step\":"<<step<<'}';
    return out.str();
}
std::string nativeBackendExtra(std::string_view id="test.afx.validator") {
    return "\"nativeBackend\":\""+std::string(id)+"\"";
}
BackendCatalog testCatalog(bool implemented=true,std::string processor="ValidatorProcessor") {
    BackendCatalog catalog;
    catalog.entries.push_back({"test.afx.validator",std::move(processor),implemented});
    return catalog;
}
RegistryView emptyView() {
    RegistryView view;
    view.builtinLetters=signalChainCodes;
    view.reservedNames={"reverb","delay","distortion","fuzz","overdrive","machineReverb",
        "compressor","arpDelay","dusk","harmony","griz","zigZ","eq"};
    return view;
}
Definition parsedDocument(std::string_view document) {
    const auto result=parseDefinition(document);
    check(result.ok,"fixture document must parse: "+std::string(toString(result.error.code))+
          " "+result.error.detail);
    return result.definition;
}
const PlannedEffect* planned(const RegistrationPlan& plan,std::string_view id) {
    for(const auto& effect:plan.effects)if(effect.id==id)return &effect;
    return nullptr;
}
char firstFree(std::string_view used) {
    for(char code='A';code<='Z';++code)
        if(used.find(code)==std::string_view::npos)return code;
    return 0;
}

void parseErrorCase(std::string_view document,ParseErrorCode code,std::string_view label) {
    const auto result=parseDefinition(document);
    check(!result.ok,std::string(label)+": must reject");
    check(result.error.code==code,std::string(label)+": expected "+std::string(toString(code))+
          ", got "+std::string(toString(result.error.code))+" ("+result.error.detail+")");
    check(result.definition.effects.empty(),std::string(label)+": no partial candidate set");
}
void utf8Contract() {
    const std::vector<std::string> invalid={
        "\x80", "\xBF", "\xC0\xAF", "\xC1\xBF", "\xC2", "\xC2x",
        "\xE0\x80\x80", "\xED\xA0\x80", "\xEF\xBF", "\xE2\x28\xA1",
        "\xF0\x80\x80\x80", "\xF4\x90\x80\x80", "\xF5\x80\x80\x80",
        "\xF0\x90\x80", "\xFF"};
    for(const auto& bytes:invalid){
        parseErrorCase(effectJson(bytes,"Q"),ParseErrorCode::malformedJson,"invalid UTF-8 identity");
        parseErrorCase(effectJson("Valid","Q","P","[]","\""+bytes+"\":0"),
                       ParseErrorCode::malformedJson,"invalid UTF-8 unknown key");
    }
    const std::vector<std::pair<std::string,std::string>> valid={
        {"\xC2\x80","\\u0080"},{"\xDF\xBF","\\u07ff"},
        {"\xE0\xA0\x80","\\u0800"},{"\xED\x9F\xBF","\\ud7ff"},
        {"\xEE\x80\x80","\\ue000"},{"\xEF\xBF\xBF","\\uffff"},
        {"\xF0\x90\x80\x80","\\ud800\\udc00"},
        {"\xF4\x8F\xBF\xBF","\\udbff\\udfff"}};
    for(const auto& entry:valid){
        const auto raw=parseDefinition(effectJson(entry.first,"Q"));
        const auto escaped=parseDefinition(effectJson(entry.second,"Q"));
        check(raw.ok&&escaped.ok,"valid UTF-8 scalar boundaries accepted");
        if(raw.ok&&escaped.ok)
            check(raw.definition.effects[0].id==escaped.definition.effects[0].id,
                  "raw and escaped Unicode have identical identities");
    }
}
void parseErrors() {
    parseErrorCase("",ParseErrorCode::malformedJson,"empty document");
    parseErrorCase("{",ParseErrorCode::malformedJson,"truncated object");
    parseErrorCase("{\"name\":\"A\"",ParseErrorCode::malformedJson,"unterminated");
    parseErrorCase("{}x",ParseErrorCode::malformedJson,"trailing text");
    parseErrorCase("[]",ParseErrorCode::unsupportedShape,"non-object root");
    parseErrorCase("{}",ParseErrorCode::unsupportedShape,"unrecognized shape");
    parseErrorCase("{\"name\":\"A\",\"name\":\"B\",\"code\":\"Q\",\"processorName\":\"P\"}",
                   ParseErrorCode::duplicateKey,"duplicate JSON key");
    parseErrorCase("{\"name\":5,\"code\":\"Q\",\"processorName\":\"P\"}",
                   ParseErrorCode::invalidType,"numeric name");
    parseErrorCase("{\"name\":\"A\",\"code\":\"Q\",\"processorName\":\"P\",\"parameters\":\"[]\"}",
                   ParseErrorCode::invalidType,"parameters not an array");
    parseErrorCase("{\"name\":\"A\",\"code\":\"Q\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\"},{\"name\":\"x\"}]}",
                   ParseErrorCode::duplicateParameter,"duplicate parameter");
    parseErrorCase("{\"type\":\"ascii_looper_bundle\",\"customEffects\":{\"a\":"+
                   effectJson("Dup","E")+",\"b\":"+effectJson("Dup","F")+"}}",
                   ParseErrorCode::duplicateEffect,"duplicate effect identity");
    parseErrorCase(std::string("{\"type\":\"ascii_looper_bundle\",\"customEffects\":{\"a\":")+
                   "{\"id\":\"same.id\",\"name\":\"First\",\"code\":\"E\",\"processorName\":\"P\"},"+
                   "\"b\":{\"id\":\"same.id\",\"name\":\"Second\",\"code\":\"F\",\"processorName\":\"P\"}}}",
                   ParseErrorCode::duplicateEffect,"duplicate declared identity");
    parseErrorCase("{\"name\":\"A\",\"code\":\"Q\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"defaultValue\":1e999}]}",
                   ParseErrorCode::invalidValue,"unrepresentable number");
    parseErrorCase("{\"name\":\"A\",\"code\":\"Q\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"label\":\""+
                   std::string("\\ud800")+"\"}]}",ParseErrorCode::invalidValue,"lone high surrogate");
    parseErrorCase("{\"name\":\"A\",\"code\":\"Q\",\"processorName\":\"P\",\"workletCode\":5}",
                   ParseErrorCode::invalidType,"numeric workletCode");
    parseErrorCase("{\"name\":\"A\",\"code\":\"Q\",\"processorName\":\"P\",\"workletCode\":\"\"}",
                   ParseErrorCode::invalidValue,"empty workletCode");
    std::string control="{\"name\":\"A";control.push_back('\x01');
    control+="B\",\"code\":\"Q\",\"processorName\":\"P\"}";
    parseErrorCase(control,ParseErrorCode::invalidValue,"control character in identity");
    parseErrorCase("{\"type\":\"ascii_looper_bundle\",\"customEffects\":{},\"fxChainPresets\":{\"A\":1}}",
                   ParseErrorCode::invalidType,"numeric chain preset");
}
void parseBounds() {
    // Document byte limit is checked before reading.
    const std::string document=single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\"");
    Limits limits;
    limits.documentBytes=document.size();
    check(parseDefinition(document,limits).ok,"document at byte limit");
    limits.documentBytes=document.size()-1;
    const auto oversized=parseDefinition(document,limits);
    check(!oversized.ok&&oversized.error.code==ParseErrorCode::tooLarge,"document over byte limit");
    // Identity length: exact 64 bytes accepted, 65 rejected.
    std::string name64(64,'A');
    check(parseDefinition(single("\"name\":\""+name64+"\",\"code\":\"E\",\"processorName\":\"P\"")).ok,
          "effect name at 64 bytes");
    name64.push_back('A');
    const auto longName=parseDefinition(single("\"name\":\""+name64+"\",\"code\":\"E\",\"processorName\":\"P\""));
    check(!longName.ok&&longName.error.code==ParseErrorCode::limitExceeded,"effect name over 64 bytes");
    // Effects per bundle.
    std::vector<std::string> effects;
    for(unsigned i=0;i<defaultLimits.effects;++i)
        effects.push_back(effectJson("Fx"+std::to_string(i),"E"));
    const auto atEffectLimit=parseDefinition(bundleJson(effects));
    check(atEffectLimit.ok&&atEffectLimit.definition.effects.size()==defaultLimits.effects,
          "bundle at effect limit");
    effects.push_back(effectJson("Extra","F"));
    const auto overEffects=parseDefinition(bundleJson(effects));
    check(!overEffects.ok&&overEffects.error.code==ParseErrorCode::limitExceeded,
          "bundle over effect limit");
    // Parameters per effect.
    std::vector<std::string> parameters;
    for(unsigned i=0;i<defaultLimits.parameters;++i)
        parameters.push_back("{\"name\":\"p"+std::to_string(i)+"\"}");
    const auto atParameterLimit=parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":["+
                                                join(parameters,",")+"]"));
    check(atParameterLimit.ok,"effect at parameter limit");
    parameters.push_back("{\"name\":\"extra\"}");
    const auto overParameters=parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":["+
                                                   join(parameters,",")+"]"));
    check(!overParameters.ok&&overParameters.error.code==ParseErrorCode::limitExceeded,
          "effect over parameter limit");
    // Depth and node count.
    const std::string nested=single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\"}]");
    Limits depth;
    depth.depth=4;
    check(parseDefinition(nested,depth).ok,"document at depth limit");
    depth.depth=3;
    const auto tooDeep=parseDefinition(nested,depth);
    check(!tooDeep.ok&&tooDeep.error.code==ParseErrorCode::limitExceeded,"document over depth limit");
    Limits nodes;
    nodes.nodes=4;
    check(parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\""),nodes).ok,
          "document at node limit");
    nodes.nodes=3;
    const auto tooManyNodes=parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\""),nodes);
    check(!tooManyNodes.ok&&tooManyNodes.error.code==ParseErrorCode::limitExceeded,"document over node limit");
    // Worklet source and JSON string bounds.
    Limits worklet;
    worklet.workletSourceBytes=4;
    check(parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"workletCode\":\"abcd\""),worklet).ok,
          "worklet source at limit");
    const auto overWorklet=parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"workletCode\":\"abcde\""),worklet);
    check(!overWorklet.ok&&overWorklet.error.code==ParseErrorCode::limitExceeded,"worklet source over limit");
    Limits strings;
    strings.jsonStringBytes=16;
    check(parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"label\":\"1234567890123456\"}]"),strings).ok,
          "JSON string at limit");
    const auto overString=parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"label\":\"12345678901234567\"}]"),strings);
    check(!overString.ok&&overString.error.code==ParseErrorCode::limitExceeded,"JSON string over limit");
    // Library entry bound.
    Limits library;
    library.libraryEntries=1;
    const auto overLibrary=parseDefinition(
        "{\"type\":\"ascii_looper_bundle\",\"customEffects\":{},\"fxChainPresets\":{\"A\":\"QC\",\"B\":\"CQ\"}}",
        library);
    check(!overLibrary.ok&&overLibrary.error.code==ParseErrorCode::limitExceeded,
          "library over entry limit");
}
void parseSchema() {
    const std::string document=single(
        "\"name\":\"Test Gain\",\"code\":\"g\",\"processorName\":\"ValidatorProcessor\",\"color\":\"#0f0\","
        "\"parameters\":[{\"name\":\"gain\",\"label\":\"Gain\",\"defaultValue\":0.5,\"min\":0,\"max\":1,\"step\":0.01},"
        "{\"name\":\"pan\",\"defaultValue\":0,\"minValue\":-1,\"maxValue\":1,\"step\":0.1}],"
        "\"workletCode\":\"class Test {}\"");
    const auto parsed=parseDefinition(document);
    check(parsed.ok,"schema fixture parses");
    if(!parsed.ok)return;
    const auto& definition=parsed.definition;
    check(definition.kind==DefinitionKind::single,"single definition kind");
    check(definition.effects.size()==1,"one candidate");
    if(definition.effects.size()!=1)return;
    const auto& effect=definition.effects.front();
    check(effect.id=="Test Gain"&&effect.name=="Test Gain","legacy files derive identity from the name");
    check(contains(effect.notes,std::string("identity_derived_from_name")),"identity fallback noted");
    check(effect.requestedCode=="g"&&effect.requestedLetter=='G',"raw code retained, letter normalized");
    check(contains(effect.notes,std::string("code_uppercased_first_letter")),"uppercase normalization noted");
    check(effect.processorName=="ValidatorProcessor","processor identity retained");
    check(effect.color=="#0f0","presentation colour retained");
    check(effect.hasWorkletSource&&effect.workletSourceBytes==std::string("class Test {}").size()&&
          effect.workletSourceHash!=0,"worklet source recorded as size/hash evidence");
    check(contains(effect.notes,std::string("worklet_source_recorded_as_evidence")),"worklet evidence note");
    check(effect.parameters.size()==2,"two parameters");
    if(effect.parameters.size()!=2)return;
    const auto& gain=effect.parameters[0];
    check(gain.name=="gain"&&gain.label=="Gain","parameter name/label");
    check(gain.defaultValue&&*gain.defaultValue==0.5,"default value");
    check(gain.min&&*gain.min==0&&gain.max&&*gain.max==1&&gain.step&&*gain.step==0.01,
          "min/max/step resolved");
    check(!gain.minFromAlias&&gain.decisions.empty(),"complete descriptor has no decisions");
    const auto& pan=effect.parameters[1];
    check(pan.label.empty(),"missing label stays empty for name fallback");
    check(pan.min&&*pan.min==-1&&pan.max&&*pan.max==1,"minValue/maxValue aliases resolved");
    check(pan.minFromAlias&&pan.maxFromAlias,"alias provenance retained");
    check(contains(pan.notes,std::string("min_from_minValue_alias")),"min alias noted");
    check(contains(definition.notes,std::string("parse_validity_is_not_dsp_compatibility")),
          "parse validity is explicitly separate from compatibility");

    const auto missing=parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\""));
    check(missing.ok&&missing.definition.effects.front().parameters.empty(),"missing parameters normalize empty");
    check(contains(missing.definition.effects.front().notes,std::string("parameters_missing_normalized_empty")),
          "missing parameters noted");
    const auto nullParameters=parseDefinition(single("\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":null"));
    check(nullParameters.ok&&nullParameters.definition.effects.front().parameters.empty(),
          "null parameters normalize empty");
    check(contains(nullParameters.definition.effects.front().notes,std::string("parameters_null_normalized_empty")),
          "null parameters noted");

    const auto incomplete=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\"}]"));
    check(incomplete.ok,"incomplete descriptor still parses");
    if(incomplete.ok){
        const auto& parameter=incomplete.definition.effects.front().parameters.front();
        check(contains(parameter.decisions,std::string("missing_default"))&&
              contains(parameter.decisions,std::string("missing_min"))&&
              contains(parameter.decisions,std::string("missing_max"))&&
              contains(parameter.decisions,std::string("missing_step")),
              "missing descriptor fields become decisions");
    }
    const auto conflicting=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"defaultValue\":0.5,\"min\":0,\"minValue\":0.2,\"max\":1,\"step\":0.1}]"));
    check(conflicting.ok&&contains(conflicting.definition.effects.front().parameters.front().decisions,
          std::string("conflicting_min_alias")),"conflicting range aliases reported");
    const auto equalAlias=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"defaultValue\":0.5,\"min\":0,\"minValue\":0,\"max\":1,\"step\":0.1}]"));
    check(equalAlias.ok&&contains(equalAlias.definition.effects.front().parameters.front().notes,
          std::string("duplicate_min_alias_equal")),"equal aliases noted, not rejected");
    const auto outOfRange=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"defaultValue\":2,\"min\":0,\"max\":1,\"step\":0.1}]"));
    check(outOfRange.ok&&contains(outOfRange.definition.effects.front().parameters.front().decisions,
          std::string("default_out_of_range")),"default outside range reported");
    const auto degenerate=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"defaultValue\":1,\"min\":1,\"max\":1,\"step\":1}]"));
    check(degenerate.ok&&contains(degenerate.definition.effects.front().parameters.front().decisions,
          std::string("degenerate_range")),"degenerate range reported");
    const auto inverted=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"defaultValue\":0,\"min\":1,\"max\":0,\"step\":1}]"));
    check(inverted.ok&&contains(inverted.definition.effects.front().parameters.front().decisions,
          std::string("min_exceeds_max")),"inverted range reported");
    const auto badStep=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[{\"name\":\"x\",\"defaultValue\":0,\"min\":0,\"max\":1,\"step\":0}]"));
    check(badStep.ok&&contains(badStep.definition.effects.front().parameters.front().decisions,
          std::string("non_positive_step")),"non-positive step reported");

    const auto backend=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\","+nativeBackendExtra()));
    check(backend.ok&&backend.definition.effects.front().declaredBackend=="test.afx.validator",
          "declared native backend retained");
    check(!backend.definition.effects.front().hasWorkletSource,"backend file needs no worklet source");
    const auto aliasKey=parseDefinition(
        "{\"type\":\"ascii_looper_bundle\",\"customEffects\":{\"alias\":"+effectJson("Real","E")+"}}");
    check(aliasKey.ok,"bundle key fixture parses");
    if(aliasKey.ok){
        check(aliasKey.definition.effects.front().id=="Real","identity comes from name, not bundle key");
        check(contains(aliasKey.definition.effects.front().notes,std::string("bundle_key_differs_from_name")),
              "bundle key difference noted");
    }
    const auto unknownKey=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"futureKey\":{\"nested\":[1,2,3]}"));
    check(unknownKey.ok,"unknown keys are ignored for forward compatibility");
    const auto bom=parseDefinition(std::string("\xEF\xBB\xBF")+document);
    check(bom.ok,"UTF-8 BOM accepted");
    const auto nullBackend=parseDefinition(single(
        "\"name\":\"A\",\"code\":\"E\",\"processorName\":\"P\",\"nativeBackend\":null"));
    check(nullBackend.ok&&nullBackend.definition.effects.front().declaredBackend.empty(),
          "null backend means absent");
    const auto multiLetter=parseDefinition(single("\"name\":\"A\",\"code\":\"q7\",\"processorName\":\"P\""));
    check(multiLetter.ok,"multi-character code parses");
    if(multiLetter.ok){
        const auto& effect=multiLetter.definition.effects.front();
        check(effect.requestedLetter=='Q',"first letter normalized");
        check(contains(effect.notes,std::string("code_has_extra_characters")),"extra code characters noted");
    }
    // Names remain opaque native strings. The reference's JavaScript `in` and
    // property lookups reject inherited names (toString/__proto__); D1 control
    // generation must therefore use Map/own-property access, not bare objects.
    const auto prototypeNames=parseDefinition(single(
        "\"name\":\"toString\",\"code\":\"E\",\"processorName\":\"P\","
        "\"parameters\":[{\"name\":\"__proto__\",\"defaultValue\":0,\"min\":0,\"max\":1,\"step\":1}]"));
    check(prototypeNames.ok&&prototypeNames.definition.effects.front().id=="toString",
          "prototype-like names are ordinary native strings, not JavaScript properties");
    // A declared id is the stable identity; the name is display text only.
    const auto explicitId=parseDefinition(single(
        "\"id\":\"stable.effect.one\",\"name\":\"Display Name\",\"code\":\"E\",\"processorName\":\"P\""));
    check(explicitId.ok,"explicit-id fixture parses");
    if(explicitId.ok){
        const auto& effect=explicitId.definition.effects.front();
        check(effect.id=="stable.effect.one"&&effect.name=="Display Name",
              "declared identity is separate from display name");
        check(contains(effect.notes,std::string("identity_differs_from_name")),"identity/name difference noted");
        check(!contains(effect.notes,std::string("identity_derived_from_name")),
              "declared identity does not use the name fallback");
    }
}
void compatibilityContract() {
    const auto legacy=parseDefinition(single(
        "\"name\":\"Legacy\",\"code\":\"E\",\"processorName\":\"P\",\"workletCode\":\"class X {}\""));
    check(legacy.ok,"legacy fixture parses");
    check(legacy.ok&&compatibilityOf(legacy.definition.effects.front(),BackendCatalog{})==Compatibility::legacyWorklet,
          "worklet-only candidate is legacy, not native DSP");
    const auto empty=parseDefinition(single("\"name\":\"Empty\",\"code\":\"E\",\"processorName\":\"P\""));
    check(empty.ok&&compatibilityOf(empty.definition.effects.front(),BackendCatalog{})==Compatibility::noPayload,
          "metadata-only candidate has no payload");
    const auto backend=parseDefinition(single(
        "\"name\":\"Backend\",\"code\":\"E\",\"processorName\":\"ValidatorProcessor\","+nativeBackendExtra()));
    check(backend.ok,"backend fixture parses");
    if(backend.ok){
        const auto& effect=backend.definition.effects.front();
        check(compatibilityOf(effect,BackendCatalog{})==Compatibility::unavailable,
              "unknown backend is unavailable");
        check(compatibilityOf(effect,testCatalog(false))==Compatibility::unavailable,
              "unimplemented backend is unavailable");
        check(compatibilityOf(effect,testCatalog(true))==Compatibility::available,
              "implemented, matching backend is available");
        check(compatibilityOf(effect,testCatalog(true,"OtherProcessor"))==Compatibility::processorMismatch,
              "processor identity mismatch is explicit");
    }
    const auto bundle=parseDefinition(
        "{\"type\":\"ascii_looper_bundle\",\"nativeWorkletCode\":\"native bundle source\","
        "\"customEffects\":{\"a\":"+effectJson("Inner","E","P","[]","\"workletCode\":\"class Y {}\"")+"}}");
    check(bundle.ok,"bundle with native source parses");
    if(bundle.ok){
        check(bundle.definition.hasNativeWorkletCode&&bundle.definition.nativeWorkletCodeHash!=0,
              "bundle native source recorded");
        check(compatibilityOf(bundle.definition.effects.front(),BackendCatalog{})==Compatibility::legacyWorklet,
              "bundle native source does not make a member executable");
    }
}
void libraryContract() {
    const auto parsed=parseDefinition(
        "{\"type\":\"ascii_looper_bundle\",\"customEffects\":{\"a\":"+effectJson("Inner","E")+"},"
        "\"fxChainPresets\":{\"Chain A\":\"QC\",\"Chain B\":\"CQ\"},"
        "\"globalPresets\":{\"Global A\":{\"chain\":\"QC\",\"active\":{\"eq\":true},\"params\":{}}},"
        "\"effectPresets\":{\"eq\":{\"P1\":{}},\"harmony\":{\"P1\":{}},\"mystery\":{\"P1\":{}}}}");
    check(parsed.ok,"library bundle parses");
    if(!parsed.ok)return;
    const auto& libraries=parsed.definition.libraries;
    check(libraries.size()==5,"all library payloads reported");
    bool chain=false,global=false,eq=false,harmony=false,unknown=false;
    for(const auto& library:libraries){
        if(library.name=="fxChainPresets"&&library.entries==2&&
           library.kind==LibraryReference::Kind::chainPresets){chain=true;}
        if(library.name=="globalPresets"&&library.entries==1){global=true;}
        if(library.name=="eq"&&library.status==LibraryReference::Status::referenceOnly){eq=true;}
        if(library.name=="harmony"&&library.status==LibraryReference::Status::deferredOwnerDecision){harmony=true;}
        if(library.name=="mystery"&&library.status==LibraryReference::Status::unknownTarget){unknown=true;}
    }
    check(chain&&global&&eq&&harmony&&unknown,"library references and statuses preserved");
    const auto invalid=parseDefinition(
        "{\"type\":\"ascii_looper_bundle\",\"customEffects\":{\"a\":"+effectJson("Inner","E")+"},"
        "\"globalPresets\":{\"Bad\":{\"chain\":\"QC\",\"active\":[]}}}");
    check(!invalid.ok&&invalid.error.code==ParseErrorCode::invalidValue,
          "malformed global preset rejects the whole bundle");
    check(invalid.definition.effects.empty(),"rejected bundle exposes no partial members");
}
void plannerContract() {
    const BackendCatalog catalog=testCatalog();
    // A file-defined letter outside the built-in catalog survives planning.
    const std::string readyDocument=single(
        "\"name\":\"Test Gain\",\"code\":\"E\",\"processorName\":\"ValidatorProcessor\","
        "\"parameters\":["+parameterJson("gain",0.5,0,1,0.01)+"],"+nativeBackendExtra());
    const auto ready=parseDefinition(readyDocument);
    check(ready.ok,"ready fixture parses");
    if(ready.ok){
        check(signalChainCodes.find('E')==std::string_view::npos,
              "E is outside the built-in catalogue, so this proves no permanent whitelist");
        const auto plan=planRegistration(ready.definition,emptyView(),catalog);
        check(plan.status==PlanStatus::ready&&plan.publishable,"valid native candidate is plan-ready");
        check(plan.effects.size()==1,"one planned effect");
        if(!plan.effects.empty()){
            check(plan.effects.front().assignedLetter=='E',"custom letter assigned");
            check(plan.effects.front().compatibility==Compatibility::available,"available compatibility");
            check(plan.customEffectCount==1,"planned registry count");
        }
        // A single letter conflict cannot prompt, so it needs a decision.
        const auto conflict=parseDefinition(single(
            "\"name\":\"Conflict\",\"code\":\"Q\",\"processorName\":\"ValidatorProcessor\","
            "\"parameters\":["+parameterJson("gain",0.5,0,1,0.01)+"],"+nativeBackendExtra()));
        check(conflict.ok,"conflict fixture parses");
        if(conflict.ok){
            const auto plan=planRegistration(conflict.definition,emptyView(),catalog);
            check(plan.status==PlanStatus::needsDecision&&!plan.publishable,
                  "single conflict needs a decision, never a silent assignment");
            check(plan.effects.front().assignedLetter==0,"no letter silently assigned");
            check(plan.effects.front().suggestedLetter==firstFree(signalChainCodes),
                  "free letter reported for the user decision");
            check(contains(plan.effects.front().reasons,std::string("letter_in_use")),
                  "letter conflict reason");
        }
    }
    // Bundle auto-assignment matches the reference skipPrompt path.
    const auto bundle=parseDefinition(bundleJson({
        effectJson("Alpha","E","ValidatorProcessor","["+parameterJson("gain",0.5,0,1,0.01)+"]",nativeBackendExtra()),
        effectJson("Beta","Q","ValidatorProcessor","["+parameterJson("gain",0.5,0,1,0.01)+"]",nativeBackendExtra()),
        effectJson("Gamma","E","ValidatorProcessor","["+parameterJson("gain",0.5,0,1,0.01)+"]",nativeBackendExtra())
    }));
    check(bundle.ok,"bundle fixture parses");
    if(bundle.ok){
        const auto plan=planRegistration(bundle.definition,emptyView(),catalog);
        check(plan.status==PlanStatus::ready,"bundle of available effects is plan-ready");
        check(plan.effects.size()==3,"three planned effects");
        if(plan.effects.size()==3){
            check(plan.effects[0].assignedLetter=='E'&&!plan.effects[0].letterReassigned,"first letter kept");
            check(plan.effects[1].assignedLetter=='I'&&plan.effects[1].letterReassigned,
                  "built-in collision reassigned to the next free letter");
            check(plan.effects[2].assignedLetter=='J'&&plan.effects[2].letterReassigned,
                  "planned-letter collision reassigned in order");
        }
    }
    // One unsupported member keeps the whole bundle unpublishable.
    const auto mixed=parseDefinition(bundleJson({
        effectJson("Native","E","ValidatorProcessor","["+parameterJson("gain",0.5,0,1,0.01)+"]",nativeBackendExtra()),
        effectJson("Legacy","F","P","[]","\"workletCode\":\"class Z {}\"")
    }));
    check(mixed.ok,"mixed bundle parses");
    if(mixed.ok){
        const auto plan=planRegistration(mixed.definition,emptyView(),catalog);
        check(plan.status==PlanStatus::unsupported&&!plan.publishable,
              "mixed bundle is unsupported as a whole");
        check(plan.effects.size()==2,"both members diagnosed");
        if(plan.effects.size()==2){
            check(plan.effects[0].status==MemberStatus::ready,"native member is individually ready");
            check(plan.effects[1].status==MemberStatus::unsupported,"legacy member unsupported");
            check(contains(plan.effects[1].reasons,std::string("legacy_worklet_not_native_dsp")),
                  "legacy worklet reason");
        }
    }
    // Capacity is checked before publication; the whole bundle fails.
    const auto capacityBundle=parseDefinition(bundleJson({
        effectJson("One","E","ValidatorProcessor","["+parameterJson("gain",0.5,0,1,0.01)+"]",nativeBackendExtra()),
        effectJson("Two","F","ValidatorProcessor","["+parameterJson("gain",0.5,0,1,0.01)+"]",nativeBackendExtra())
    }));
    if(capacityBundle.ok){
        RegistryView view=emptyView();
        view.maxCustomEffects=1;
        const auto plan=planRegistration(capacityBundle.definition,view,catalog);
        check(plan.status==PlanStatus::rejected&&!plan.publishable,"capacity failure rejects the bundle");
        check(plan.effects[0].status==MemberStatus::ready,"first member accepted before capacity");
        check(plan.effects[1].status==MemberStatus::rejected&&
              contains(plan.effects[1].reasons,std::string("capacity")),"second member rejected on capacity");
        check(plan.customEffectCount==1,"registry count stops at capacity");
    }
    // Reserved built-in name without a same-name replacement.
    const auto reserved=parseDefinition(single(
        "\"name\":\"eq\",\"code\":\"E\",\"processorName\":\"ValidatorProcessor\","+nativeBackendExtra()));
    if(reserved.ok){
        const auto plan=planRegistration(reserved.definition,emptyView(),catalog);
        check(plan.status==PlanStatus::rejected&&plan.effects.front().status==MemberStatus::rejected,
              "reserved built-in name rejected");
        check(contains(plan.effects.front().reasons,std::string("reserved_name")),"reserved name reason");
    }
    // Replacement by name keeps the identity and may keep its letter.
    RegistryView replaceView=emptyView();
    replaceView.customEffects.push_back({"Test Gain",'Y'});
    if(ready.ok){
        const auto plan=planRegistration(ready.definition,replaceView,catalog);
        check(plan.status==PlanStatus::ready,"same-name replacement is allowed");
        check(plan.effects.front().replacesExisting,"replacement reported");
        check(plan.effects.front().assignedLetter=='E',"new free letter assigned");
        check(plan.customEffectCount==1,"replacement does not grow the registry");
    }
    // Renaming display text with the same stable id is still a replacement.
    const auto renamed=parseDefinition(single(
        "\"id\":\"stable.effect.one\",\"name\":\"Renamed Display\",\"code\":\"Y\",\"processorName\":\"ValidatorProcessor\","
        "\"parameters\":["+parameterJson("gain",0.5,0,1,0.01)+"],"+nativeBackendExtra()));
    if(renamed.ok){
        RegistryView renameView=emptyView();
        renameView.customEffects.push_back({"stable.effect.one",'Y'});
        const auto plan=planRegistration(renamed.definition,renameView,catalog);
        check(plan.effects.front().replacesExisting&&plan.customEffectCount==1,
              "same identity with a new display name replaces instead of duplicating");
        check(plan.effects.front().assignedLetter=='Y',"replacement keeps its requested letter");
    }
    const auto reservedDisplay=parseDefinition(single(
        "\"id\":\"custom.eq\",\"name\":\"eq\",\"code\":\"E\",\"processorName\":\"ValidatorProcessor\","+
        nativeBackendExtra()));
    if(reservedDisplay.ok){
        const auto plan=planRegistration(reservedDisplay.definition,emptyView(),catalog);
        check(plan.status==PlanStatus::rejected&&
              contains(plan.effects.front().reasons,std::string("reserved_display_name")),
              "display name cannot impersonate a factory effect");
        auto existingView=emptyView();
        existingView.customEffects.push_back({"custom.eq",'E'});
        const auto replacement=planRegistration(reservedDisplay.definition,existingView,catalog);
        check(replacement.status==PlanStatus::rejected&&!replacement.publishable&&
              contains(replacement.effects.front().reasons,std::string("reserved_display_name")),
              "replacement display name cannot impersonate a factory effect");
    }
    // Replacement that requests its own current letter keeps it.
    const auto sameLetter=parseDefinition(single(
        "\"name\":\"Test Gain\",\"code\":\"Y\",\"processorName\":\"ValidatorProcessor\","
        "\"parameters\":["+parameterJson("gain",0.5,0,1,0.01)+"],"+nativeBackendExtra()));
    if(sameLetter.ok){
        const auto plan=planRegistration(sameLetter.definition,replaceView,catalog);
        check(plan.effects.front().assignedLetter=='Y'&&!plan.effects.front().letterReassigned,
              "same-name replacement keeps its own letter");
    }
    // Exhaustion: all 26 letters occupied.
    RegistryView exhausted=emptyView();
    exhausted.builtinLetters="";
    exhausted.reservedNames.clear();
    for(char code='A';code<='Z';++code)
        exhausted.customEffects.push_back({std::string("Existing ")+code,code});
    const auto exhaustionBundle=parseDefinition(bundleJson({effectJson("New","A")}));
    if(exhaustionBundle.ok){
        const auto plan=planRegistration(exhaustionBundle.definition,exhausted,BackendCatalog{});
        check(plan.status==PlanStatus::rejected&&
              contains(plan.effects.front().reasons,std::string("no_free_letter")),
              "bundle exhaustion rejects the document");
    }
    const auto exhaustionSingle=parseDefinition(single(
        "\"name\":\"New\",\"code\":\"A\",\"processorName\":\"ValidatorProcessor\","
        "\"parameters\":["+parameterJson("gain",0.5,0,1,0.01)+"],"+nativeBackendExtra()));
    if(exhaustionSingle.ok){
        const auto plan=planRegistration(exhaustionSingle.definition,exhausted,testCatalog());
        check(plan.status==PlanStatus::needsDecision&&plan.effects.front().suggestedLetter==0,
              "single exhaustion needs a decision with no suggestion");
    }
    // Invalid letter never reaches a plan.
    const auto invalidLetter=parseDefinition(single("\"name\":\"Digit\",\"code\":\"1\",\"processorName\":\"P\""));
    if(invalidLetter.ok){
        check(contains(invalidLetter.definition.effects.front().notes,std::string("code_has_no_ascii_letter")),
              "non-letter code noted at parse");
        const auto plan=planRegistration(invalidLetter.definition,emptyView(),BackendCatalog{});
        check(plan.effects.front().status==MemberStatus::rejected&&
              contains(plan.effects.front().reasons,std::string("invalid_letter")),
              "non-letter code rejected by planning");
        check(plan.customEffectCount==0,"rejected member is not counted in the planned registry");
    }
    // Processor identity mismatch and unknown backend.
    const auto mismatch=parseDefinition(single(
        "\"name\":\"Mismatch\",\"code\":\"E\",\"processorName\":\"ValidatorProcessor\","+nativeBackendExtra()));
    if(mismatch.ok){
        const auto plan=planRegistration(mismatch.definition,emptyView(),testCatalog(true,"OtherProcessor"));
        check(plan.status==PlanStatus::needsDecision&&
              contains(plan.effects.front().reasons,std::string("processor_identity_mismatch")),
              "processor mismatch needs a decision");
    }
    const auto unknownBackend=parseDefinition(single(
        "\"name\":\"Unknown\",\"code\":\"E\",\"processorName\":\"P\","
        "\"nativeBackend\":\"missing.backend\""));
    if(unknownBackend.ok){
        const auto plan=planRegistration(unknownBackend.definition,emptyView(),BackendCatalog{});
        check(plan.status==PlanStatus::unsupported&&
              contains(plan.effects.front().reasons,std::string("native_backend_unavailable")),
              "unknown backend unsupported, never ready");
    }
    // Library payloads are reported, not imported.
    const auto libraryBundle=parseDefinition(
        "{\"type\":\"ascii_looper_bundle\",\"customEffects\":{\"a\":"+
        effectJson("Test Gain","E","ValidatorProcessor","["+parameterJson("gain",0.5,0,1,0.01)+"]",nativeBackendExtra())+
        "},\"fxChainPresets\":{\"Chain\":\"QC\"}}");
    if(libraryBundle.ok){
        const auto plan=planRegistration(libraryBundle.definition,emptyView(),catalog);
        check(plan.status==PlanStatus::needsDecision&&!plan.publishable,
              "library payload keeps the plan unpublishable");
        check(contains(plan.reasons,std::string("library_payload_not_imported")),
              "library payload reported");
    }
    // Inconsistent or invalid supplied registries.
    RegistryView duplicateView=emptyView();
    duplicateView.customEffects.push_back({"First",'E'});
    duplicateView.customEffects.push_back({"Second",'E'});
    if(ready.ok){
        const auto plan=planRegistration(ready.definition,duplicateView,catalog);
        check(plan.status==PlanStatus::rejected&&
              contains(plan.reasons,std::string("invalid_registry_ambiguity")),
              "duplicate registry letters rejected");
    }
    RegistryView malformedView=emptyView();
    malformedView.customEffects.push_back({"NoLetter",0});
    if(ready.ok){
        const auto plan=planRegistration(ready.definition,malformedView,catalog);
        check(plan.status==PlanStatus::rejected&&
              contains(plan.reasons,std::string("invalid_registry_entry")),
              "registry entry without a letter rejected");
    }
    // Empty and hand-built duplicate definitions.
    const auto emptyPlan=planRegistration(Definition{},emptyView(),catalog);
    check(emptyPlan.status==PlanStatus::rejected&&
          contains(emptyPlan.reasons,std::string("no_effects")),"empty definition rejected");
    const auto libraryOnly=parseDefinition(
        "{\"type\":\"ascii_looper_bundle\",\"fxChainPresets\":{\"Chain\":\"QC\"}}");
    check(libraryOnly.ok,"library-only bundle parses");
    if(libraryOnly.ok){
        const auto plan=planRegistration(libraryOnly.definition,emptyView(),catalog);
        check(plan.status==PlanStatus::rejected&&
              contains(plan.reasons,std::string("no_effects")),
              "library-only bundle is reported, not treated as a registration");
    }
    Definition duplicateDefinition;
    if(ready.ok){
        duplicateDefinition.effects.push_back(ready.definition.effects.front());
        duplicateDefinition.effects.push_back(ready.definition.effects.front());
        const auto plan=planRegistration(duplicateDefinition,emptyView(),catalog);
        check(plan.status==PlanStatus::rejected&&
              contains(plan.effects[1].reasons,std::string("duplicate_identity")),
              "duplicate identity in a supplied definition rejected");
    }
    // Deterministic, immutable planning.
    if(ready.ok){
        const auto first=planRegistration(ready.definition,emptyView(),catalog);
        const auto second=planRegistration(ready.definition,emptyView(),catalog);
        check(first.status==second.status&&first.publishable==second.publishable&&
              first.effects.size()==second.effects.size()&&
              first.effects.front().assignedLetter==second.effects.front().assignedLetter,
              "planning is deterministic");
    }
}
void pluginChainContract() {
    namespace pc = aion::plugin_chain;
    pc::Plan plan;
    check(pc::parse("qC[c1]T[C1]d[dark_2]Q", plan) &&
          plan.text()=="QC[C1]T[C1]D[DARK_2]" && plan.size==7,
          "Bracketed instances preserve order and native letters remain unique");
    const auto saved=plan;
    pc::Alias comp, dark;
    check(pc::parseAlias("C1", comp) && pc::parseAlias("dark_2", dark),"Library aliases normalize");
    pc::LibraryEntry library[]={{comp,81,false},{dark,29,false}};
    pc::Bindings ids{};
    check(pc::resolve(plan,library,ids).error==pc::Error::none &&
          ids[1]==0 && ids[2]==81 && ids[4]==81 && ids[6]==29,
          "Repeated placements have separate slots referencing the same effect");
    const auto original=ids;
    library[1].instrument=true;
    check(pc::resolve(plan,library,ids).error==pc::Error::instrument && ids==original,
          "Reject instruments in an insert chain atomically");
    library[1]=library[0];
    check(pc::resolve(plan,library,ids).error==pc::Error::ambiguousAlias && ids==original,
          "Reject ambiguous references");
    const auto missing=pc::resolve(plan,{},ids);
    check(missing.error==pc::Error::unknownAlias && missing.slot==2 && ids==original,
          "Missing plugin is never decoded as a native effect");
    for (auto bad : {"Q[C1", "[]", "Q[C1]]", "[[C1]]", "Q[1]", "Q[../C1]", "Q[FX 1]",
                     "Q[ABCDEFGHIJKLMNOPQ]", "Q[C1]?", "Q[FX]E"}) {
        check(!pc::parse(bad,plan) && plan==saved,"Rejected chain keeps the prior plan");
    }
    check(pc::parse("Q[C1",plan).offset==1 && pc::parse("Q[C1]!",plan).offset==5,
          "Report exact error offsets");
    check(pc::parse("E[E]D",plan,signalChainLetterBit('E')) && plan.text()=="E[E]D",
          "Registered file effect and plugin alias stay distinct");
    for (const auto& preset : factoryChainPresets)
        check(pc::parse(preset.order,plan) && plan.text()==normalizedSignalChain(preset.order).text(),
              "Regular factory orders unchanged");
    check(pc::parse("",plan) && plan.size==0,"Preserve intentionally empty editor chains");
    std::string full;
    for (unsigned i=0;i<pc::Plan::maxExternal;++i) full+="[C1]";
    check(pc::parse(full,plan) && plan.size==pc::Plan::maxExternal,"External placement limit");
    check(pc::parse(full+"[C1]",plan).error==pc::Error::tooManyPlugins && plan.text()==full,
          "No silent truncation on plugin overflow");
    check(pc::parse(std::string(257,'Q'),plan).error==pc::Error::tooLong && plan.text()==full,
          "Bound text before parsing");
    check(pc::parse("ABCDEFGHIJKLMNOPQ",plan,0x03ffffffu).error==pc::Error::tooManyLetters,
          "Native capacity remains independent");
    std::uint32_t inputLetters=0;
    for(const char code:std::string_view("QCDTFBKZG"))
        inputLetters|=signalChainLetterBit(code);
    pc::Plan repeated;
    check(pc::parseWithRepeatedLetters("Q[c1]C[C1]Q",repeated,inputLetters,4,16)
          &&repeated.text()=="Q[C1]C[C1]Q"&&repeated.size==5,
          "Input chain keeps repeated native placements alongside bracketed aliases");
    pc::Bindings repeatedIds{};
    check(pc::resolve(repeated,std::span<const pc::LibraryEntry>(&library[0],1),repeatedIds).error
              ==pc::Error::none
          &&repeatedIds[1]==81&&repeatedIds[3]==81,
          "Repeated input native occurrences resolve independently from hosted placements");
    check(pc::parseWithRepeatedLetters("QQQQQ",repeated,inputLetters,4,16).error==pc::Error::tooManyLetters
          &&pc::parseWithRepeatedLetters("A",repeated,inputLetters,4,16).error==pc::Error::invalidLetter
          &&pc::parseWithRepeatedLetters("Q[C1]",repeated,inputLetters,4,16).error==pc::Error::none,
          "Input chain parser enforces native, backend and bracket bounds");
}
void noMutationContract() {
    const Definition definition=parsedDocument(single(
        "\"name\":\"Test Gain\",\"code\":\"E\",\"processorName\":\"ValidatorProcessor\","
        "\"parameters\":["+parameterJson("gain",0.5,0,1,0.01)+"],"+nativeBackendExtra()));
    RegistryView view=emptyView();
    view.customEffects.push_back({"Existing",'Y'});
    view.reservedLetters="H";
    const std::string builtin(view.builtinLetters);
    const std::string reserved(view.reservedLetters);
    const std::string free(view.freeLetters);
    const std::vector<std::string> names=view.reservedNames;
    const std::vector<RegistryEntry> entries=view.customEffects;
    const unsigned capacity=view.maxCustomEffects;
    const BackendCatalog catalog=testCatalog();
    const std::string backendId=catalog.entries.front().id;
    const std::string backendProcessor=catalog.entries.front().processorName;
    const bool backendImplemented=catalog.entries.front().implemented;
    const auto plan=planRegistration(definition,view,catalog);
    check(plan.status==PlanStatus::ready,"planning fixture is ready");
    check(std::string(view.builtinLetters)==builtin&&std::string(view.reservedLetters)==reserved&&
          std::string(view.freeLetters)==free,"planning does not edit the registry view strings");
    check(view.reservedNames==names,"planning does not edit reserved names");
    check(view.customEffects.size()==entries.size(),"planning does not add registry entries");
    for(std::size_t i=0;i<entries.size();++i)
        check(view.customEffects[i].id==entries[i].id&&view.customEffects[i].letter==entries[i].letter,
              "planning does not edit registry entries");
    check(view.maxCustomEffects==capacity,"planning does not edit capacity");
    check(catalog.entries.size()==1&&catalog.entries.front().id==backendId&&
          catalog.entries.front().processorName==backendProcessor&&
          catalog.entries.front().implemented==backendImplemented,"planning does not edit the backend catalog");
    // Built-in product identities and chain presets are untouched.
    check(signalChainCodes=="BVDTFOCKQAZGH","built-in code catalog unchanged");
    check(defaultSignalChain=="QCATFODBVKZG","default signal chain unchanged");
    check(factoryChainPresets.size()==27,"factory chain preset count unchanged");
    check(factoryChainPresets.front().name=="Vocal Air"&&factoryChainPresets.front().order=="CQATFODBVKZG"&&
          factoryChainPresets.back().name=="Master Glue"&&factoryChainPresets.back().order=="QCG",
          "factory chain presets unchanged");
    check(normalizedSignalChain("qcatfodbvkzg").text()=="QCATFODBVKZG","chain normalization unchanged");
    // A rejected plan and a malformed document leave the same evidence intact.
    RegistryView rejectedView=emptyView();
    rejectedView.customEffects.push_back({"Bad",'E'});
    rejectedView.customEffects.push_back({"Also Bad",'E'});
    const auto rejected=planRegistration(definition,rejectedView,catalog);
    check(rejected.status==PlanStatus::rejected,"rejected-plan fixture is rejected");
    check(rejectedView.customEffects.size()==2&&rejectedView.customEffects[0].id=="Bad"&&
          rejectedView.customEffects[1].letter=='E',"rejected planning does not edit the registry view");
    const auto malformed=parseDefinition("{not json");
    check(!malformed.ok,"malformed fixture is rejected");
    check(signalChainCodes=="BVDTFOCKQAZGH"&&defaultSignalChain=="QCATFODBVKZG"&&
          factoryChainPresets.size()==27,"rejected parsing does not edit built-in catalogs");
}
std::string numberText(const std::optional<double>& value) {
    if(!value)return "-";
    std::ostringstream out;
    out<<*value;
    return out.str();
}
std::string libraryStatus(const LibraryReference& library) {
    switch(library.status){
    case LibraryReference::Status::referenceOnly:return "reference_only";
    case LibraryReference::Status::deferredOwnerDecision:return "deferred_owner_decision";
    case LibraryReference::Status::unknownTarget:return "unknown_target";
    }
    return "unknown";
}
void oracle(int argc,char** argv) {
    std::string document((std::istreambuf_iterator<char>(std::cin)),std::istreambuf_iterator<char>());
    const auto parsed=parseDefinition(document);
    if(!parsed.ok){
        std::cout<<"err\t"<<toString(parsed.error.code)<<"\t"<<parsed.error.offset<<"\t"
                 <<parsed.error.detail<<'\n';
        return;
    }
    RegistryView view;
    if(argc>2)view.builtinLetters=argv[2];
    view.reservedNames={};
    if(argc>3){
        const std::string spec=argv[3];
        std::size_t start=0;
        while(start<=spec.size()){
            const auto end=spec.find(';',start);
            const auto item=spec.substr(start,end==std::string::npos?std::string::npos:end-start);
            if(!item.empty()){
                const auto equals=item.find('=');
                if(equals!=std::string::npos&&equals+1<item.size()){
                    char letter=item[equals+1];
                    if(letter>='a'&&letter<='z')letter=static_cast<char>(letter-'a'+'A');
                    view.customEffects.push_back({item.substr(0,equals),letter});
                }
            }
            if(end==std::string::npos)break;
            start=end+1;
        }
    }
    BackendCatalog catalog;
    if(argc>4){
        const std::string spec=argv[4];
        std::size_t start=0;
        while(start<=spec.size()){
            const auto end=spec.find(';',start);
            const auto item=spec.substr(start,end==std::string::npos?std::string::npos:end-start);
            if(!item.empty()){
                const auto first=item.find(':');
                const auto last=item.rfind(':');
                if(first!=std::string::npos&&last!=std::string::npos&&first!=last)
                    catalog.entries.push_back({item.substr(0,first),item.substr(first+1,last-first-1),
                                               item.substr(last+1)!="0"});
            }
            if(end==std::string::npos)break;
            start=end+1;
        }
    }
    const auto plan=planRegistration(parsed.definition,view,catalog);
    std::cout<<"kind\t"<<(parsed.definition.kind==DefinitionKind::bundle?"bundle":"single")<<'\n';
    for(std::size_t i=0;i<parsed.definition.effects.size();++i){
        const auto& effect=parsed.definition.effects[i];
        const auto& member=plan.effects[i];
        std::vector<std::string> parameters;
        for(const auto& parameter:effect.parameters)
            parameters.push_back(parameter.name+"="+numberText(parameter.defaultValue)+"/"+
                numberText(parameter.min)+"/"+numberText(parameter.max)+"/"+
                numberText(parameter.step));
        std::cout<<"fx\t"<<effect.id<<'\t'<<(effect.requestedLetter?effect.requestedLetter:'-')<<'\t'
                 <<toString(member.compatibility)<<'\t'<<toString(member.status)<<'\t'
                 <<(member.assignedLetter?member.assignedLetter:'-')<<'\t'
                 <<(member.replacesExisting?1:0)<<'\t'<<join(parameters,";")<<'\t'<<effect.name<<'\n';
    }
    for(const auto& library:parsed.definition.libraries)
        std::cout<<"lib\t"<<library.name<<'\t'<<library.entries<<'\t'<<libraryStatus(library)<<'\n';
    std::cout<<"plan\t"<<toString(plan.status)<<'\t'<<(plan.publishable?1:0)<<'\n';
}
}
int main(int argc,char** argv) {
    if(argc>1&&std::string(argv[1])=="plan"){
        oracle(argc,argv);
        return failures?1:0;
    }
    parseErrors();
    utf8Contract();
    parseBounds();
    parseSchema();
    compatibilityContract();
    libraryContract();
    plannerContract();
    pluginChainContract();
    noMutationContract();
    if(failures){
        std::cerr<<failures<<" failure(s)\n";
        return 1;
    }
    std::cout<<"PASS bounded .afx parser/planner: limits, schema separation, "
               "all-or-nothing planning, immutable registry\n";
    std::cout<<"PASS plugin chain parser/resolver: bracketed aliases, placement "
               "limits, immutable resolution\n";
    return 0;
}
