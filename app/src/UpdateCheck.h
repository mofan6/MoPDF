/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

enum class UpdateCheck {
    UserInitiated, // user used menu "Check update"
    Automatic,     // silent startup check, prompt only for a newer release
};

void StartAsyncUpdateCheck(MainWindow* win, UpdateCheck updateCheckType);
void OpenProjectPage(MainWindow* win, bool manual);
void UpdateSelfTo(const char* path);
