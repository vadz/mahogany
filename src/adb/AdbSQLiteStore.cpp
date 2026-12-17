///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbSQLiteStore.cpp
// Purpose:     Local SQLite database containing the address books
// Author:      Vadim Zeitlin
// Created:     2026-12-15
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

// ============================================================================
// declarations
// ============================================================================

// ----------------------------------------------------------------------------
// headers
// ----------------------------------------------------------------------------

#include "Mpch.h"

#ifndef USE_PCH
#  include "Mcommon.h"

#  include <wx/log.h>
#endif // USE_PCH

#include "adb/AdbSQLiteStore.h"

#include <wx/arrstr.h>

#include <sqlite3.h>

#include <algorithm>
#include <functional>
#include <set>
#include <string>

// ----------------------------------------------------------------------------
// constants
// ----------------------------------------------------------------------------

namespace
{

// The current version of the database schema, stored in user_version.
constexpr int SCHEMA_VERSION = 1;

// Columns used for the entry fields stored directly in the entries table.
//
// Notice that AdbField_NickName is stored in the "name" column, which is
// handled specially, AdbField_OtherEMails is stored in a separate table,
// AdbField_ExpandPriority is stored as "hidden" flag (see IsHiddenEntry())
// and AdbField_O_AddrPageLast is not a real field at all.
const struct FieldColumn
{
   AdbField field;
   const char* column;
} fieldColumns[] =
{
   { AdbField_FullName,       "full_name"       },
   { AdbField_FirstName,      "first_name"      },
   { AdbField_FamilyName,     "family_name"     },
   { AdbField_Prefix,         "prefix"          },
   { AdbField_Title,          "title"           },
   { AdbField_Organization,   "organization"    },
   { AdbField_Birthday,       "birthday"        },
   { AdbField_Comments,       "comments"        },
   { AdbField_EMail,          "email"           },
   { AdbField_HomePage,       "home_page"       },
   { AdbField_ICQ,            "icq"             },
   { AdbField_PrefersHTML,    "prefers_html"    },
   { AdbField_H_StreetNo,     "h_street_no"     },
   { AdbField_H_Street,       "h_street"        },
   { AdbField_H_Locality,     "h_locality"      },
   { AdbField_H_City,         "h_city"          },
   { AdbField_H_Postcode,     "h_postcode"      },
   { AdbField_H_Country,      "h_country"       },
   { AdbField_H_POBox,        "h_pobox"         },
   { AdbField_H_Phone,        "h_phone"         },
   { AdbField_H_Fax,          "h_fax"           },
   { AdbField_O_StreetNo,     "o_street_no"     },
   { AdbField_O_Street,       "o_street"        },
   { AdbField_O_Locality,     "o_locality"      },
   { AdbField_O_City,         "o_city"          },
   { AdbField_O_Postcode,     "o_postcode"      },
   { AdbField_O_Country,      "o_country"       },
   { AdbField_O_POBox,        "o_pobox"         },
   { AdbField_O_Phone,        "o_phone"         },
   { AdbField_O_Fax,          "o_fax"           },
};

// The only value of AdbField_ExpandPriority which is actually used is -1,
// meaning that the entry must not be used for address expansion, so it is
// stored as a flag and all the other values are lost.
constexpr const char* EXPAND_PRIORITY_HIDDEN = "-1";

bool IsHiddenEntry(const AdbEntryData& data)
{
   return data.fields[AdbField_ExpandPriority] == EXPAND_PRIORITY_HIDDEN;
}

// Return the string containing all field column names, separated by commas
// and each prefixed by the given prefix and followed by the given suffix.
std::string JoinFieldColumns(const char* prefix = "", const char* suffix = "")
{
   std::string s;
   for ( const auto& fc : fieldColumns )
   {
      if ( !s.empty() )
         s += ", ";

      s += prefix;
      s += fc.column;
      s += suffix;
   }

   return s;
}

// Return the bounds of the range of paths inside the group with the given
// path: they are greater or equal than the first one and less than the
// second one.
//
// This relies on the fact that '0' comes right after '/' in ASCII.
std::pair<String, String> GetSubpathsRange(const String& path)
{
   return { path + '/', path + '0' };
}

// Compare names in the order used by SortNames().
int CompareNames(const String& a, const String& b)
{
   // Fall back to case-sensitive comparison to have a stable order for the
   // names differing only in case.
   const int rc = a.CmpNoCase(b);
   if ( rc )
      return rc;

   return a.compare(b);
}

// Compare paths, already split into components, in the order used by
// SortPathsForLookup().
int ComparePathsForLookup(const wxArrayString& partsA,
                          const wxArrayString& partsB)
{
   const size_t count = std::min(partsA.size(), partsB.size());
   for ( size_t n = 0; n < count; n++ )
   {
      const int rc = CompareNames(partsA[n], partsB[n]);
      if ( rc )
         return rc;
   }

   // One of the paths is a prefix of the other one (or they're equal):
   // subgroups come before their parents.
   if ( partsA.size() == partsB.size() )
      return 0;

   return partsA.size() > partsB.size() ? -1 : 1;
}

// Split the path into its components.
wxArrayString SplitPath(const String& path)
{
   return wxSplit(path, '/', '\0');
}

// Return true if the string contains only ASCII characters.
bool IsAscii(const String& s)
{
   return std::all_of(s.begin(), s.end(),
                      [](wxUniChar ch) { return ch.IsAscii(); });
}

// Implementation of adb_lower() SQL function returning its argument in lower
// case, as String::Lower() does.
//
// Unlike NOCASE collation, this works for all characters and not just ASCII,
// but the result depends on the current locale, so it can't be used in the
// schema (and using it there would also make it impossible to use the
// database without it, e.g. with sqlite3 command line tool) and is only used
// in the queries.
void SQLiteLower(sqlite3_context* context, int argc, sqlite3_value** argv)
{
   wxCHECK_RET( argc == 1, "adb_lower() takes a single argument" );

   const auto text = sqlite3_value_text(argv[0]);
   if ( !text )
   {
      sqlite3_result_null(context);
      return;
   }

   const String s = String::FromUTF8(reinterpret_cast<const char*>(text),
                                     sqlite3_value_bytes(argv[0]));

   // Note that we must keep the string alive while using the buffer.
   const String lower = s.Lower();
   const auto buf = lower.utf8_str();
   sqlite3_result_text(context, buf.data(), buf.length(), SQLITE_TRANSIENT);
}

// Implementation of adb_now() SQL function returning AdbEntryMetadata::Now().
void SQLiteNow(sqlite3_context* context, int, sqlite3_value**)
{
   sqlite3_result_int64(context, AdbEntryMetadata::Now());
}

} // anonymous namespace

// SQL expression for the current time, as stored in the database.
#define SQL_NOW "adb_now()"

// ----------------------------------------------------------------------------
// AdbSQLiteStore::Statement
// ----------------------------------------------------------------------------

class AdbSQLiteStore::Statement
{
public:
   // Use the cached statement for the SQL with static lifetime.
   Statement(const AdbSQLiteStore& store, const char* sql)
      : m_store(store),
        m_stmt(store.Prepare(sql))
   {
   }

