// External identifiers accepted by earlier releases. Keep these aliases isolated
// from UI strings, new file names and the application identity.
#pragma once
namespace LegacyInterop {
constexpr const char* policyFile = "sumatrapdfrestrict.ini";
constexpr const wchar_t* ddeServer = L"SUMATRA";
constexpr const char* fullDump = "SUMATRAPDF_FULLDUMP";
constexpr const wchar_t* noGhostscriptTimeout = L"SUMATRAPDF_NO_GHOSTSCRIPT_TIMEOUT";
// Previously registered Mozilla plug-ins have fixed registration keys.
#ifdef _WIN64
constexpr const char* browserPluginKey = "Software\\MozillaPlugins\\@mozilla.zeniko.ch/SumatraPDF_Browser_Plugin_x64";
#else
constexpr const char* browserPluginKey = "Software\\MozillaPlugins\\@mozilla.zeniko.ch/SumatraPDF_Browser_Plugin";
#endif
}
