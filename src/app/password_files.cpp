// Import, export and the breach check of the password manager.
#include "app/app.h"

#include <shobjidl.h>

#include <algorithm>
#include <thread>

#include "app/net.h"
#include "app/password_dialog.h"
#include "core/passwords.h"

namespace howl {

namespace fs = std::filesystem;
static App& app() { return App::Get(); }

static constexpr int kDeriveMs = 1000;
static constexpr int64_t kMaxFile = 32ll << 20;

static std::wstring AskFile(HWND owner, bool save, const wchar_t* title, const wchar_t* name, std::vector<COMDLG_FILTERSPEC> types) {
  ComPtr<IFileDialog> dialog;
  if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
    return {};
  dialog->SetTitle(title);
  dialog->SetFileTypes((UINT)types.size(), types.data());
  if (save) {
    dialog->SetFileName(name);
    dialog->SetDefaultExtension(types[0].pszSpec + 2);
  }
  ComPtr<IShellItem> item;
  PWSTR path = nullptr;
  std::wstring out;
  if (dialog->Show(owner) == S_OK && SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
    out = path;
  CoTaskMemFree(path);
  return out;
}

// Straight into and out of guarded memory, without a stream's buffer in between.
static SecureBytes ReadSecret(const std::wstring& path) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("The file could not be opened.");
  LARGE_INTEGER size{};
  GetFileSizeEx(file, &size);
  if (size.QuadPart > kMaxFile) {
    CloseHandle(file);
    throw std::runtime_error("The file is too large.");
  }
  SecureBytes out((size_t)size.QuadPart);
  DWORD read = 0;
  bool ok = ReadFile(file, out.data(), (DWORD)out.size(), &read, nullptr) && read == out.size();
  CloseHandle(file);
  if (!ok) throw std::runtime_error("The file could not be read.");
  return out;
}
static void WriteSecret(const std::wstring& path, std::string_view data) {
  // Written next to the target first, so a failure does not cost an older export.
  std::wstring temp = path + L".part";
  HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  DWORD written = 0;
  bool ok = file != INVALID_HANDLE_VALUE && WriteFile(file, data.data(), (DWORD)data.size(), &written, nullptr) &&
            written == data.size() && FlushFileBuffers(file);
  if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
  ok = ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
  if (ok) return;
  DeleteFileW(temp.c_str());
  throw std::runtime_error("The file could not be written.");
}

// ---- Import

void Passwords::Import(HWND owner, Reply reply) {
  try {
    std::wstring path = AskFile(owner, false, L"Import passwords", L"",
                                {{L"Password files", L"*.csv;*.howl-passwords;*.prospect-passwords"}, {L"All files", L"*.*"}});
    if (path.empty()) return reply.value(nullptr);
    SecureBytes content = ReadSecret(path);
    if (IsExport(content.view())) {
      KdfParams params = ExportParams(content.view());
      std::optional<SecretKey> key;
      SecureBytes opened;
      PasswordDialog d;
      d.title = L"Open the export";
      d.text = L"Enter the password that was chosen when the file was exported.";
      d.fields = {L"Password of the file"};
      d.accept = L"Open";
      d.busy = L"Opening";
      d.work = [&](auto& p) { key = DeriveKey(p[0], params); };
      d.finish = [&] { opened = OpenExport(content.view(), *key); };
      if (d.Run(owner) != PasswordDialog::Result::Done) return reply.value(nullptr);
      content = std::move(opened);
    }
    if (!unlocked()) throw VaultError(VaultProblem::Locked, "The vault is locked.");
    import_ = ParseLoginCsv(content, app().suffixes());
    import_file_ = path;
    reply.value(Preview());
  } catch (const std::exception& e) {
    reply.fail(e.what());
  }
}

json Passwords::Preview() {
  JudgeImport(import_, *vault_);
  static constexpr const char* kKinds[] = {"new", "duplicate", "conflict", "invalid"};
  int count[4] = {};
  json rows = json::array();
  for (auto& row : import_) {
    count[(int)row.kind]++;
    if (rows.size() < 500)
      rows.push_back({{"title", row.change.fields.title}, {"url", row.change.fields.url}, {"username", row.change.fields.username},
                      {"kind", kKinds[(int)row.kind]}});
  }
  return {{"file", Narrow(fs::path(import_file_).filename().wstring())}, {"path", Narrow(import_file_)},
          // Prospect, which Howl is made from, writes the same files under its own name.
          {"plain", !Lower(Narrow(fs::path(import_file_).extension().wstring())).ends_with("-passwords")},
          {"rows", rows}, {"new", count[0]}, {"duplicate", count[1]}, {"conflict", count[2]}, {"invalid", count[3]}};
}

json Passwords::CommitImport(const std::string& conflicts) {
  if (import_.empty()) throw std::invalid_argument("There is nothing to import.");
  JudgeImport(import_, *vault_);  // the vault may have changed since the preview
  std::vector<LoginChange> changes;
  for (auto& row : import_) {
    bool conflict = row.kind == ImportRow::Kind::Conflict;
    if (row.kind != ImportRow::Kind::New && !(conflict && conflicts != "skip")) continue;
    if (conflict && conflicts == "replace") {
      row.change.id = row.existing;
      row.change.fields = *vault_->Find(row.existing);  // only the password is news
      row.change.notes.reset();
    }
    changes.push_back(std::move(row.change));
  }
  size_t done = changes.size();
  import_.clear();
  if (done) vault_->Apply(std::move(changes));
  Changed();
  return done;
}

// ---- Export

bool Passwords::Export(HWND owner, bool plain) {
  if (plain) {
    auto key = AskMaster(owner, L"Export without encryption", L"Anyone who can read the file can read every password in it.",
                         L"The file is not protected in any way. Use it for moving to another program, then delete it, "
                         L"empty the recycle bin, and remember that backups and synced folders may keep copies.",
                         L"Export anyway");
    if (!key) return false;
    std::wstring path = AskFile(owner, true, L"Export passwords without encryption", L"passwords.csv", {{L"CSV file", L"*.csv"}});
    if (path.empty()) return false;
    if (!unlocked()) throw VaultError(VaultProblem::Locked, "The vault is locked.");
    WriteSecret(path, WriteLoginCsv(*vault_).view());
    return true;
  }
  KdfParams params;
  std::optional<SecretKey> key;
  PasswordDialog d;
  d.title = L"Export passwords";
  d.text = L"The file is encrypted with a password of its own. It can be your master password, or another one if someone else "
           L"is going to open it.";
  d.fields = {L"Password for the file", L"Password for the file again"};
  d.accept = L"Export";
  d.busy = L"Encrypting";
  d.check = [](auto& p) -> std::wstring {
    if (p[0].size() < 12 || IsWeakPassword(p[0].view())) return L"Use at least 12 characters that are hard to guess.";
    return p[0].Equals(p[1]) ? L"" : L"The two passwords are not the same.";
  };
  d.work = [&](auto& p) {
    params = KdfParams::Calibrate(kDeriveMs);
    key = DeriveKey(p[0], params);
  };
  d.finish = [] {};
  if (d.Run(owner) != PasswordDialog::Result::Done) return false;
  std::wstring path = AskFile(owner, true, L"Export passwords", L"passwords.howl-passwords", {{L"Howl passwords", L"*.howl-passwords"}});
  if (path.empty()) return false;
  if (!unlocked()) throw VaultError(VaultProblem::Locked, "The vault is locked.");
  WriteSecret(path, SealExport(WriteLoginCsv(*vault_), params, *key));
  return true;
}

// ---- Have I Been Pwned

void Passwords::CheckBreaches(Reply reply) {
  if (!app().settings().breach_check) throw std::invalid_argument("The breach check is turned off in Settings.");
  struct Job {
    std::vector<std::string> ids;
    std::vector<std::unique_ptr<BreachQuery>> queries;  // hashes; each is wiped with its object
    std::map<std::string, int> found;
    bool ok = true;
  };
  auto job = std::make_shared<Job>();
  for (auto& l : vault_->logins()) {
    SecureBytes password = vault_->Password(l.id);
    if (password.empty()) continue;
    job->ids.push_back(l.id);
    job->queries.push_back(std::make_unique<BreachQuery>(password.view()));
  }
  uint64_t run = ++breach_run_;
  std::thread([this, job, reply, run] {
    std::map<std::string, std::string> answers;  // the same five digits are asked about once
    for (size_t i = 0; i < job->ids.size() && job->ok; i++) {
      std::string prefix = job->queries[i]->prefix;
      auto [it, fresh] = answers.try_emplace(prefix);
      // Padding hides from the network how many hashes share the prefix.
      if (fresh) job->ok = Download(L"api.pwnedpasswords.com", L"/range/" + Widen(prefix), L"Add-Padding: true", it->second);
      if (int count = BreachCount(it->second, *job->queries[i])) job->found[job->ids[i]] = count;
    }
    app().Post([this, job, reply, run] {
      job->queries.clear();
      if (run != breach_run_ || !unlocked()) return reply.fail("The check was stopped.");
      if (!job->ok) return reply.fail("Have I Been Pwned could not be reached. Try again later.");
      breached_ = std::move(job->found);
      Changed();
      reply.value(breached_.size());
    });
  }).detach();
}

}  // namespace howl