   // Prepare a new statement for dynamically generated SQL.
   Statement(const AdbSQLiteStore& store, const std::string& sql)
      : m_store(store),
        m_owned(store.PrepareUncached(sql)),
        m_stmt(m_owned.get())
   {
   }

   Statement(const Statement&) = delete;
   Statement& operator=(const Statement&) = delete;

   ~Statement()
   {
      // The statement we own is finalized by m_owned dtor, but the cached
      // one must be made ready for reuse.
      if ( m_stmt && !m_owned )
      {
         sqlite3_reset(m_stmt);
         sqlite3_clear_bindings(m_stmt);
      }
   }

   // Return false if the statement couldn't be prepared or executing it
   // failed.
   bool IsOk() const { return m_stmt && !m_failed; }

   Statement& BindText(int n, const String& s)
   {
      if ( m_stmt )
      {
         const auto buf = s.utf8_str();
         sqlite3_bind_text(m_stmt, n, buf.data(), buf.length(),
                           SQLITE_TRANSIENT);
      }

      return *this;
   }

   Statement& BindInt(int n, long long value)
   {
      if ( m_stmt )
         sqlite3_bind_int64(m_stmt, n, value);

      return *this;
   }

   Statement& BindNull(int n)
   {
      if ( m_stmt )
         sqlite3_bind_null(m_stmt, n);

      return *this;
   }

   Statement& BindTime(int n, const std::optional<time_t>& t)
   {
      if ( m_stmt )
      {
         if ( t )
            sqlite3_bind_int64(m_stmt, n, *t);
         else
            sqlite3_bind_null(m_stmt, n);
      }

      return *this;
   }

   // Advance to the next row, return false if there are no more rows or if
   // an error occurred: use IsOk() to distinguish between the two cases.
   bool Next()
   {
      if ( !IsOk() )
         return false;

      switch ( sqlite3_step(m_stmt) )
      {
         case SQLITE_ROW:
            return true;

         case SQLITE_DONE:
            return false;
      }

      m_store.LogError(_("Failed to execute SQL statement"));
      m_failed = true;
      return false;
   }

   // Execute the statement not returning any rows.
   bool Exec()
   {
      while ( Next() )
         ;

      return IsOk();
   }

   String GetText(int col) const
   {
      const auto text = sqlite3_column_text(m_stmt, col);
      if ( !text )
         return String();

      return String::FromUTF8(reinterpret_cast<const char*>(text),
                              sqlite3_column_bytes(m_stmt, col));
   }

   long long GetInt(int col) const
   {
      return sqlite3_column_int64(m_stmt, col);
   }

   bool IsNull(int col) const
   {
      return sqlite3_column_type(m_stmt, col) == SQLITE_NULL;
   }

   std::optional<time_t> GetTime(int col) const
   {
      if ( sqlite3_column_type(m_stmt, col) == SQLITE_NULL )
         return std::nullopt;

      return static_cast<time_t>(sqlite3_column_int64(m_stmt, col));
   }

private:
   const AdbSQLiteStore& m_store;

   // Only used for the uncached statements, must be declared before m_stmt
   // as it is used to initialize it.
   const StatementPtr m_owned;

   // The statement used, either cached or the same as m_owned.
   sqlite3_stmt* const m_stmt;

   bool m_failed = false;
};

// ============================================================================
// AdbSQLiteStore implementation
// ============================================================================

// ----------------------------------------------------------------------------
// creation and destruction
// ----------------------------------------------------------------------------

/* static */
std::shared_ptr<AdbSQLiteStore> AdbSQLiteStore::Open(const String& path)
{
   sqlite3* dbRaw = nullptr;
   const int rc = sqlite3_open_v2(path.utf8_str(), &dbRaw,
                                  SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                                  nullptr);

   // Notice that the handle must be closed even if opening it failed.
   DatabasePtr db(dbRaw);

   if ( rc != SQLITE_OK )
   {
      wxLogError(_("Failed to open the address book database \"%s\": %s"),
                 path,
                 db ? String::FromUTF8(sqlite3_errmsg(db.get()))
                    : String(sqlite3_errstr(rc)));
      return nullptr;
   }

   // Wait for a while if another process is writing to the database, e.g.
   // another Mahogany instance.
   sqlite3_busy_timeout(db.get(), 5000);

   sqlite3_create_function_v2(db.get(), "adb_lower", 1,
                              SQLITE_UTF8 |
                              SQLITE_DETERMINISTIC |
                              SQLITE_INNOCUOUS,
                              nullptr, SQLiteLower, nullptr, nullptr, nullptr);

   sqlite3_create_function_v2(db.get(), "adb_now", 0,
                              SQLITE_UTF8 | SQLITE_INNOCUOUS,
                              nullptr, SQLiteNow, nullptr, nullptr, nullptr);

   std::shared_ptr<AdbSQLiteStore>
      store(new AdbSQLiteStore(std::move(db), path));

   if ( !store->Exec("PRAGMA foreign_keys = ON;"
                     "PRAGMA journal_mode = WAL;"
                     "PRAGMA synchronous = NORMAL;") ||
         !store->InitSchema() )
   {
      return nullptr;
   }

   return store;
}

AdbSQLiteStore::AdbSQLiteStore(DatabasePtr db, const String& path)
              : m_db(std::move(db)),
                m_path(path)
{
}

