#include "setup/install.h"

#include <windows.h>

#include <WebView2.h>
#include <commctrl.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <fstream>

#include "core/text.h"

namespace howl {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

static constexpr wchar_t kId[] = L"HowlBrowser";
static constexpr wchar_t kName[] = L"Howl Browser";  // "Howl" alone would collide with another app
static constexpr wchar_t kExe[] = L"HowlBrowser.exe";
static constexpr wchar_t kFresh[] = L"HowlBrowser.new", kOld[] = L"HowlBrowser.old";  // during an update
static constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\HowlBrowser";
static constexpr wchar_t kProgId[] = L"Software\\Classes\\HowlBrowser.Document";
static constexpr wchar_t kClient[] = L"Software\\Clients\\StartMenuInternet\\HowlBrowser";
static constexpr wchar_t kAppPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\HowlBrowser.exe";
static constexpr wchar_t kAppIdKey[] = L"Software\\Classes\\AppUserModelId\\HowlBrowser";

static fs::path KnownFolder(REFKNOWNFOLDERID id) {
  PWSTR path = nullptr;
  fs::path out;
  if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) out = path;
  CoTaskMemFree(path);
  return out;
}
static fs::path Self() {
  wchar_t self[MAX_PATH * 4];
  GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
  return self;
}
static fs::path StartMenuLink() { return KnownFolder(FOLDERID_Programs) / (std::wstring(kName) + L".lnk"); }
static fs::path DesktopLink() { return KnownFolder(FOLDERID_Desktop) / (std::wstring(kName) + L".lnk"); }

fs::path DefaultInstallFolder() { return KnownFolder(FOLDERID_LocalAppData) / L"Programs" / kId; }

bool RuntimePresent() {
  LPWSTR version = nullptr;
  bool ok = SUCCEEDED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &version)) && version;
  CoTaskMemFree(version);
  return ok;
}

static void SetText(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
  RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t)));
}
static void SetNumber(const std::wstring& key, const wchar_t* name, DWORD value) {
  RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_DWORD, &value, sizeof value);
}

static bool MakeShortcut(const fs::path& link, const fs::path& exe) {
  ComPtr<IShellLinkW> shell;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell)))) return false;
  shell->SetPath(exe.c_str());
  shell->SetWorkingDirectory(exe.parent_path().c_str());
  shell->SetDescription(L"Browse the web");
  ComPtr<IPropertyStore> store;
  PROPVARIANT id;
  if (SUCCEEDED(shell.As(&store)) && SUCCEEDED(InitPropVariantFromString(kId, &id))) {
    store->SetValue(PKEY_AppUserModel_ID, id);  // groups taskbar buttons and names notifications
    store->Commit();
    PropVariantClear(&id);
  }
  ComPtr<IPersistFile> file;
  return SUCCEEDED(shell.As(&file)) && SUCCEEDED(file->Save(link.c_str(), TRUE));
}

static void RegisterBrowser(const fs::path& exe) {
  std::wstring path = exe.wstring(), quoted = L"\"" + path + L"\"", icon = path + L",0";
  // What Windows needs to offer Howl under Settings > Default apps.
  std::wstring progid = kProgId, client = kClient, caps = client + L"\\Capabilities";
  SetText(progid, nullptr, L"Web page");
  SetText(progid + L"\\DefaultIcon", nullptr, icon);
  SetText(progid + L"\\Application", L"ApplicationName", kName);
  SetText(progid + L"\\Application", L"AppUserModelId", kId);
  SetText(progid + L"\\shell\\open\\command", nullptr, quoted + L" \"%1\"");
  SetText(client, nullptr, kName);
  SetText(client + L"\\DefaultIcon", nullptr, icon);
  SetText(client + L"\\shell\\open\\command", nullptr, quoted);
  SetText(caps, L"ApplicationName", kName);
  SetText(caps, L"ApplicationIcon", icon);
  SetText(caps, L"ApplicationDescription", L"A quiet, dark web browser");
  SetText(caps + L"\\StartMenu", L"StartMenuInternet", kId);
  for (const wchar_t* scheme : {L"http", L"https"}) SetText(caps + L"\\URLAssociations", scheme, L"HowlBrowser.Document");
  for (const wchar_t* type : {L".htm", L".html", L".xhtml", L".pdf", L".svg", L".webp"})
    SetText(caps + L"\\FileAssociations", type, L"HowlBrowser.Document");
  SetText(L"Software\\RegisteredApplications", kId, caps);
  SetText(kAppIdKey, L"DisplayName", L"Howl");
  SetText(kAppIdKey, L"IconUri", path);
}

