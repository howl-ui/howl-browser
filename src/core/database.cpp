#include "core/database.h"

#include <sqlite3.h>

namespace howl {

static void Check(sqlite3* db, int rc) {
  if (rc != SQLITE_OK && rc != SQLITE_ROW && rc != SQLITE_DONE) throw DatabaseError(sqlite3_errmsg(db));
}

Statement::Statement(sqlite3* db, std::string_view sql) : db_(db) {
  Check(db, sqlite3_prepare_v2(db, sql.data(), (int)sql.size(), &stmt_, nullptr));
}
Statement::~Statement() { sqlite3_finalize(stmt_); }
bool Statement::Step() {
  int rc = sqlite3_step(stmt_);
  Check(db_, rc);
  return rc == SQLITE_ROW;
}
void Statement::Reset() { sqlite3_reset(stmt_); }
int64_t Statement::Int(int c) const { return sqlite3_column_int64(stmt_, c); }
double Statement::Double(int c) const { return sqlite3_column_double(stmt_, c); }
std::string Statement::Text(int c) const {
  auto* p = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, c));
  return p ? std::string(p, sqlite3_column_bytes(stmt_, c)) : std::string();
}
std::string Statement::Blob(int c) const {
  auto* p = static_cast<const char*>(sqlite3_column_blob(stmt_, c));
  return p ? std::string(p, sqlite3_column_bytes(stmt_, c)) : std::string();
}
void Statement::BindOne(int i, int64_t v) { Check(db_, sqlite3_bind_int64(stmt_, i, v)); }
void Statement::BindOne(int i, double v) { Check(db_, sqlite3_bind_double(stmt_, i, v)); }
void Statement::BindOne(int i, std::string_view v) {
  Check(db_, sqlite3_bind_text(stmt_, i, v.data() ? v.data() : "", (int)v.size(), SQLITE_TRANSIENT));
}
void Statement::BindOne(int i, BlobView v) {
  Check(db_, sqlite3_bind_blob(stmt_, i, v.data.data(), (int)v.data.size(), SQLITE_TRANSIENT));
}

Database::Database(const std::string& path) {
  int rc = sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
  if (rc != SQLITE_OK) {
    std::string message = db_ ? sqlite3_errmsg(db_) : "out of memory";
    sqlite3_close(db_);
    throw DatabaseError(message);
  }
  sqlite3_busy_timeout(db_, 3000);
}
Database::~Database() { sqlite3_close(db_); }
void Database::Exec(const char* sql) { Check(db_, sqlite3_exec(db_, sql, nullptr, nullptr, nullptr)); }
int64_t Database::LastId() const { return sqlite3_last_insert_rowid(db_); }
int Database::Changes() const { return sqlite3_changes(db_); }

}  // namespace howl