bool AdbSQLiteStore::InitSchema()
{
   int version = 0;
   {
      Statement stmt(*this, "PRAGMA user_version");
      if ( !stmt.Next() )
         return false;

      version = static_cast<int>(stmt.GetInt(0));
   }

   if ( version == SCHEMA_VERSION )
      return true;

   if ( version > SCHEMA_VERSION )
   {
      wxLogError(_("The address book database \"%s\" was created by a newer "
                   "version of the program and can't be used."), m_path);
      return false;
   }

   // Create the schema from scratch, there are no older versions yet.
   Transaction transaction(*this);

   const std::string sql =
      "CREATE TABLE books ("
      "  id INTEGER PRIMARY KEY,"
      "  name TEXT NOT NULL COLLATE NOCASE UNIQUE,"
      "  title TEXT NOT NULL DEFAULT '',"
      "  description TEXT NOT NULL DEFAULT '',"
      "  server_folder TEXT,"
      "  uid_validity INTEGER NOT NULL DEFAULT 0,"
      "  last_uid INTEGER NOT NULL DEFAULT 0,"
      "  summary_count INTEGER,"
      "  summary_last_uid INTEGER NOT NULL DEFAULT 0"
      ");"
      "CREATE TABLE entries ("
      "  id INTEGER PRIMARY KEY,"
      "  book_id INTEGER NOT NULL REFERENCES books ON DELETE CASCADE,"
      "  uuid TEXT NOT NULL,"
      "  path TEXT NOT NULL,"
      "  name TEXT NOT NULL,"
      "  created INTEGER,"
      "  modified INTEGER,"
      "  autocollected INTEGER NOT NULL DEFAULT 0,"
      "  hidden INTEGER NOT NULL DEFAULT 0,"
      + JoinFieldColumns("", " TEXT NOT NULL DEFAULT ''") + ","
      "  server_uid INTEGER,"
      "  dirty INTEGER NOT NULL DEFAULT 1,"
      "  deleted INTEGER NOT NULL DEFAULT 0,"
      "  UNIQUE (book_id, uuid)"
      ");"
      "CREATE UNIQUE INDEX entries_key ON entries (book_id, path, name)"
      "  WHERE deleted = 0;"
      "CREATE INDEX entries_name ON entries (name COLLATE NOCASE)"
      "  WHERE deleted = 0;"
      "CREATE INDEX entries_email ON entries (email COLLATE NOCASE)"
      "  WHERE deleted = 0;"
      "CREATE TABLE emails ("
      "  entry_id INTEGER NOT NULL REFERENCES entries ON DELETE CASCADE,"
      "  position INTEGER NOT NULL,"
      "  email TEXT NOT NULL,"
      "  PRIMARY KEY (entry_id, position)"
      ");"
      "CREATE INDEX emails_email ON emails (email COLLATE NOCASE);"
      "CREATE TABLE entry_folders ("
      "  entry_id INTEGER NOT NULL REFERENCES entries ON DELETE CASCADE,"
      "  folder TEXT NOT NULL,"
      "  PRIMARY KEY (entry_id, folder)"
      ");"
      "CREATE INDEX folders_folder ON entry_folders (folder);"
      "CREATE VIRTUAL TABLE entries_names USING fts5("
      "  full_name, first_name, family_name,"
      "  content = 'entries', content_rowid = 'id',"
      "  tokenize = 'unicode61 remove_diacritics 2'"
      ");"
      "CREATE TRIGGER entries_names_insert AFTER INSERT ON entries BEGIN"
      "  INSERT INTO entries_names (rowid, full_name, first_name, family_name)"
      "  VALUES (new.id, new.full_name, new.first_name, new.family_name);"
      "END;"
      "CREATE TRIGGER entries_names_delete AFTER DELETE ON entries BEGIN"
      "  INSERT INTO entries_names"
      "  (entries_names, rowid, full_name, first_name, family_name)"
      "  VALUES ('delete', old.id, old.full_name, old.first_name,"
      "          old.family_name);"
      "END;"
      "CREATE TRIGGER entries_names_update"
      "  AFTER UPDATE OF full_name, first_name, family_name ON entries BEGIN"
      "  INSERT INTO entries_names"
      "  (entries_names, rowid, full_name, first_name, family_name)"
      "  VALUES ('delete', old.id, old.full_name, old.first_name,"
      "          old.family_name);"
      "  INSERT INTO entries_names (rowid, full_name, first_name, family_name)"
      "  VALUES (new.id, new.full_name, new.first_name, new.family_name);"
      "END;"
      "PRAGMA user_version = " + std::to_string(SCHEMA_VERSION) + ";";

   if ( !Exec(sql.c_str()) )
      return false;

   return transaction.Commit();
}

// ----------------------------------------------------------------------------
// helpers
// ----------------------------------------------------------------------------

/* static */
void AdbSQLiteStore::SortNames(std::vector<String>& names)
{
   std::sort(names.begin(), names.end(),
             [](const String& a, const String& b)
             {
               return CompareNames(a, b) < 0;
             });
}

/* static */
void AdbSQLiteStore::SortPathsForLookup(std::vector<String>& paths)
{
   std::sort(paths.begin(), paths.end(),
             [](const String& a, const String& b)
             {
               return ComparePathsForLookup(SplitPath(a), SplitPath(b)) < 0;
             });
}

bool AdbSQLiteStore::Exec(const char* sql)
{
   if ( sqlite3_exec(m_db.get(), sql, nullptr, nullptr, nullptr)
            != SQLITE_OK )
   {
      LogError(_("Failed to execute SQL statement"));
      return false;
   }

   return true;
}

void AdbSQLiteStore::DatabaseCloser::operator()(sqlite3* db) const
{
   sqlite3_close(db);
}

void
AdbSQLiteStore::StatementFinalizer::operator()(sqlite3_stmt* stmt) const
{
   sqlite3_finalize(stmt);
}

sqlite3_stmt* AdbSQLiteStore::Prepare(const char* sql) const
{
   const auto it = m_statements.find(sql);
   if ( it != m_statements.end() )
      return it->second.get();

   sqlite3_stmt* stmt = nullptr;
   if ( sqlite3_prepare_v3(m_db.get(), sql, -1, SQLITE_PREPARE_PERSISTENT,
                           &stmt, nullptr) != SQLITE_OK )
   {
      LogError(_("Failed to prepare SQL statement"));
      return nullptr;
   }

   m_statements.emplace(sql, StatementPtr(stmt));

   return stmt;
}

AdbSQLiteStore::StatementPtr
AdbSQLiteStore::PrepareUncached(const std::string& sql) const
{
   sqlite3_stmt* stmt = nullptr;
   if ( sqlite3_prepare_v2(m_db.get(), sql.c_str(), sql.size() + 1,
                           &stmt, nullptr) != SQLITE_OK )
   {
      LogError(_("Failed to prepare SQL statement"));
      return nullptr;
   }

   return StatementPtr(stmt);
}

void AdbSQLiteStore::LogError(const String& context) const
{
   wxLogError(_("%s in the address book database \"%s\": %s"),
              context, m_path, String::FromUTF8(sqlite3_errmsg(m_db.get())));
}

// ----------------------------------------------------------------------------
// transactions
// ----------------------------------------------------------------------------

// Savepoints are used instead of BEGIN/COMMIT as they can be nested and,
// when used outside of any transaction, behave as BEGIN DEFERRED.

AdbSQLiteStore::Transaction::Transaction(AdbSQLiteStore& store)
                           : m_store(store)
{
   m_active = m_store.Exec("SAVEPOINT adb");
}

bool AdbSQLiteStore::Transaction::Commit()
{
   wxCHECK_MSG( m_active, false, "transaction not active" );

   m_active = false;

   return m_store.Exec("RELEASE adb");
}

AdbSQLiteStore::Transaction::~Transaction()
{
   if ( m_active )
   {
      // Rolling back to a savepoint doesn't release it, so do it too.
      m_store.Exec("ROLLBACK TO adb; RELEASE adb");
   }
}

// ----------------------------------------------------------------------------
// books
// ----------------------------------------------------------------------------

std::vector<String> AdbSQLiteStore::GetBookNames() const
{
   std::vector<String> names;

   Statement stmt(*this, "SELECT name FROM books");
   while ( stmt.Next() )
      names.push_back(stmt.GetText(0));

   SortNames(names);

   return names;
}

std::optional<AdbSQLiteStore::Id>
AdbSQLiteStore::FindBook(const String& name) const
{
   Statement stmt(*this, "SELECT id FROM books WHERE name = ?");
   stmt.BindText(1, name);
   if ( !stmt.Next() )
      return std::nullopt;

   return stmt.GetInt(0);
}