bool IsDefaultBrowser() {
  ComPtr<IApplicationAssociationRegistration> registration;
  PWSTR current = nullptr;
  if (FAILED(CoCreateInstance(CLSID_ApplicationAssociationRegistration, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&registration))) ||
      FAILED(registration->QueryCurrentDefault(L"https", AT_URLPROTOCOL, AL_EFFECTIVE, &current)))
    return false;
  bool ours = current && wcscmp(current, L"HowlBrowser.Document") == 0;
  CoTaskMemFree(current);
  return ours;
}

void ChooseDefaultBrowser(HWND owner) {
  wchar_t icon[MAX_PATH * 4] = L"";
  DWORD size = sizeof icon;
  std::error_code ec;
  bool known = RegGetValueW(HKEY_CURRENT_USER, (std::wstring(kClient) + L"\\DefaultIcon").c_str(), nullptr, RRF_RT_REG_SZ,
                            nullptr, icon, &size) == ERROR_SUCCESS;
  std::wstring program = icon;
  if (!known || !fs::exists(program.substr(0, program.rfind(L',')), ec)) {
    RegisterBrowser(Self());
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
  }
  ShellExecuteW(owner, L"open", L"ms-settings:defaultapps?registeredAppUser=HowlBrowser", nullptr, nullptr, SW_SHOWNORMAL);
}

static std::wstring PutProgram(std::string_view program, const fs::path& exe) {
  std::error_code ec;
  fs::path folder = exe.parent_path(), fresh = folder / kFresh, old = folder / kOld;
  {
    std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
    out.write(program.data(), (std::streamsize)program.size());
    out.flush();
    if (!out) {
      out.close();
      fs::remove(fresh, ec);
      return L"Could not write to " + folder.wstring();
    }
  }
  // A running program can be renamed but not replaced; the old copy goes with the next update.
  fs::remove(old, ec);
  if (fs::exists(exe, ec) && !MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    fs::remove(fresh, ec);
    return L"The installed version could not be replaced. Close Howl and try again.";
  }
  if (!MoveFileExW(fresh.c_str(), exe.c_str(), 0)) {
    MoveFileExW(old.c_str(), exe.c_str(), 0);
    return L"Could not write to " + folder.wstring();
  }
  fs::remove(old, ec);
  return {};
}

std::wstring ReplaceSelf(std::string_view program, std::string_view version) {
  fs::path exe = Self();
  std::wstring error = PutProgram(program, exe);
  if (!error.empty()) return error;
  // Windows lists the version of an installed copy. One that only lies in a folder is not listed.
  wchar_t installed[MAX_PATH * 4] = L"";
  DWORD size = sizeof installed;
  std::error_code ec;
  if (RegGetValueW(HKEY_CURRENT_USER, kUninstallKey, L"InstallLocation", RRF_RT_REG_SZ, nullptr, installed, &size) == ERROR_SUCCESS &&
      fs::equivalent(installed, exe.parent_path(), ec)) {
    SetText(kUninstallKey, L"DisplayVersion", Widen(version));
    SetNumber(kUninstallKey, L"EstimatedSize", (DWORD)(program.size() / 1024));
  }
  return {};
}

void RemoveReplaced() {
  std::error_code ec;
  fs::remove(Self().parent_path() / kOld, ec);
}

