#include "ui/WebEditor.h"
#include "UiData.h"
#include <cstring>
#if JUCE_WINDOWS
#include <windows.h>
#include <string>
namespace {
constexpr const wchar_t* offlineArgumentsVariable = L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS";
} // namespace
#endif
AionWebEditor::ScopedOfflineWebViewOptions::ScopedOfflineWebViewOptions(AionProcessor& owner)
    : options(AionWebEditor::options(owner)) {
#if JUCE_WINDOWS
    // WebView2 performs SmartScreen and background network lookups even for the
    // embedded https://juce.backend resource provider. On an offline host those
    // lookups can stall navigation before the local page loads. This editor
    // serves every resource from its archive, so append the documented
    // offline-safe switches while preserving any caller/test browser arguments.
    // JUCE 9's WebView2 options expose no additional-arguments field, so the
    // environment variable is read synchronously by CreateCoreWebView2Environment
    // during browser construction; the destructor restores it immediately after.
    ::SetLastError(ERROR_SUCCESS);
    const DWORD needed = ::GetEnvironmentVariableW(offlineArgumentsVariable, nullptr, 0);
    if (needed > 0) {
        std::wstring value(needed, L'\0');
        const DWORD read = ::GetEnvironmentVariableW(offlineArgumentsVariable, value.data(), needed);
        if (read > 0 && read < needed) {
            previous = juce::String(value.c_str());
            hadPrevious = true;
        }
    } else if (::GetLastError() != ERROR_ENVVAR_NOT_FOUND) {
        hadPrevious = true; // Present but empty.
    }
    auto arguments = previous;
    bool append = false;
    for (const auto* flag : {"--disable-background-networking",
            "--disable-features=msSmartScreenProtection"}) {
        if (!arguments.contains(flag)) {
            if (arguments.isNotEmpty()) arguments += " ";
            arguments += flag;
            append = true;
        }
    }
    if (append) {
        changed = true;
        (void)::SetEnvironmentVariableW(offlineArgumentsVariable,
                                        arguments.toWideCharPointer());
    }
#endif
}
AionWebEditor::ScopedOfflineWebViewOptions::~ScopedOfflineWebViewOptions() {
#if JUCE_WINDOWS
    if (!changed) return;
    if (hadPrevious)
        (void)::SetEnvironmentVariableW(offlineArgumentsVariable,
                                        previous.toWideCharPointer());
    else
        (void)::SetEnvironmentVariableW(offlineArgumentsVariable, nullptr);
#endif
}
std::optional<juce::WebBrowserComponent::Resource> AionWebEditor::resource(const juce::String& request) {
    const auto path = request == "/" ? juce::String("index.html") : request.substring(1);
    if (path.contains("..") || path.containsChar('\\') || path.containsChar('%') || path.containsChar('?')) return std::nullopt;
    juce::MemoryInputStream memory(AionUi::originalui_zip, AionUi::originalui_zipSize, false);
    juce::ZipFile archive(memory);
    const int index = archive.getIndexOfFileName(path, false);
    if (index < 0) return std::nullopt;
    std::unique_ptr<juce::InputStream> stream(archive.createStreamForEntry(index));
    if (!stream) return std::nullopt;
    juce::MemoryBlock data; stream->readIntoMemoryBlock(data);
    juce::String mime = "application/octet-stream";
    if (path.endsWith(".html")) {
        mime = "text/html";
        auto html = juce::String::fromUTF8(static_cast<const char*>(data.getData()), static_cast<int>(data.getSize()));
        // Runtime-only preview policy. Embedded source bytes remain untouched.
        // No legacy inline handlers, CDN imports, AudioContext or Worklets execute.
        html = html.replaceFirstOccurrenceOf("<head>", "<head><meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; script-src 'none'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; font-src 'self'; connect-src 'none'; base-uri 'none'; form-action 'none'\">");
        data.replaceAll(html.toRawUTF8(), static_cast<size_t>(html.getNumBytesAsUTF8()));
    } else if (path.endsWith(".css")) mime = "text/css";
    else if (path.endsWith(".js")) mime = "text/javascript";
    else if (path.endsWith(".ico")) mime = "image/x-icon";
    std::vector<std::byte> bytes(data.getSize());
    std::memcpy(bytes.data(), data.getData(), data.getSize());
    return juce::WebBrowserComponent::Resource{std::move(bytes), mime};
}
juce::WebBrowserComponent::Options AionWebEditor::options(AionProcessor& processor) {
    auto settings = juce::WebBrowserComponent::Options{}
        .withNativeIntegrationEnabled()
        .withNativeFunction("aionRequest", [&processor](const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion done) {
            auto result=processor.request(args);
            // JUCE escapes each backslash with String::replace, repeatedly
            // copying the entire completion. Large nested/quoted snapshots make
            // that path quadratic. An ASCII base64 envelope has no backslashes
            // or apostrophes, so the framework's escaping stays linear. Encode
            // once at round-trip precision; the bridge restores UTF-8/JSON.
            // Untagged direct calls retain their historical object reply.
            if(result["_aionSession"].isString()){
                const auto json=juce::JSON::toString(result,true,17);
                done("aion-json-v1:"+juce::Base64::toBase64(json.toRawUTF8(),static_cast<size_t>(json.getNumBytesAsUTF8())));
                return;
            }
            done(result);
        })
        .withResourceProvider(resource)
        .withUserScript(juce::String::fromUTF8(AionUi::bridge_js, AionUi::bridge_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::loopview_js, AionUi::loopview_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::controls_js, AionUi::controls_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::midiview_js, AionUi::midiview_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::midi_js, AionUi::midi_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::equalizer_js, AionUi::equalizer_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::compressor_js, AionUi::compressor_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::drive_js, AionUi::drive_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::arp_js, AionUi::arp_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::delay_js, AionUi::delay_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::reverb_js, AionUi::reverb_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::dusk_js, AionUi::dusk_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::zigz_js, AionUi::zigz_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::griz_js, AionUi::griz_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::signalchain_js, AionUi::signalchain_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::afx_js, AionUi::afx_jsSize))
        .withUserScript(juce::String::fromUTF8(AionUi::looper_js, AionUi::looper_jsSize));
   #if JUCE_WINDOWS
    // Browser owns explicit blank/document hide/show navigation. Disable only
    // JUCE's history-based implementation, not unloading or cancellation.
    settings = settings.withBackend(juce::WebBrowserComponent::Options::Backend::webview2)
                       .withKeepPageLoadedWhenBrowserIsHidden();
   #endif
    return settings;
}
AionWebEditor::AionWebEditor(AionProcessor& owner)
    : AudioProcessorEditor(owner), owner(owner), browser(owner,ScopedOfflineWebViewOptions(owner)) {
    addAndMakeVisible(browser); setResizable(true, true); setSize(1200, 800);
    browser.goToURL(juce::WebBrowserComponent::getResourceProviderRoot());
}
AionWebEditor::~AionWebEditor() {owner.releaseStutter();owner.cancelExport();owner.cancelMasterRecordChooser();owner.cancelReaperExportChooser();owner.cancelLoadChooser();owner.cancelSamplerChooser();owner.cancelMidiLearn();owner.cancelAfxChooser();owner.cancelProjectSaveChooser();owner.cancelProjectOpenChooser();}
void AionWebEditor::resized() { browser.setBounds(getLocalBounds()); }