std::optional<AdbSQLiteStore::Id>
AdbSQLiteStore::CreateBook(const String& name)
{
   Statement stmt(*this, "INSERT INTO books (name) VALUES (?)");
   stmt.BindText(1, name);
   if ( !stmt.Exec() )
      return std::nullopt;

   OnChange();

   return sqlite3_last_insert_rowid(m_db.get());
}

bool AdbSQLiteStore::DeleteBook(Id book)
{
   Statement stmt(*this, "DELETE FROM books WHERE id = ?");
   stmt.BindInt(1, book);
   if ( !stmt.Exec() )
      return false;

   OnChange();

   return true;
}

String AdbSQLiteStore::GetBookName(Id book) const
{
   Statement stmt(*this, "SELECT name FROM books WHERE id = ?");
   stmt.BindInt(1, book);
   return stmt.Next() ? stmt.GetText(0) : String();
}

String AdbSQLiteStore::GetBookTitle(Id book) const
{
   Statement stmt(*this, "SELECT title FROM books WHERE id = ?");
   stmt.BindInt(1, book);
   return stmt.Next() ? stmt.GetText(0) : String();
}

bool AdbSQLiteStore::SetBookTitle(Id book, const String& title)
{
   Statement stmt(*this, "UPDATE books SET title = ? WHERE id = ?");
   stmt.BindText(1, title).BindInt(2, book);
   if ( !stmt.Exec() )
      return false;

   OnChange();

   return true;
}

String AdbSQLiteStore::GetBookDescription(Id book) const
{
   Statement stmt(*this, "SELECT description FROM books WHERE id = ?");
   stmt.BindInt(1, book);
   return stmt.Next() ? stmt.GetText(0) : String();
}

bool AdbSQLiteStore::SetBookDescription(Id book, const String& description)
{
   Statement stmt(*this, "UPDATE books SET description = ? WHERE id = ?");
   stmt.BindText(1, description).BindInt(2, book);
   if ( !stmt.Exec() )
      return false;

   OnChange();

   return true;
}

size_t AdbSQLiteStore::GetEntryCount(Id book) const
{
   Statement stmt(*this,
                  "SELECT count(*) FROM entries "
                  "WHERE book_id = ? AND deleted = 0");
   stmt.BindInt(1, book);
   return stmt.Next() ? static_cast<size_t>(stmt.GetInt(0)) : 0;
}

// ----------------------------------------------------------------------------
// groups
// ----------------------------------------------------------------------------

std::vector<String>
AdbSQLiteStore::GetGroupNames(Id book, const String& path) const
{
   std::vector<String> names;

   // Paths of all the entries in the subgroups, at any depth.
   std::vector<String> paths;
   if ( path.empty() )
   {
      Statement stmt(*this,
                     "SELECT DISTINCT path FROM entries "
                     "WHERE book_id = ? AND deleted = 0 AND path <> ''");
      stmt.BindInt(1, book);
      while ( stmt.Next() )
         paths.push_back(stmt.GetText(0));
   }
   else
   {
      const auto range = GetSubpathsRange(path);

      Statement stmt(*this,
                     "SELECT DISTINCT path FROM entries "
                     "WHERE book_id = ? AND deleted = 0 "
                     "AND path >= ? AND path < ?");
      stmt.BindInt(1, book).BindText(2, range.first).BindText(3, range.second);
      while ( stmt.Next() )
         paths.push_back(stmt.GetText(0).substr(range.first.length()));
   }

   // Keep only the first path component, i.e. the name of the immediate
   // subgroup, and remove the duplicates.
   std::set<String> seen;
   for ( const auto& p : paths )
   {
      const String name = p.BeforeFirst('/');
      if ( seen.insert(name).second )
         names.push_back(name);
   }

   SortNames(names);

   return names;
}

bool AdbSQLiteStore::GroupExists(Id book, const String& path) const
{
   if ( path.empty() )
      return true;

   const auto range = GetSubpathsRange(path);

   Statement stmt(*this,
                  "SELECT 1 FROM entries "
                  "WHERE book_id = ? AND deleted = 0 "
                  "AND (path = ? OR (path >= ? AND path < ?)) "
                  "LIMIT 1");
   stmt.BindInt(1, book)
       .BindText(2, path)
       .BindText(3, range.first)
       .BindText(4, range.second);

   return stmt.Next();
}

bool AdbSQLiteStore::DeleteGroup(Id book, const String& path)
{
   wxCHECK_MSG( !path.empty(), false, "can't delete the root group" );

   const auto range = GetSubpathsRange(path);

#define WHERE_IN_GROUP \
   "book_id = ?1 AND (path = ?2 OR (path >= ?3 AND path < ?4))"

   static const std::string
      sqlMarkDeleted = "UPDATE entries SET deleted = 1, dirty = 1, "
                       "modified = " SQL_NOW ", " +
                       JoinFieldColumns("", " = ''") +
                       " WHERE deleted = 0 AND " WHERE_IN_GROUP;

   return DeleteEntriesWhere
          (
            "DELETE FROM entries "
            "WHERE server_uid IS NULL AND " WHERE_IN_GROUP,
            "DELETE FROM emails WHERE entry_id IN "
            "(SELECT id FROM entries "
            "WHERE deleted = 0 AND " WHERE_IN_GROUP ")",
            "DELETE FROM entry_folders WHERE entry_id IN "
            "(SELECT id FROM entries "
            "WHERE deleted = 0 AND " WHERE_IN_GROUP ")",
            sqlMarkDeleted.c_str(),
            [&](Statement& stmt)
            {
               stmt.BindInt(1, book)
                   .BindText(2, path)
                   .BindText(3, range.first)
                   .BindText(4, range.second);
            }
          );

#undef WHERE_IN_GROUP
}

// ----------------------------------------------------------------------------
// entries
// ----------------------------------------------------------------------------

std::vector<String>
AdbSQLiteStore::GetEntryNames(Id book, const String& path) const
{
   std::vector<String> names;

   Statement stmt(*this,
                  "SELECT name FROM entries "
                  "WHERE book_id = ? AND path = ? AND deleted = 0");
   stmt.BindInt(1, book).BindText(2, path);
   while ( stmt.Next() )
      names.push_back(stmt.GetText(0));

   SortNames(names);

   return names;
}

std::optional<AdbSQLiteStore::Id>
AdbSQLiteStore::FindEntry(Id book,
                          const String& path,
                          const String& name) const
{
   Statement stmt(*this,
                  "SELECT id FROM entries "
                  "WHERE book_id = ? AND path = ? AND name = ? "
                  "AND deleted = 0");
   stmt.BindInt(1, book).BindText(2, path).BindText(3, name);
   if ( !stmt.Next() )
      return std::nullopt;

   return stmt.GetInt(0);
}

std::optional<AdbSQLiteStore::Id>
AdbSQLiteStore::FindEntryById(Id book, const String& uuid) const
{
   Statement stmt(*this,
                  "SELECT id FROM entries "
                  "WHERE book_id = ? AND uuid = ? AND deleted = 0");
   stmt.BindInt(1, book).BindText(2, uuid);
   if ( !stmt.Next() )
      return std::nullopt;

   return stmt.GetInt(0);
}

