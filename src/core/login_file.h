#pragma once
#include <string>
#include <vector>

#include "core/suffix.h"
#include "core/vault.h"

namespace howl {

// One row of an import, judged against what the vault holds.
struct ImportRow {
  enum class Kind {
    New,
    Duplicate,  // the same site, name and password: nothing to do
    Conflict,   // the same site and name with another password
    Invalid,    // not a web address, or no password
  };
  Kind kind = Kind::New;
  LoginChange change;
  std::string existing;  // id of the entry it conflicts with
};

// Reads the CSV files of Chrome, Edge, Firefox and Howl. Columns are found by name. Throws
// std::invalid_argument, whose text never quotes the file.
std::vector<ImportRow> ParseLoginCsv(const SecureBytes& file, const PublicSuffixes& suffixes);
void JudgeImport(std::vector<ImportRow>& rows, Vault& vault);

// All entries as CSV, with every field quoted. Used for plain exports, and sealed inside
// encrypted ones.
SecureBytes WriteLoginCsv(Vault& vault);

}  // namespace howl
