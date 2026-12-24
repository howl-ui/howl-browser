#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace howl {

struct DatabaseError : std::runtime_error {
  using runtime_error::runtime_error;
};

class Statement {
 public:
  Statement(sqlite3* db, std::string_view sql);
  ~Statement();
  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;

  template <class... Args>
  Statement& Bind(const Args&... args) {
    int i = 1;
    (BindOne(i++, args), ...);
    return *this;
  }
  bool Step();  // true while there is a row
  void Run() {
    while (Step()) {
    }
  }
  void Reset();
  int64_t Int(int column) const;
  double Double(int column) const;
  std::string Text(int column) const;
  std::string Blob(int column) const;

  struct BlobView {
    std::string_view data;
  };

 private:
  void BindOne(int i, int64_t v);
  void BindOne(int i, int v) { BindOne(i, (int64_t)v); }
  void BindOne(int i, bool v) { BindOne(i, (int64_t)v); }
  void BindOne(int i, double v);
  void BindOne(int i, std::string_view v);
  void BindOne(int i, const std::string& v) { BindOne(i, std::string_view(v)); }
  void BindOne(int i, const char* v) { BindOne(i, std::string_view(v)); }
  void BindOne(int i, BlobView v);
  sqlite3* db_;
  sqlite3_stmt* stmt_ = nullptr;
};

class Database {
 public:
  explicit Database(const std::string& utf8_path);  // ":memory:" works
  ~Database();
  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  void Exec(const char* sql);
  template <class... Args>
  void Run(std::string_view sql, const Args&... args) {
    Statement(db_, sql).Bind(args...).Run();
  }
  Statement Query(std::string_view sql) { return Statement(db_, sql); }
  int64_t LastId() const;
  int Changes() const;

 private:
  sqlite3* db_ = nullptr;
};

class Transaction {
 public:
  explicit Transaction(Database& db) : db_(db) { db_.Exec("BEGIN IMMEDIATE"); }
  ~Transaction() {
    if (!done_) {
      try {
        db_.Exec("ROLLBACK");
      } catch (const DatabaseError&) {
        // SQLite already rolled back on its own.
      }
    }
  }
  void Commit() {
    db_.Exec("COMMIT");
    done_ = true;
  }

 private:
  Database& db_;
  bool done_ = false;
};

}  // namespace howl