std::optional<AdbEntryData> AdbSQLiteStore::LoadEntry(Id entry) const
{
   AdbEntryData data;

   {
      static const std::string sql =
         "SELECT uuid, path, name, created, modified, autocollected, "
         "hidden, " +
         JoinFieldColumns() +
         " FROM entries WHERE id = ? AND deleted = 0";

      Statement stmt(*this, sql.c_str());
      stmt.BindInt(1, entry);
      if ( !stmt.Next() )
      {
         if ( stmt.IsOk() )
            wxLogError(_("Address book entry %lld doesn't exist."), entry);

         return std::nullopt;
      }

      data.meta.id = stmt.GetText(0);
      data.path = stmt.GetText(1);
      data.fields[AdbField_NickName] = stmt.GetText(2);
      data.meta.created = stmt.GetTime(3);
      data.meta.modified = stmt.GetTime(4);
      data.meta.autoCollected = stmt.GetInt(5) != 0;
      if ( stmt.GetInt(6) != 0 )
         data.fields[AdbField_ExpandPriority] = EXPAND_PRIORITY_HIDDEN;

      int col = 7;
      for ( const auto& fc : fieldColumns )
         data.fields[fc.field] = stmt.GetText(col++);
   }

   {
      Statement stmt(*this,
                     "SELECT email FROM emails "
                     "WHERE entry_id = ? ORDER BY position");
      stmt.BindInt(1, entry);
      while ( stmt.Next() )
         data.emails.push_back(stmt.GetText(0));

      if ( !stmt.IsOk() )
         return std::nullopt;
   }

   {
      Statement stmt(*this,
                     "SELECT folder FROM entry_folders "
                     "WHERE entry_id = ? ORDER BY rowid");
      stmt.BindInt(1, entry);
      while ( stmt.Next() )
         data.folders.push_back(stmt.GetText(0));

      if ( !stmt.IsOk() )
         return std::nullopt;
   }

   return data;
}

std::optional<AdbSQLiteStore::Id>
AdbSQLiteStore::AddEntry(Id book, const AdbEntryData& data)
{
   wxCHECK_MSG( !data.meta.id.empty(), std::nullopt, "entry must have an id" );

   Transaction transaction(*this);

   {
      static const std::string sql = [] {
         std::string values;
         for ( size_t n = 0; n < WXSIZEOF(fieldColumns); n++ )
            values += ", ?";

         return "INSERT INTO entries "
                "(book_id, uuid, path, name, created, modified, "
                "autocollected, hidden, " +
                JoinFieldColumns() +
                ") VALUES (?, ?, ?, ?, ?, ?, ?, ?" + values + ")";
      }();

      Statement stmt(*this, sql.c_str());
      stmt.BindInt(1, book)
          .BindText(2, data.meta.id)
          .BindText(3, data.path)
          .BindText(4, data.fields[AdbField_NickName])
          .BindTime(5, data.meta.created)
          .BindTime(6, data.meta.modified)
          .BindInt(7, data.meta.autoCollected)
          .BindInt(8, IsHiddenEntry(data));

      int n = 9;
      for ( const auto& fc : fieldColumns )
         stmt.BindText(n++, data.fields[fc.field]);

      if ( !stmt.Exec() )
         return std::nullopt;
   }

   const Id entry = sqlite3_last_insert_rowid(m_db.get());

   for ( size_t n = 0; n < data.emails.size(); n++ )
   {
      Statement stmt(*this,
                     "INSERT INTO emails (entry_id, position, email) "
                     "VALUES (?, ?, ?)");
      stmt.BindInt(1, entry).BindInt(2, n).BindText(3, data.emails[n]);
      if ( !stmt.Exec() )
         return std::nullopt;
   }

   for ( const auto& folder : data.folders )
   {
      Statement stmt(*this,
                     "INSERT OR IGNORE INTO entry_folders (entry_id, folder) "
                     "VALUES (?, ?)");
      stmt.BindInt(1, entry).BindText(2, folder);
      if ( !stmt.Exec() )
         return std::nullopt;
   }

   if ( !transaction.Commit() )
      return std::nullopt;

   OnChange();

   return entry;
}

bool AdbSQLiteStore::UpdateEntry(Id entry, const AdbEntryData& data)
{
   wxCHECK_MSG( !data.meta.id.empty(), false, "entry must have an id" );

   Transaction transaction(*this);

   {
      static const std::string sql =
         "UPDATE entries SET "
         "uuid = ?, path = ?, name = ?, created = ?, modified = ?, "
         "autocollected = ?, hidden = ?, dirty = 1, " +
         JoinFieldColumns("", " = ?") +
         " WHERE id = ? AND deleted = 0";

      Statement stmt(*this, sql.c_str());
      stmt.BindText(1, data.meta.id)
          .BindText(2, data.path)
          .BindText(3, data.fields[AdbField_NickName])
          .BindTime(4, data.meta.created)
          .BindTime(5, data.meta.modified)
          .BindInt(6, data.meta.autoCollected)
          .BindInt(7, IsHiddenEntry(data));

      int n = 8;
      for ( const auto& fc : fieldColumns )
         stmt.BindText(n++, data.fields[fc.field]);

      stmt.BindInt(n, entry);

      if ( !stmt.Exec() )
         return false;

      if ( sqlite3_changes(m_db.get()) != 1 )
      {
         wxLogError(_("Address book entry %lld doesn't exist."), entry);
         return false;
      }
   }

   {
      Statement stmt(*this, "DELETE FROM emails WHERE entry_id = ?");
      stmt.BindInt(1, entry);
      if ( !stmt.Exec() )
         return false;
   }

   for ( size_t n = 0; n < data.emails.size(); n++ )
   {
      Statement stmt(*this,
                     "INSERT INTO emails (entry_id, position, email) "
                     "VALUES (?, ?, ?)");
      stmt.BindInt(1, entry).BindInt(2, n).BindText(3, data.emails[n]);
      if ( !stmt.Exec() )
         return false;
   }

   {
      Statement stmt(*this, "DELETE FROM entry_folders WHERE entry_id = ?");
      stmt.BindInt(1, entry);
      if ( !stmt.Exec() )
         return false;
   }

   for ( const auto& folder : data.folders )
   {
      Statement stmt(*this,
                     "INSERT OR IGNORE INTO entry_folders (entry_id, folder) "
                     "VALUES (?, ?)");
      stmt.BindInt(1, entry).BindText(2, folder);
      if ( !stmt.Exec() )
         return false;
   }

   if ( !transaction.Commit() )
      return false;

   OnChange();

   return true;
}

