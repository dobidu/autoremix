#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// OrtLoader — Phase 34.5-07 (REVIEW R-29)
//
// ONNX Runtime ships inside each plugin bundle, next to the plugin binary.
// The C++ API is built with ORT_API_MANUAL_INIT, so nothing touches the ORT
// library at static-init time; ensure_ort_loaded() must run before the first
// Ort:: call.
//
//   Linux / macOS: the binary's RUNPATH ($ORIGIN / @loader_path/../Frameworks)
//                  already finds the bundled library; only InitApi() is left.
//   Windows:       onnxruntime.dll is delay-loaded. A plugin DLL's own folder
//                  is not on the DLL search path, and System32 holds an older
//                  onnxruntime.dll, so the bundled copy is loaded by full path
//                  first; the delay-load stub then binds to it.
// ─────────────────────────────────────────────────────────────────────────────

#include <mutex>

#include <juce_core/juce_core.h>

#if JUCE_WINDOWS
 #include <windows.h>
#endif

#include <onnxruntime_cxx_api.h>

namespace autoremix::dsp::ort {

namespace detail {

#if JUCE_WINDOWS
inline juce::Result load_bundled_dll()
{
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&load_bundled_dll), &self))
        return juce::Result::fail("ONNX Runtime: cannot locate the plugin module");

    wchar_t path[MAX_PATH * 4] = {};
    const DWORD n = GetModuleFileNameW(self, path, (DWORD) (sizeof(path) / sizeof(path[0])));
    if (n == 0)
        return juce::Result::fail("ONNX Runtime: cannot read the plugin path");

    const juce::File dll = juce::File(juce::String(path)).getSiblingFile("onnxruntime.dll");
    if (LoadLibraryExW(dll.getFullPathName().toWideCharPointer(), nullptr,
                       LOAD_WITH_ALTERED_SEARCH_PATH) == nullptr)
        return juce::Result::fail("ONNX Runtime: cannot load " + dll.getFullPathName());
    return juce::Result::ok();
}
#endif

} // namespace detail

/** Load the bundled ONNX Runtime (Windows) and initialise the C++ API once.
 *  Thread-safe; later calls return the first result. Never throws. */
inline juce::Result ensure_ort_loaded()
{
    static std::once_flag once;
    static juce::Result result = juce::Result::ok();
    std::call_once(once, [] {
#if JUCE_WINDOWS
        result = detail::load_bundled_dll();
        if (result.failed()) return;
#endif
        const OrtApiBase* base = OrtGetApiBase();
        const OrtApi* api = base != nullptr ? base->GetApi(ORT_API_VERSION) : nullptr;
        if (api == nullptr) {
            result = juce::Result::fail("ONNX Runtime: API version "
                                        + juce::String(ORT_API_VERSION) + " not available");
            return;
        }
        Ort::InitApi(api);
    });
    return result;
}

} // namespace autoremix::dsp::ort
