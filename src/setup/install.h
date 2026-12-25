#pragma once
#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace howl {

std::filesystem::path DefaultInstallFolder();
bool RuntimePresent();  // the WebView2 Runtime
// Installs for the current user only. Returns an error message, or "" on success.
std::wstring Install(std::string_view program, const std::filesystem::path& folder, bool desktop_shortcut);
// Puts a new version in the place of the running program, which goes on until it is restarted.
std::wstring ReplaceSelf(std::string_view program, std::string_view version);
void RemoveReplaced();  // what ReplaceSelf had to leave behind
bool IsDefaultBrowser();
// Only the user can change the default browser, in Windows' own settings. Opens them at Howl,
// after telling Windows about this program if it was started without being installed.
void ChooseDefaultBrowser(HWND owner);
int RunUninstaller(const std::wstring& command_line);

}  // namespace howl