bool AdbSQLiteStore::DeleteEntry(Id entry)
{
   static const std::string
      sqlMarkDeleted = "UPDATE entries SET deleted = 1, dirty = 1, "
                       "modified = " SQL_NOW ", " +
                       JoinFieldColumns("", " = ''") +
                       " WHERE deleted = 0 AND id = ?1";

   return DeleteEntriesWhere
          (
            "DELETE FROM entries WHERE server_uid IS NULL AND id = ?1",
            "DELETE FROM emails WHERE entry_id = ?1",
            "DELETE FROM entry_folders WHERE entry_id = ?1",
            sqlMarkDeleted.c_str(),
            [entry](Statement& stmt) { stmt.BindInt(1, entry); }
          );
}

// ----------------------------------------------------------------------------
// lookup
// ----------------------------------------------------------------------------

namespace
{

// Return the FTS5 query matching all the words in the given string as
// prefixes of the words in the indexed columns, or an empty string if there
// are no words in it at all.
std::string MakeWordsPrefixQuery(const String& what)
{
   std::string query;
   for ( const auto& word : wxSplit(what, ' ', '\0') )
   {
      // The FTS tokenizer ignores everything but letters and digits, so
      // skip the words consisting only of the other characters, as using
      // them in the query would match nothing.
      if ( std::none_of(word.begin(), word.end(),
                        [](wxUniChar ch) { return wxIsalnum(ch); }) )
         continue;

      if ( !query.empty() )
         query += ' ';

      // Use the word as a phrase, which can also contain several tokens,
      // e.g. "o'b", and match all the words starting with its last token.
      String phrase = word;
      phrase.Replace("\"", "\"\"");

      query += '"';
      query += phrase.utf8_str();
      query += "\"*";
   }

   return query;
}

// Escape the special GLOB characters which are not special in the patterns
// used by Mahogany, i.e. everything except '*' and '?'.
String EscapeGlob(const String& s)
{
   String out;
   out.reserve(s.length());
   for ( const wxUniChar ch : s )
   {
      if ( ch == '[' )
         out += "[[]";
      else
         out += ch;
   }

   return out;
}

} // anonymous namespace

std::vector<AdbSQLiteStore::LookupMatch>
AdbSQLiteStore::Lookup(Id book,
                       const String& path,
                       const String& what,
                       int where,
                       int how) const
{
   const bool caseSensitive = (how & AdbLookup_CaseSensitive) != 0;
   const String key = caseSensitive ? what : what.Lower();

   // Determine how to compare the field values with the key, using the
   // same logic as AdbEntryStoredInMemory::Matches().
   enum class Mode { Exact, Prefix, Substring, Glob };

   Mode mode;
   String arg = key;
   if ( key.find_first_of("*?") != String::npos )
   {
      mode = Mode::Glob;
      arg = EscapeGlob(key);

      if ( how & AdbLookup_Substring )
         arg = '*' + arg + '*';
      else if ( how & AdbLookup_StartsWith )
         arg += '*';
   }
   else if ( how & AdbLookup_Substring )
   {
      mode = Mode::Substring;
   }
   else if ( how & AdbLookup_StartsWith )
   {
      mode = Mode::Prefix;
   }
   else
   {
      mode = Mode::Exact;
   }

   // NOCASE indices can be used for exact and prefix matches if the key is
   // ASCII: in this case, they find the same entries as comparing the
   // values converted to lower case would, as NOCASE folds the case of
   // ASCII characters only, but non-ASCII characters can't match the key
   // anyhow.
   const bool canUseNoCase = !caseSensitive &&
                              (mode == Mode::Exact || mode == Mode::Prefix) &&
                                 IsAscii(key);

   // Return the condition comparing the given column with the argument,
   // which is always bound to ?5, and, for the prefix comparisons using the
   // index, the end of the range to ?6.
   //
   // If hasNoCaseIndex is true, the column has NOCASE index which is used if
   // possible.
   const auto makeCondition = [=](const char* column, bool hasNoCaseIndex)
   {
      if ( hasNoCaseIndex && canUseNoCase )
      {
         const std::string col = column;
         if ( mode == Mode::Exact )
            return col + " = ?5 COLLATE NOCASE";

         return col + " >= ?5 COLLATE NOCASE AND " +
                col + " < ?6 COLLATE NOCASE";
      }

      std::string expr = column;
      if ( !caseSensitive )
         expr = "adb_lower(" + expr + ")";

      switch ( mode )
      {
         case Mode::Exact:
            return expr + " = ?5";

         case Mode::Prefix:
            return "instr(" + expr + ", ?5) = 1";

         case Mode::Substring:
            return "instr(" + expr + ", ?5) > 0";

         case Mode::Glob:
            return expr + " GLOB ?5";
      }

      return std::string();
   };

   // The condition for each field, in the order of their priority: if the
   // entry matches in several fields, the first one is reported, as for
   // AdbEntry::Matches().
   struct FieldCondition
   {
      int field;
      std::string cond;

      // True if the condition selects the entries using an index or by
      // their ids, in which case we must prevent SQLite from using the
      // index on the book and path instead (it would do it because it has
      // no statistics showing that they're not selective at all), or false
      // if all entries of the book need to be scanned anyhow.
      bool indexed;
   };
   std::vector<FieldCondition> conditions;

   // Bound to ?5 instead of the argument when using the full text search.
   std::string ftsQuery;

   if ( where & AdbLookup_NickName )
   {
      conditions.push_back({AdbLookup_NickName,
                            makeCondition("name", true),
                            canUseNoCase});
   }

   if ( where & AdbLookup_FullName )
   {
      if ( mode == Mode::Prefix && !caseSensitive )
         ftsQuery = MakeWordsPrefixQuery(what);

      if ( !ftsQuery.empty() )
      {
         conditions.push_back({AdbLookup_FullName,
                               "id IN (SELECT rowid FROM entries_names "
                               "WHERE entries_names MATCH ?5)",
                               true});
      }
      else
      {
         conditions.push_back({AdbLookup_FullName,
                               makeCondition("full_name", false),
                               false});
      }
   }

   if ( where & AdbLookup_Organization )
   {
      conditions.push_back({AdbLookup_Organization,
                            makeCondition("organization", false),
                            false});
   }

   if ( where & AdbLookup_HomePage )
   {
      conditions.push_back({AdbLookup_HomePage,
                            makeCondition("home_page", false),
                            false});
   }

   if ( where & AdbLookup_EMail )
   {
      // Use separate queries for the primary and other addresses, as SQLite
      // can't use the index when combining them using OR.
      const std::string cond = makeCondition("email", true);
      conditions.push_back({AdbLookup_EMail, cond, canUseNoCase});
      conditions.push_back({AdbLookup_EMail,
                            "id IN (SELECT entry_id FROM emails WHERE " +
                            cond + ")",
                            true});
   }

   // All characters sort before U+10FFFF, so all strings starting with the
   // key are in the range [key, key + U+10FFFF).
   const String argEnd = arg + wxUniChar(0x10FFFF);

   const auto range = GetSubpathsRange(path);

   std::vector<LookupMatch> matches;
   std::set<Id> found;

   for ( const auto& fc : conditions )
   {
      // Unary plus prevents the use of the index for the book and path.
      const char* const plus = fc.indexed ? "+" : "";

      std::string sql = "SELECT id, path, name FROM entries WHERE ";
      sql += plus;
      sql += "book_id = ?1 AND deleted = 0 AND hidden = 0 ";
      if ( !path.empty() )
      {
         sql += "AND (";
         sql += plus;
         sql += "path = ?2 OR (";
         sql += plus;
         sql += "path >= ?3 AND ";
         sql += plus;
         sql += "path < ?4)) ";
      }

      sql += "AND " + fc.cond;

      Statement stmt(*this, sql);
      stmt.BindInt(1, book);
      if ( !path.empty() )
      {
         stmt.BindText(2, path)
             .BindText(3, range.first)
             .BindText(4, range.second);
      }

      if ( fc.field == AdbLookup_FullName && !ftsQuery.empty() )
      {
         stmt.BindText(5, String::FromUTF8(ftsQuery));
      }
      else
      {
         stmt.BindText(5, arg);
         if ( canUseNoCase && mode == Mode::Prefix )
            stmt.BindText(6, argEnd);
      }

      while ( stmt.Next() )
      {
         const Id id = stmt.GetInt(0);
         if ( !found.insert(id).second )
            continue;

         matches.push_back({id, stmt.GetText(1), stmt.GetText(2), fc.field});
      }

      if ( !stmt.IsOk() )
         return {};
   }

   // Sort the matches, splitting each distinct path only once, as there
   // can be many of them.
   std::map<String, wxArrayString> pathsParts;
   for ( const auto& m : matches )
   {
      if ( pathsParts.find(m.path) == pathsParts.end() )
         pathsParts.emplace(m.path, SplitPath(m.path));
   }

   std::sort(matches.begin(), matches.end(),
             [&pathsParts](const LookupMatch& a, const LookupMatch& b)
             {
               if ( a.path != b.path )
               {
                  return ComparePathsForLookup(pathsParts[a.path],
                                               pathsParts[b.path]) < 0;
               }

               return CompareNames(a.name, b.name) < 0;
             });

   return matches;
}

