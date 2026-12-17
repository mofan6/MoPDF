// Current-user shell registration for MoPDF. Both the installer and the picker
// use this exact path. Never write or remove Windows' protected UserChoice.
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#undef WINVER
#define WINVER 0x0A00
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000004
#define NOMINMAX
#include <windows.h>
#include <sddl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <charconv>
#include <string>
#include "MoAssociations.h"

namespace Mo::Assoc {
namespace {
using Path = std::wstring;
const Path classes = L"Software\\Classes\\";
const Path caps = L"Software\\MoPDF\\Capabilities";
const Path formats = caps + L"\\FileAssociations";
const Path registeredApps = L"Software\\RegisteredApplications";
const Path applications = classes + L"Applications\\MoPDF.exe";
const Path verb = L"\\shell\\open\\command";

Path executable() {
    wchar_t path[32768];
    DWORD len = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    return len && len < ARRAYSIZE(path) ? Path(path, len) : Path();
}

Path read(const Path& key, const wchar_t* name = nullptr, HKEY root = HKEY_CURRENT_USER) {
    wchar_t buf[1024];
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key.c_str(), name, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS)
        return buf;
    return {};
}

bool equal(const Path& a, const Path& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool write(const Path& key, const wchar_t* name, const Path& value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(),
                           DWORD((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool removed(LSTATUS status) {
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND;
}

bool eraseValue(const Path& key, const wchar_t* name) {
    return removed(RegDeleteKeyValueW(HKEY_CURRENT_USER, key.c_str(), name));
}

bool eraseTree(const Path& key) {
    return removed(RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str()));
}

Path progId(const wchar_t* ext) {
    // Keep existing PDF choices valid across upgrades from the PDF-only installer.
    return Path(L"MoPDF.Document") + (wcscmp(ext, L".pdf") == 0 ? L"" : ext);
}

Path userChoice(const wchar_t* ext) {
    return read(Path(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\") +
                ext + L"\\UserChoice", L"ProgId");
}

Path effectiveHandler(const wchar_t* ext) {
    wchar_t buf[512];
    DWORD n = ARRAYSIZE(buf);
    if (AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_PROGID, ext, nullptr, buf, &n) == S_OK)
        return buf;
    return userChoice(ext);
}

bool common(const Path& exe, const Path& command) {
    return write(caps, L"ApplicationName", L"MoPDF") &&
           write(caps, L"ApplicationDescription", L"MoPDF · PDF, eBooks, comics and images") &&
           write(caps, L"ApplicationIcon", exe + L",0") &&
           write(applications, L"FriendlyAppName", L"MoPDF") &&
           write(applications + L"\\DefaultIcon", nullptr, exe + L",0") &&
           write(applications + verb, nullptr, command) &&
           write(registeredApps, L"MoPDF", caps);
}

bool associate(const Format& file, const Path& exe, const Path& command) {
    const wchar_t* ext = file.ext;
    Path id = progId(ext), key = classes + id, typeKey = classes + ext;
    // Check before adding OpenWithProgids. Do not replace a machine-wide
    // association even if the shell cannot resolve that application's path.
    const bool unclaimed = !equal(ext, L".js") && read(typeKey).empty() &&
                           read(ext, nullptr, HKEY_CLASSES_ROOT).empty() &&
                           userChoice(ext).empty() && effectiveHandler(ext).empty();
    Path label(ext + 1);
    CharUpperBuffW(label.data(), DWORD(label.size()));
    // Negative IDs keep Explorer's document icons stable when new formats are added.
    if (!write(key + verb, nullptr, command) ||
        !write(key, nullptr, L"MoPDF · " + label) ||
        !write(key + L"\\Application", L"ApplicationName", L"MoPDF") ||
        !write(key + L"\\Application", L"ApplicationIcon", exe + L",0") ||
        !write(key, L"TypeOverlay", exe + L",0") ||
        !write(key + L"\\DefaultIcon", nullptr, exe + L",-" + std::to_wstring(file.icon)) ||
        !write(formats, ext, id) ||
        !write(applications + L"\\SupportedTypes", ext, L"") ||
        RegSetKeyValueW(HKEY_CURRENT_USER, (typeKey + L"\\OpenWithProgids").c_str(),
                        id.c_str(), REG_NONE, nullptr, 0) != ERROR_SUCCESS)
        return false;

    // Provide a fallback only for unclaimed extensions. Existing choices belong
    // to the user and must be changed via Windows Default Apps.
    if (unclaimed)
        return write(typeKey, nullptr, id);
    return true;
}

bool dissociate(const wchar_t* ext, const Path& id) {
    Path typeKey = classes + ext;
    bool ok = true;
    if (equal(read(typeKey), id)) ok = eraseValue(typeKey, nullptr);
    if (equal(read(formats, ext), id)) ok &= eraseValue(formats, ext);
    ok &= eraseValue(typeKey + L"\\OpenWithProgids", id.c_str());
    ok &= eraseValue(applications + L"\\SupportedTypes", ext);
    if (ok) ok = eraseTree(classes + id);
    return ok;
}
} // namespace

Selection available(bool postscript) {
    Selection result = all;
    if (!postscript) {
        for (int i = 0; i < count; ++i) {
            if (!wcscmp(types[i].ext, L".ps") || !wcscmp(types[i].ext, L".eps")) result &= ~bit(i);
        }
    }
    return result;
}

State readState() {
    State state;
    for (int i = 0; i < count; ++i) {
        auto ext = types[i].ext;
        Path id = progId(ext);
        // The previous PDF-only installer registered the open verb and
        // OpenWithProgids, without a Capabilities entry.
        DWORD bytes = 0;
        bool offered = equal(read(formats, ext), id) ||
            RegGetValueW(HKEY_CURRENT_USER, (classes + ext + L"\\OpenWithProgids").c_str(), id.c_str(),
                         RRF_RT_ANY, nullptr, nullptr, &bytes) == ERROR_SUCCESS;
        if (offered && !read(classes + id + verb).empty()) state.registered |= bit(i);
        Path current = effectiveHandler(ext);
        if (equal(current, id) || equal(current, L"Applications\\MoPDF.exe"))
            state.defaults |= bit(i);
    }
    return state;
}

namespace {
enum class Mode { Replace, Install, Uninstall };
struct Result {
    Selection failed = 0;
    Selection locked = 0;
    bool settingsFailed = false;
    DWORD status() const {
        if (settingsFailed || failed) return ERROR_WRITE_FAULT;
        return locked ? ERROR_BUSY : ERROR_SUCCESS;
    }
};

Result apply(Selection selected, Mode mode = Mode::Replace) {
    Result result;
    Path app = executable();
    if (app.empty()) { result.settingsFailed = true; return result; }
    Path exe = L"\"" + app + L"\"";
    Path command = exe + L" \"%1\"";
    const bool ours = equal(read(applications + verb), command);
    const bool uninstall = mode == Mode::Uninstall;
    if (uninstall) selected = 0;
    if (mode == Mode::Install) selected = primary;
    if (selected && !common(exe, command)) {
        result.settingsFailed = true;
        return result;
    }

    for (int i = 0; i < count; ++i) {
        const auto& file = types[i];
        if (selected & bit(i)) {
            if (!associate(file, exe, command)) result.failed |= bit(i);
            continue;
        }
        // Upgrades must leave manually associated images, comics, etc. alone.
        if (mode == Mode::Install) continue;
        Path id = progId(file.ext);
        Path previous = read(classes + id + verb);
        // An older uninstaller must not remove a newer copy's handlers.
        if (uninstall && !equal(previous, command)) continue;
        if (!uninstall) {
            Path choice = userChoice(file.ext);
            if ((!previous.empty() && equal(choice, id)) || (ours && equal(choice, L"Applications\\MoPDF.exe"))) {
                result.locked |= bit(i);
                continue;
            }
        }
        if (previous.empty() && !equal(read(formats, file.ext), id)) continue;
        if (!dissociate(file.ext, id)) result.failed |= bit(i);
    }
    if (!selected && result.status() == ERROR_SUCCESS && ours) {
        if (equal(read(registeredApps, L"MoPDF"), caps))
            result.settingsFailed = !eraseValue(registeredApps, L"MoPDF");
        result.settingsFailed |= !eraseTree(caps);
        result.settingsFailed |= !eraseTree(applications);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSHNOWAIT, nullptr, nullptr);
    return result;
}

constexpr char helper[] = "-apply-formats:";
constexpr DWORD needsConfirmation = 0x4d01; // MoPDF.iss, successful registration with other defaults

std::string accountSid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    alignas(TOKEN_USER) BYTE data[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD bytes = 0;
    BOOL ok = GetTokenInformation(token, TokenUser, data, sizeof(data), &bytes);
    CloseHandle(token);
    char* raw = nullptr;
    if (!ok || !ConvertSidToStringSidA(reinterpret_cast<TOKEN_USER*>(data)->User.Sid, &raw)) return {};
    std::string sid(raw);
    LocalFree(raw);
    return sid;
}

// Accept only an installation or a bounded numeric selection and a user SID.
// No executable path, registry key or shell command comes from the argument.
DWORD runHelper(const char* args) {
    const char* field = args + sizeof(helper) - 1;
    const char* sep = strchr(field, ':');
    if (!sep || sep == field || !sep[1]) return ERROR_INVALID_PARAMETER;
    Mode mode = Mode::Replace;
    Selection mask = 0;
    if (std::string_view(field, sep - field) == "install") {
        mode = Mode::Install;
    } else {
        auto parsed = std::from_chars(field, sep, mask);
        if (parsed.ec != std::errc() || parsed.ptr != sep || (mask & ~all)) return ERROR_INVALID_PARAMETER;
    }
    PSID origin = nullptr;
    if (!ConvertStringSidToSidA(sep + 1, &origin)) return ERROR_INVALID_PARAMETER;
    LocalFree(origin);
    if (!IsUserAnAdmin()) return ERROR_ELEVATION_REQUIRED;
    auto current = accountSid();
    if (current.empty()) return ERROR_ACCESS_DENIED;
    if (current != sep + 1) return ERROR_NOT_OWNER;
    return apply(mask, mode).status();
}

DWORD authorize(HWND owner, Selection mask, Mode mode) {
    if (mask & ~all) return ERROR_INVALID_PARAMETER;
    if (IsUserAnAdmin()) return apply(mask, mode).status();
    Path app = executable();
    auto sid = accountSid();
    if (app.empty() || sid.empty()) return ERROR_ACCESS_DENIED;
    std::string arg = helper + (mode == Mode::Install ? std::string("install") : std::to_string(mask)) + ":" + sid;
    Path params(arg.begin(), arg.end());
    SHELLEXECUTEINFOW launch{sizeof(launch)};
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    launch.hwnd = owner;
    launch.lpVerb = L"runas";
    launch.lpFile = app.c_str();
    launch.lpParameters = params.c_str();
    launch.nShow = SW_HIDE;
    if (!ShellExecuteExW(&launch)) {
        DWORD err = GetLastError();
        return err ? err : ERROR_ACCESS_DENIED;
    }
    if (!launch.hProcess) return ERROR_INVALID_HANDLE;
    DWORD code = ERROR_GEN_FAILURE;
    if (WaitForSingleObject(launch.hProcess, INFINITE) == WAIT_OBJECT_0 &&
        !GetExitCodeProcess(launch.hProcess, &code)) code = ERROR_GEN_FAILURE;
    CloseHandle(launch.hProcess);
    // Over-the-shoulder elevation uses a different HKCU. Only after the helper
    // verified elevation, finish in the requesting user's own registry hive.
    if (code == ERROR_NOT_OWNER) return apply(mask, mode).status();
    return code;
}
} // namespace

DWORD request(HWND owner, Selection selected) {
    return authorize(owner, selected, Mode::Replace);
}

bool isMaintenance(const char* args) {
    return args && (!strcmp(args, "-register-formats") || !strcmp(args, "-unregister-formats") ||
                    !strncmp(args, helper, sizeof(helper) - 1));
}

DWORD maintain(const char* args) {
    if (!isMaintenance(args)) return ERROR_INVALID_PARAMETER;
    if (!strcmp(args, "-unregister-formats")) return apply(0, Mode::Uninstall).status();
    if (!strcmp(args, "-register-formats")) {
        DWORD code = authorize(nullptr, primary, Mode::Install);
        if (code != ERROR_SUCCESS) return code;
        State state = readState();
        if (primary & ~state.registered) return ERROR_WRITE_FAULT;
        return (primary & ~state.defaults) ? needsConfirmation : ERROR_SUCCESS;
    }
    return runHelper(args);
}

bool openDefaults() {
    // Supported deep link on Windows 11. Windows 10 opens its Default Apps page.
    auto launch = [](const wchar_t* uri) {
        return (INT_PTR)ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL) > 32;
    };
    if (equal(read(registeredApps, L"MoPDF"), caps) &&
        launch(L"ms-settings:defaultapps?registeredAppUser=MoPDF")) return true;
    return launch(L"ms-settings:defaultapps");
}
} // namespace Mo::Assoc
