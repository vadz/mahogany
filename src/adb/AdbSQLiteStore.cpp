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

} // anonymous namespace

// ----------------------------------------------------------------------------
// AdbSQLiteStore::Statement
// ----------------------------------------------------------------------------

class AdbSQLiteStore::Statement
{
public:
   Statement(const AdbSQLiteStore& store, const char* sql)
      : m_store(store),
        m_stmt(store.Prepare(sql))
   {
   }

   Statement(const Statement&) = delete;
   Statement& operator=(const Statement&) = delete;

   ~Statement()
   {
      // The statement is cached, so make it ready for reuse.
      if ( m_stmt )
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

   std::optional<time_t> GetTime(int col) const
   {
      if ( sqlite3_column_type(m_stmt, col) == SQLITE_NULL )
         return std::nullopt;

      return static_cast<time_t>(sqlite3_column_int64(m_stmt, col));
   }

private:
   const AdbSQLiteStore& m_store;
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
      "  last_uid INTEGER NOT NULL DEFAULT 0"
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
      "CREATE TABLE emails ("
      "  entry_id INTEGER NOT NULL REFERENCES entries ON DELETE CASCADE,"
      "  position INTEGER NOT NULL,"
      "  email TEXT NOT NULL,"
      "  PRIMARY KEY (entry_id, position)"
      ");"
      "CREATE TABLE entry_folders ("
      "  entry_id INTEGER NOT NULL REFERENCES entries ON DELETE CASCADE,"
      "  folder TEXT NOT NULL,"
      "  PRIMARY KEY (entry_id, folder)"
      ");"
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
               // Fall back to case-sensitive comparison to have a stable
               // order for the names differing only in case.
               const int rc = a.CmpNoCase(b);
               return rc ? rc < 0 : a < b;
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
      sqlMarkDeleted = "UPDATE entries SET deleted = 1, dirty = 1, " +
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
      sqlMarkDeleted = "UPDATE entries SET deleted = 1, dirty = 1, " +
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