std::vector<AdbSQLiteStore::Id>
AdbSQLiteStore::FindHiddenEntries(Id book) const
{
   std::vector<Id> ids;

   Statement stmt(*this,
                  "SELECT id FROM entries "
                  "WHERE book_id = ? AND deleted = 0 AND hidden = 1");
   stmt.BindInt(1, book);
   while ( stmt.Next() )
      ids.push_back(stmt.GetInt(0));

   return ids;
}

std::vector<AdbSQLiteStore::Id>
AdbSQLiteStore::FindEntriesByField(Id book,
                                   AdbField field,
                                   const String& value) const
{
   std::string sql = "SELECT id FROM entries "
                     "WHERE book_id = ? AND deleted = 0 AND ";
   if ( field == AdbField_NickName )
   {
      sql += "name";
   }
   else
   {
      const auto it = std::find_if(std::begin(fieldColumns),
                                   std::end(fieldColumns),
                                   [field](const FieldColumn& fc)
                                   {
                                     return fc.field == field;
                                   });
      wxCHECK_MSG( it != std::end(fieldColumns), {}, "invalid field" );

      sql += it->column;
   }

   sql += " = ?";

   std::vector<Id> ids;

   Statement stmt(*this, sql);
   stmt.BindInt(1, book).BindText(2, value);
   while ( stmt.Next() )
      ids.push_back(stmt.GetInt(0));

   return ids;
}

std::vector<AdbSQLiteStore::Id>
AdbSQLiteStore::FindEntriesByEMail(Id book, const String& email) const
{
   std::vector<Id> ids;

   // Use 2 separate queries, as for Lookup(), to allow using the indices.
   {
      Statement stmt(*this,
                     "SELECT id FROM entries "
                     "WHERE +book_id = ? AND deleted = 0 "
                     "AND email = ? COLLATE NOCASE "
                     "ORDER BY id");
      stmt.BindInt(1, book).BindText(2, email);
      while ( stmt.Next() )
         ids.push_back(stmt.GetInt(0));
   }

   {
      Statement stmt(*this,
                     "SELECT DISTINCT entries.id FROM emails "
                     "JOIN entries ON entries.id = emails.entry_id "
                     "WHERE +entries.book_id = ? AND entries.deleted = 0 "
                     "AND emails.email = ? COLLATE NOCASE "
                     "ORDER BY entries.id");
      stmt.BindInt(1, book).BindText(2, email);
      while ( stmt.Next() )
      {
         const Id id = stmt.GetInt(0);
         if ( std::find(ids.begin(), ids.end(), id) == ids.end() )
            ids.push_back(id);
      }
   }

   return ids;
}

std::vector<String> AdbSQLiteStore::GetAllGroupPaths(Id book) const
{
   std::set<String> paths;

   Statement stmt(*this,
                  "SELECT DISTINCT path FROM entries "
                  "WHERE book_id = ? AND deleted = 0 AND path <> ''");
   stmt.BindInt(1, book);
   while ( stmt.Next() )
   {
      // Add all the parent groups too, as they may not have any entries.
      String path = stmt.GetText(0);
      while ( paths.insert(path).second )
      {
         const size_t pos = path.rfind('/');
         if ( pos == String::npos )
            break;

         path.erase(pos);
      }
   }

   std::vector<String> result(paths.begin(), paths.end());
   SortPathsForLookup(result);

   return result;
}

// ----------------------------------------------------------------------------
// synchronization
// ----------------------------------------------------------------------------

std::optional<AdbSQLiteStore::BookSyncState>
AdbSQLiteStore::GetBookSyncState(Id book) const
{
   Statement stmt(*this,
                  "SELECT server_folder, uid_validity, last_uid, "
                  "summary_count, summary_last_uid "
                  "FROM books WHERE id = ?");
   stmt.BindInt(1, book);
   if ( !stmt.Next() )
   {
      if ( stmt.IsOk() )
         wxLogError(_("Address book %lld doesn't exist."), book);

      return std::nullopt;
   }

   BookSyncState state;
   state.serverFolder = stmt.GetText(0);
   state.uidValidity = stmt.GetInt(1);
   state.lastUid = stmt.GetInt(2);
   if ( !stmt.IsNull(3) )
   {
      state.summary = FolderSummary();
      state.summary->count = static_cast<size_t>(stmt.GetInt(3));
      state.summary->lastUid = stmt.GetInt(4);
   }

   return state;
}

bool AdbSQLiteStore::SetBookSyncState(Id book, const BookSyncState& state)
{
   Statement stmt(*this,
                  "UPDATE books SET server_folder = NULLIF(?, ''), "
                  "uid_validity = ?, last_uid = ?, "
                  "summary_count = ?, summary_last_uid = ? WHERE id = ?");
   stmt.BindText(1, state.serverFolder)
       .BindInt(2, state.uidValidity)
       .BindInt(3, state.lastUid);
   if ( state.summary )
   {
      stmt.BindInt(4, static_cast<Id>(state.summary->count))
          .BindInt(5, state.summary->lastUid);
   }
   else
   {
      stmt.BindNull(4)
          .BindInt(5, 0);
   }
   stmt.BindInt(6, book);

   return stmt.Exec();
}

