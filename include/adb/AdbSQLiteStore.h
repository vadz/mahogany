///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   include/adb/AdbSQLiteStore.h
// Purpose:     Local SQLite database containing the address books
// Author:      Vadim Zeitlin
// Created:     2026-12-15
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_ADB_ADBSQLITESTORE_H_
#define M_ADB_ADBSQLITESTORE_H_

#include "adb/AdbEntryData.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

/**
   Local store of address books in a SQLite database.

   All address books are stored in a single database, see doc/adb-sync.md
   for the description of its schema.

   This class only deals with the data and doesn't depend on the rest of the
   ADB code, the AdbBook, AdbEntryGroup and AdbEntry interfaces are
   implemented on top of it by the SQLite ADB provider.

   All functions log the errors, using wxLogError(), and return false, empty
   optional or 0 if they fail.
 */
class AdbSQLiteStore
{
public:
   /// Type of the book and entry identifiers.
   using Id = long long;

   /**
      Open or create the database at the given path.

      Returns nullptr if the database couldn't be opened or created or was
      created by a later version of the program using a schema we don't
      understand.
    */
   static std::shared_ptr<AdbSQLiteStore> Open(const String& path);

   AdbSQLiteStore(const AdbSQLiteStore&) = delete;
   AdbSQLiteStore& operator=(const AdbSQLiteStore&) = delete;

   /**
      Sort the names in the order used by this class.

      All functions returning names of books, groups or entries return them
      in this order, which is case-insensitive.
    */
   static void SortNames(std::vector<String>& names);

   /// Return the path of the database file.
   const String& GetPath() const { return m_path; }

   /**
      Return the number changing whenever anything in the store changes.

      This is never 0, to allow using it for AdbBook::GetGeneration().
    */
   unsigned long GetGeneration() const { return m_generation; }

   /**
      RAII helper for grouping several changes in a single transaction.

      This makes doing many changes much faster and also ensures that either
      all or none of them are done.

      Transactions can be nested, if the outer transaction is rolled back,
      all the changes done in the inner ones are lost, even if they were
      committed.
    */
   class Transaction
   {
   public:
      explicit Transaction(AdbSQLiteStore& store);

      Transaction(const Transaction&) = delete;
      Transaction& operator=(const Transaction&) = delete;

      /// Commit the transaction, return false on failure.
      bool Commit();

      /// Roll back the transaction if it hadn't been committed.
      ~Transaction();

   private:
      AdbSQLiteStore& m_store;
      bool m_active = false;
   };

   /// @name Books
   //@{

   /// Return the names of all books.
   std::vector<String> GetBookNames() const;

   /// Find the book with the given name (case-insensitively).
   std::optional<Id> FindBook(const String& name) const;

   /// Create a new book, fails if a book with this name already exists.
   std::optional<Id> CreateBook(const String& name);

   /// Delete the book with all its entries.
   bool DeleteBook(Id book);

   /// Get the name used to identify the book.
   String GetBookName(Id book) const;

   /// Get the title shown to the user, may be empty.
   String GetBookTitle(Id book) const;
   bool SetBookTitle(Id book, const String& title);

   /// Get the description of the book, may be empty.
   String GetBookDescription(Id book) const;
   bool SetBookDescription(Id book, const String& description);

   /// Return the number of entries in the book, in all groups.
   size_t GetEntryCount(Id book) const;

   //@}

   /// @name Groups
   ///
   /// Groups are identified by their paths, which use '/' as separator, with
   /// the empty path corresponding to the book root. They don't exist on
   /// their own, but only as paths of the entries in them.
   //@{

   /// Return the names of the immediate subgroups of the given group.
   std::vector<String> GetGroupNames(Id book, const String& path) const;

   /// Return true if there are any entries in this group or its subgroups.
   bool GroupExists(Id book, const String& path) const;

   /// Delete all entries in this group and its subgroups.
   bool DeleteGroup(Id book, const String& path);

   //@}

   /// @name Entries
   //@{

   /// Return the names of all entries in the given group.
   std::vector<String> GetEntryNames(Id book, const String& path) const;

   /// Find the entry with the given name in the given group.
   std::optional<Id> FindEntry(Id book,
                               const String& path,
                               const String& name) const;

   /// Find the entry with the given unique identifier.
   std::optional<Id> FindEntryById(Id book, const String& uuid) const;

   /// Load all the entry data.
   std::optional<AdbEntryData> LoadEntry(Id entry) const;

   /**
      Add a new entry to the book.

      The entry metadata must have a non-empty id, the name of the entry is
      taken from its nick name field and its group from its path.

      This fails if an entry with the same name already exists in the same
      group or if an entry with the same id already exists in the book.
    */
   std::optional<Id> AddEntry(Id book, const AdbEntryData& data);

   /**
      Update the existing entry.

      All the entry data is replaced, including its name and group, this
      fails if an entry with the new name already exists in the new group.
    */
   bool UpdateEntry(Id entry, const AdbEntryData& data);

   /// Delete the entry.
   bool DeleteEntry(Id entry);

   //@}

private:
   // Deleter closing the database.
   struct DatabaseCloser
   {
      void operator()(sqlite3* db) const;
   };

   // Owning pointer to the database connection.
   using DatabasePtr = std::unique_ptr<sqlite3, DatabaseCloser>;

   // Deleter finalizing the statement.
   struct StatementFinalizer
   {
      void operator()(sqlite3_stmt* stmt) const;
   };

   // Owning pointer to a prepared statement.
   using StatementPtr = std::unique_ptr<sqlite3_stmt, StatementFinalizer>;

   // Use Open() to create the objects of this class.
   AdbSQLiteStore(DatabasePtr db, const String& path);

   // RAII wrapper for a prepared statement.
   class Statement;

   // Create or upgrade the schema if necessary.
   bool InitSchema();

   // Execute SQL statement(s) not returning any results.
   bool Exec(const char* sql);

   // Get a cached prepared statement for the given SQL, which must be a
   // string literal or otherwise have static lifetime.
   sqlite3_stmt* Prepare(const char* sql) const;

   // Log the last error with the given context.
   void LogError(const String& context) const;

   // Mark the store as changed.
   void OnChange() { m_generation++; }

   // Function binding the parameters of a statement.
   using StatementBinder = std::function<void (Statement&)>;

   // Helper of DeleteEntry() and DeleteGroup(): execute the given
   // statements deleting the entries, binding their parameters using the
   // provided function.
   bool DeleteEntriesWhere(const char* sqlDeleteRows,
                           const char* sqlDeleteEmails,
                           const char* sqlDeleteFolders,
                           const char* sqlMarkDeleted,
                           const StatementBinder& bind);

   // This must be declared before m_statements, as the statements must be
   // finalized before the database is closed.
   const DatabasePtr m_db;
   const String m_path;

   mutable std::map<const char*, StatementPtr> m_statements;

   unsigned long m_generation = 1;
};

#endif // M_ADB_ADBSQLITESTORE_H_
