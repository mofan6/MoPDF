/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "utils/BaseUtil.h"
#include "utils/ThreadUtil.h"
#include "utils/UITask.h"
#include "utils/JsonParser.h"
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#include "utils/WinUtil.h"
#include "utils/FileUtil.h"

#include "wingui/Layout.h"
#include "wingui/UIModels.h"
#include "wingui/WinGui.h"
#include "wingui/WebView.h"

#include "Settings.h"
#include "GlobalPrefs.h"
#include "AppTools.h"
#include "AppSettings.h"
#include "Version.h"
#include "MoPDFConfig.h"
#include "Translations.h"
#include "Annotation.h"
#include "MoPDF.h"
#include "Flags.h"
#include "ProgressUpdateUI.h"
#include "Notifications.h"
#include "MainWindow.h"
#include "MoPDFDialogs.h"
#include "HomePage.h"
#include "UpdateCheck.h"

#include "utils/Log.h"

namespace {
constexpr const char* kProject = "https://github.com/mofan6/MoPDF";
constexpr const char* kUpdateNotice = "MoPDF:check-release";
static bool checking = false;

const char* Local(const char* cn, const char* tw, const char* en) {
    auto lang = trans::GetCurrentLangCode();
    return str::Eq(lang, "cn") ? cn : str::Eq(lang, "tw") ? tw : en;
}

void Browse(MainWindow* win, const char* path) {
    if (!HasPermission(Perm::InternetAccess)) return;
    if (!MoPDFLaunchBrowser(str::JoinTemp(kProject, path))) {
        ShowWarningNotification(win->hwndCanvas, Local("无法打开浏览器", "無法開啟瀏覽器",
            "Unable to open your browser."), kNotif5SecsTimeOut);
    }
}

// Only a numeric release tag is used. Never open a URL supplied by the response.
struct Release : json::ValueVisitor {
    MainWindow* win = nullptr;
    HWND frame = nullptr;
    char version[32]{};
    bool published = false;
    bool stable = false;
    bool ok = false;
    bool Visit(const char* path, const char* value, json::Type type) override {
        if (type == json::Type::Bool) {
            if (str::Eq(path, "/draft")) published = str::Eq(value, "false");
            if (str::Eq(path, "/prerelease")) stable = str::Eq(value, "false");
        }
        if (type == json::Type::String && str::Eq(path, "/tag_name")) {
            if (*value == 'v' || *value == 'V') ++value;
            // Limit each component so numeric comparison cannot overflow.
            int parts = 1, digits = 0;
            for (const char* p = value; *p; ++p) {
                if (*p == '.' && digits) {
                    if (++parts > 3) return true;
                    digits = 0;
                } else if (*p < '0' || *p > '9' || ++digits > 8) return true;
            }
            if (parts == 3 && digits) strcpy_s(version, value);
        }
        return true;
    }
};

struct HttpHandle {
    HINTERNET value;
    ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
};

bool ReadLatest(Release& release) {
    HttpHandle session{WinHttpOpen(L"MoPDF/" CURR_VERSION_STR, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value || !WinHttpSetTimeouts(session.value, 5000, 6000, 6000, 9000)) return false;
    HttpHandle connection{WinHttpConnect(session.value, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.value) return false;
    HttpHandle request{WinHttpOpenRequest(connection.value, L"GET", L"/repos/mofan6/MoPDF/releases/latest",
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH)};
    DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
    const wchar_t* headers = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
    if (!request.value || !WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSendRequest(request.value, headers, (DWORD)-1, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) return false;
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             nullptr, &status, &size, nullptr) || status != 200) return false;
    str::Str body;
    char buffer[8192];
    for (;;) {
        DWORD n = 0;
        if (!WinHttpReadData(request.value, buffer, sizeof(buffer), &n)) return false;
        if (!n) break;
        if (body.size() + n > 1024 * 1024 || !body.Append(buffer, n)) return false;
    }
    return body.size() && json::Parse(body.Get(), &release) &&
           release.published && release.stable && release.version[0];
}

void Finish(Release* result) {
    AutoDelete cleanup(result);
    checking = false;
    auto win = result->win;
    if (!IsMainWindowValid(win) || win->hwndFrame != result->frame) return;
    RemoveNotificationsForGroup(win->hwndCanvas, kUpdateNotice);
    if (result->ok && CompareProgramVersion(result->version, CURR_VERSION_STRA) <= 0) {
        auto msg = str::FormatTemp("MoPDF %s    ·    %s", CURR_VERSION_STRA, _TRA("You have the latest version."));
        ShowTemporaryNotification(win->hwndCanvas, msg, kNotif5SecsTimeOut);
        return;
    }
    const char* prompt = result->ok
        ? str::FormatTemp(Local("发现新版本 MoPDF %s。打开下载页？", "發現新版本 MoPDF %s。開啟下載頁？",
                                "MoPDF %s is available. Open the download page?"), result->version)
        : Local("暂时无法检查更新。打开 GitHub 发布页？", "暫時無法檢查更新。開啟 GitHub 發布頁？",
                "Could not check for updates. Open GitHub Releases?");
    if (CanAccessDisk() && MoConfirm(win->hwndFrame, prompt, _TRA("MoPDF Update"), MB_YESNO) == IDYES) {
        if (IsMainWindowValid(win)) Browse(win, "/releases/latest");
    } else if (!CanAccessDisk()) {
        ShowWarningNotification(win->hwndCanvas, Local("请在 GitHub 查看最新版本", "請在 GitHub 查看最新版本",
            "Check GitHub Releases for the latest version."), kNotif5SecsTimeOut);
    }
}

void CheckRelease(Release* result) {
    result->ok = ReadLatest(*result);
    uitask::Post(MkFunc0<Release>(Finish, result), "MoPDF:finish-check");
}
} // namespace

void OpenProjectPage(MainWindow* win, bool manual) {
    Browse(win, manual ? "/blob/main/docs/guide.md" : "");
}

void StartAsyncUpdateCheck(MainWindow* win, UpdateCheck type) {
    if (type != UpdateCheck::UserInitiated || !HasPermission(Perm::InternetAccess) || checking) return;
    checking = true;
    NotificationCreateArgs args;
    args.hwndParent = win->hwndCanvas;
    args.msg = _TRA("Checking for update...");
    args.groupId = kUpdateNotice;
    ShowNotification(args);
    auto result = new Release;
    result->win = win;
    result->frame = win->hwndFrame;
    RunAsync(MkFunc0<Release>(CheckRelease, result), "MoPDF:check-release");
}

// the assumption is that this is a portable version downloaded to temp directory
// we should copy ourselves over the existing file, launch ourselves and
// tell our new copy to delete ourselves
void UpdateSelfTo(const char* path) {
    ReportIf(!path);
    if (!file::Exists(path)) {
        logf("UpdateSelfTo: failed because destination doesn't exist\n");
        return;
    }

    auto sleepMs = gCli->sleepMs;
    logf("UpdateSelfTo: '%s', sleep for %d ms\n", path, sleepMs);
    // sleeping for a bit to make sure that the program that launched us
    // had time to exit so that we can overwrite it
    ::Sleep(gCli->sleepMs);

    TempStr srcPath = GetSelfExePathTemp();
    bool ok = file::Copy(path, srcPath, false);
    // TODO: maybe retry if copy fails under the theory that the file
    // might be temporarily locked
    if (!ok) {
        logf("UpdateSelfTo: failed to copy self to file\n");
        return;
    }
    logf("UpdateSelfTo: copied self to file\n");

    TempStr args = str::FormatTemp(R"(-sleep-ms 500 -delete-file "%s")", srcPath);
    CreateProcessHelper(path, args);
}