bool AdbSQLiteStore::HasChangesToPush(Id book) const
{
   // Notice that this must be kept in sync with the code in AdbSyncBook()
   // deciding which entries to push.
   Statement stmt(*this,
                  "SELECT 1 FROM entries WHERE book_id = ? AND "
                  "((deleted = 0 AND dirty = 1) OR "
                  " (deleted = 1 AND server_uid IS NOT 0)) "
                  "LIMIT 1");
   stmt.BindInt(1, book);

   return stmt.Next() || !stmt.IsOk();
}

namespace
{

// Columns used to fill SyncEntry by ReadSyncEntry().
#define SYNC_ENTRY_COLUMNS \
   "id, uuid, server_uid, COALESCE(modified, created), dirty, deleted"

} // anonymous namespace

/* static */
AdbSQLiteStore::SyncEntry AdbSQLiteStore::ReadSyncEntry(const Statement& stmt)
{
   SyncEntry entry;
   entry.id = stmt.GetInt(0);
   entry.uuid = stmt.GetText(1);
   if ( !stmt.IsNull(2) )
      entry.serverUid = stmt.GetInt(2);
   entry.rev = stmt.GetTime(3);
   entry.dirty = stmt.GetInt(4) != 0;
   entry.deleted = stmt.GetInt(5) != 0;

   return entry;
}

std::vector<AdbSQLiteStore::SyncEntry>
AdbSQLiteStore::GetSyncEntries(Id book) const
{
   std::vector<SyncEntry> entries;

   Statement stmt(*this,
                  "SELECT " SYNC_ENTRY_COLUMNS " FROM entries "
                  "WHERE book_id = ? ORDER BY id");
   stmt.BindInt(1, book);
   while ( stmt.Next() )
      entries.push_back(ReadSyncEntry(stmt));

   return entries;
}

std::optional<AdbSQLiteStore::SyncEntry>
AdbSQLiteStore::FindSyncEntry(Id book, const String& uuid) const
{
   Statement stmt(*this,
                  "SELECT " SYNC_ENTRY_COLUMNS " FROM entries "
                  "WHERE book_id = ? AND uuid = ?");
   stmt.BindInt(1, book).BindText(2, uuid);
   if ( !stmt.Next() )
      return std::nullopt;

   return ReadSyncEntry(stmt);
}

#undef SYNC_ENTRY_COLUMNS

bool AdbSQLiteStore::SetServerUid(Id entry, ServerUid uid)
{
   Statement stmt(*this, "UPDATE entries SET server_uid = ? WHERE id = ?");
   stmt.BindInt(1, uid).BindInt(2, entry);

   return stmt.Exec();
}

bool AdbSQLiteStore::MarkEntryUploaded(Id entry)
{
   Statement stmt(*this,
                  "UPDATE entries SET server_uid = ?, dirty = 0 WHERE id = ?");
   stmt.BindInt(1, UNKNOWN_SERVER_UID).BindInt(2, entry);

   return stmt.Exec();
}

std::optional<AdbSQLiteStore::Id>
AdbSQLiteStore::StoreServerEntry(Id book,
                                 const AdbEntryData& data,
                                 ServerUid uid)
{
   Transaction transaction(*this);

   std::optional<Id> entry;

   const auto existing = FindSyncEntry(book, data.meta.id);
   if ( existing && !existing->deleted )
   {
      if ( UpdateEntry(existing->id, data) )
         entry = existing->id;
   }
   else
   {
      // UpdateEntry() doesn't work for the tombstones and resurrecting them
      // could conflict with another entry with the same name in the same
      // group, so just remove the tombstone and add a new entry.
      if ( !existing || PurgeEntry(existing->id) )
         entry = AddEntry(book, data);
   }

   if ( !entry )
      return std::nullopt;

   Statement stmt(*this,
                  "UPDATE entries SET server_uid = ?, dirty = 0 WHERE id = ?");
   stmt.BindInt(1, uid).BindInt(2, *entry);
   if ( !stmt.Exec() )
      return std::nullopt;

   if ( !transaction.Commit() )
      return std::nullopt;

   return entry;
}

bool AdbSQLiteStore::PurgeEntry(Id entry)
{
   Transaction transaction(*this);

   for ( const char* sql : { "DELETE FROM emails WHERE entry_id = ?",
                             "DELETE FROM entry_folders WHERE entry_id = ?",
                             "DELETE FROM entries WHERE id = ?" } )
   {
      Statement stmt(*this, sql);
      stmt.BindInt(1, entry);
      if ( !stmt.Exec() )
         return false;
   }

   if ( !transaction.Commit() )
      return false;

   OnChange();

   return true;
}

bool AdbSQLiteStore::ForgetServerUids(Id book)
{
   Statement stmt(*this,
                  "UPDATE entries SET server_uid = ? "
                  "WHERE book_id = ? AND server_uid IS NOT NULL");
   stmt.BindInt(1, UNKNOWN_SERVER_UID).BindInt(2, book);

   return stmt.Exec();
}

bool AdbSQLiteStore::ResetBookSyncState(Id book, const String& serverFolder)
{
   Transaction transaction(*this);

   for ( const char* sql :
         {
            "DELETE FROM emails WHERE entry_id IN "
               "(SELECT id FROM entries WHERE book_id = ? AND deleted = 1)",
            "DELETE FROM entry_folders WHERE entry_id IN "
               "(SELECT id FROM entries WHERE book_id = ? AND deleted = 1)",
            "DELETE FROM entries WHERE book_id = ? AND deleted = 1",
            "UPDATE entries SET server_uid = NULL, dirty = 1 "
               "WHERE book_id = ?",
         } )
   {
      Statement stmt(*this, sql);
      stmt.BindInt(1, book);
      if ( !stmt.Exec() )
         return false;
   }

   BookSyncState state;
   state.serverFolder = serverFolder;
   if ( !SetBookSyncState(book, state) )
      return false;

   if ( !transaction.Commit() )
      return false;

   OnChange();

   return true;
}

// ----------------------------------------------------------------------------
// helpers
// ----------------------------------------------------------------------------

bool
AdbSQLiteStore::DeleteEntriesWhere(const char* sqlDeleteRows,
                                   const char* sqlDeleteEmails,
                                   const char* sqlDeleteFolders,
                                   const char* sqlMarkDeleted,
                                   const StatementBinder& bind)
{
   Transaction transaction(*this);

   // The entries which were never uploaded to the server can be just
   // removed, but those which were need to be kept as tombstones until
   // their deletion is propagated to the server: for them, remove all their
   // data but keep the entries themselves.
   for ( const char* sql : { sqlDeleteRows,
                             sqlDeleteEmails,
                             sqlDeleteFolders,
                             sqlMarkDeleted } )
   {
      Statement stmt(*this, sql);
      bind(stmt);
      if ( !stmt.Exec() )
         return false;
   }

   if ( !transaction.Commit() )
      return false;

   OnChange();

   return true;
}