std::wstring Install(std::string_view program, const fs::path& folder, bool desktop_shortcut) {
  std::error_code ec;
  fs::create_directories(folder, ec);
  fs::path exe = folder / kExe;
  std::wstring error = PutProgram(program, exe);
  if (!error.empty()) return error;

  std::wstring path = exe.wstring(), quoted = L"\"" + path + L"\"";
  SetText(kUninstallKey, L"DisplayName", kName);
  SetText(kUninstallKey, L"DisplayVersion", Widen(HOWL_VERSION));
  SetText(kUninstallKey, L"Publisher", L"Howl");
  SetText(kUninstallKey, L"DisplayIcon", path + L",0");
  SetText(kUninstallKey, L"InstallLocation", folder.wstring());
  SetText(kUninstallKey, L"UninstallString", quoted + L" --uninstall");
  SetText(kUninstallKey, L"QuietUninstallString", quoted + L" --uninstall --quiet");
  SetNumber(kUninstallKey, L"EstimatedSize", (DWORD)(program.size() / 1024));
  SetNumber(kUninstallKey, L"NoModify", 1);
  SetNumber(kUninstallKey, L"NoRepair", 1);
  SetText(kAppPath, nullptr, path);

  RegisterBrowser(exe);
  if (!MakeShortcut(StartMenuLink(), exe)) return L"The Start menu entry could not be created.";
  if (desktop_shortcut) MakeShortcut(DesktopLink(), exe);
  SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
  return {};
}

static bool StopRunning() {
  HWND window = FindWindowW(L"HowlBrowserMessages", L"Local\\HowlBrowser");
  if (!window) return true;
  COPYDATASTRUCT data{2, 0, nullptr};
  SendMessageTimeoutW(window, WM_COPYDATA, 0, (LPARAM)&data, SMTO_ABORTIFHUNG, 5000, nullptr);
  for (int i = 0; i < 100 && IsWindow(window); i++) Sleep(100);
  Sleep(1000);  // the engine's processes still hold the profile for a moment
  return !IsWindow(window);
}

int RunUninstaller(const std::wstring& command_line) {
  bool quiet = command_line.find(L"--quiet") != command_line.npos;
  bool delete_data = command_line.find(L"--delete-data") != command_line.npos;
  if (!quiet) {
    TASKDIALOGCONFIG dialog{sizeof dialog};
    TASKDIALOG_BUTTON buttons[] = {{IDOK, L"Uninstall"}};
    dialog.pszWindowTitle = kName;
    dialog.pszMainInstruction = L"Uninstall Howl Browser?";
    dialog.pszContent = L"If it is running, it will be closed.";
    dialog.pszVerificationText = L"Also delete my saved passwords, history, bookmarks, cookies and settings. Passwords cannot be recovered.";
    dialog.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    dialog.pButtons = buttons;
    dialog.cButtons = 1;
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    int chosen = 0;
    BOOL checked = FALSE;
    if (FAILED(TaskDialogIndirect(&dialog, &chosen, nullptr, &checked)) || chosen != IDOK) return 1;
    delete_data = checked;
  }
  if (!StopRunning()) {
    if (!quiet) MessageBoxW(nullptr, L"Close Howl Browser and try again.", kName, MB_ICONWARNING);
    return 2;
  }

  fs::path exe = Self(), folder = exe.parent_path();
  std::error_code ec;
  fs::remove(StartMenuLink(), ec);
  fs::remove(DesktopLink(), ec);
  RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);
  RegDeleteTreeW(HKEY_CURRENT_USER, kAppPath);
  RegDeleteTreeW(HKEY_CURRENT_USER, kProgId);
  RegDeleteTreeW(HKEY_CURRENT_USER, kClient);
  RegDeleteTreeW(HKEY_CURRENT_USER, kAppIdKey);
  RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", kId);
  SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
  if (delete_data) fs::remove_all(KnownFolder(FOLDERID_LocalAppData) / kId, ec);

  // A running program cannot delete itself but can be moved, which empties its folder.
  // Only files the installer created are touched.
  fs::path moved = fs::temp_directory_path(ec) / (L"HowlBrowser-" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
  bool gone = MoveFileExW(exe.c_str(), moved.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
  fs::remove(folder / kOld, ec);
  RemoveDirectoryW(folder.c_str());
  if (gone) {
    std::wstring command = L"cmd.exe /d /c ping -n 4 127.0.0.1 >nul & del \"" + moved.wstring() + L"\"";
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION process{};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                       fs::temp_directory_path(ec).c_str(), &start, &process)) {
      CloseHandle(process.hThread);
      CloseHandle(process.hProcess);
    }
  }
  if (!quiet) MessageBoxW(nullptr, L"Howl Browser was removed.", kName, MB_ICONINFORMATION);
  return 0;
}

}  // namespace howl
