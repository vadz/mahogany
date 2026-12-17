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

   /**
      Sort the group paths in the order used by Lookup().

      This is the order in which the groups are visited when searching the
      book recursively, with the subgroups coming before their parent group,
      i.e. the paths are sorted component by component using the same order
      as SortNames(), but the longer paths come before their prefixes.
    */
   static void SortPathsForLookup(std::vector<String>& paths);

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

   /// @name Lookup
   //@{

   /// An entry found by Lookup().
   struct LookupMatch
   {
      Id id = 0;
      String path;
      String name;

      /// The field in which the entry matched, as AdbLookup_XXX constant.
      int match = 0;
   };

   /**
      Find the entries matching the given string.

      This is similar to calling AdbEntry::Matches() for all entries in the
      group with the given path and all its subgroups, or in the entire book
      if the path is empty, but uses the indices if possible. Notice that,
      unlike AdbEntry::Matches(), names are matched by prefix of any word in
      them, ignoring accents, when using AdbLookup_StartsWith, so that e.g.
      "zel" finds "Jeanne Zélie".

      The entries with AdbField_ExpandPriority of -1 are never returned.

      @param book the book to search in
      @param path the group to search in, empty for the entire book
      @param what the string to look for, may contain '*' and '?' wildcards
      @param where combination of AdbLookup_XXX field constants
      @param how combination of AdbLookup_XXX search mode constants
      @return the matching entries in the order in which a recursive search
         would find them: the entries in the subgroups, sorted as by
         SortPathsForLookup(), come before the entries of the group itself,
         and entries in the same group are sorted as by SortNames()
    */
   std::vector<LookupMatch> Lookup(Id book,
                                   const String& path,
                                   const String& what,
                                   int where,
                                   int how) const;

   /**
      Return the entries with AdbField_ExpandPriority of -1.

      These entries are never used for address expansion. Notice that
      FindEntriesByField() can't be used to find them, as this field is
      stored as a flag and not as text.
    */
   std::vector<Id> FindHiddenEntries(Id book) const;

   /// Return the entries with the given (exact) value of the field.
   std::vector<Id> FindEntriesByField(Id book,
                                      AdbField field,
                                      const String& value) const;

   /**
      Return the entries with the given e-mail address.

      The address is compared case-insensitively, but only for ASCII letters,
      with both the primary and the additional addresses of the entries. The
      entries for which it is the primary address come first.

      Unlike Lookup(), this returns the entries with AdbField_ExpandPriority
      of -1 too.
    */
   std::vector<Id> FindEntriesByEMail(Id book, const String& email) const;

   /// Return the paths of all non-empty groups in the book, at any depth,
   /// sorted as by SortPathsForLookup().
   std::vector<String> GetAllGroupPaths(Id book) const;

   //@}

   /**
      @name Synchronization

      These functions are only used by the synchronization code, see the
      "Synchronization" section of doc/adb-sync.md. Unlike all the other
      functions, they deal with the deleted entries (tombstones) too.
    */
   //@{

   /// Type of the UIDs of the messages on the server.
   using ServerUid = unsigned long;

   /**
      Server UID of the entries uploaded to the server whose message UID is
      not known yet.

      The real UIDs are never 0, so this can't be confused with them.
    */
   static constexpr ServerUid UNKNOWN_SERVER_UID = 0;

   /**
      Summary of the messages in a server folder.

      New messages always get UIDs greater than the UIDs of all the messages
      which were ever in the folder, so if the folder has the same number of
      messages and the same UID of the last one as before, and the same
      UIDVALIDITY, it contains exactly the same messages: any new message
      would have changed the last UID and deleting messages without adding
      any new ones would have changed their number.
    */
   struct FolderSummary
   {
      /// Number of messages in the folder.
      size_t count = 0;

      /// UID of the last message in the folder, 0 if it is empty.
      ServerUid lastUid = 0;

      bool operator==(const FolderSummary&) const = default;
   };

   /// Synchronization state of a book.
   struct BookSyncState
   {
      /// Name of the Mahogany folder used for the book, empty if none.
      String serverFolder;

      /// UIDVALIDITY of the folder when the book was last synchronized.
      ServerUid uidValidity = 0;

      /// The highest UID of the messages in the folder already seen.
      ServerUid lastUid = 0;

      /**
         Summary of the folder after the last synchronization, if known.

         This is only set if the book is known to correspond exactly to the
         messages in the folder having this summary, so that there is
         nothing to download from the folder if its summary is still the
         same.
       */
      std::optional<FolderSummary> summary;

      bool operator==(const BookSyncState&) const = default;
   };

   /// Return the synchronization state of the book.
   std::optional<BookSyncState> GetBookSyncState(Id book) const;

   /// Change the synchronization state of the book.
   bool SetBookSyncState(Id book, const BookSyncState& state);

   /// Synchronization state of an entry.
   struct SyncEntry
   {
      Id id = 0;

      /// AdbEntryMetadata::id of the entry.
      String uuid;

      /**
         UID of the message containing the current version of the entry.

         This is UNKNOWN_SERVER_UID if the entry was uploaded but the UID of
         its message is not known yet and empty if it was never uploaded.
       */
      std::optional<ServerUid> serverUid;

      /**
         Revision of the entry, as returned by AdbGetEntryRevision().

         This is the time of the last modification or of the deletion of the
         entry or, if it is unknown, of its creation.
       */
      std::optional<time_t> rev;

      /// True if the entry was changed since it was last uploaded.
      bool dirty = false;

      /// True if the entry was deleted, i.e. this is a tombstone.
      bool deleted = false;
   };

   /// Return the synchronization state of all entries of the book.
   std::vector<SyncEntry> GetSyncEntries(Id book) const;

   /// Find the entry, which may be deleted, with the given unique id.
   std::optional<SyncEntry> FindSyncEntry(Id book, const String& uuid) const;

   /// Record the UID of the message containing the entry on the server.
   bool SetServerUid(Id entry, ServerUid uid);

   /**
      Mark the entry as uploaded to the server.

      This clears its dirty flag and sets its server UID to
      UNKNOWN_SERVER_UID, as the UID of the new message is not known yet.
    */
   bool MarkEntryUploaded(Id entry);

   /**
      Store the entry received from the server.

      If an entry, even a deleted one, with the same unique id exists, it is
      replaced, otherwise a new entry is added. In either case, the entry is
      not dirty and its metadata is preserved.

      This fails if another entry with the same name exists in the same
      group, as AddEntry() does.

      @return the id of the entry, which is different from the id of the
         existing entry if it was deleted
    */
   std::optional<Id> StoreServerEntry(Id book,
                                      const AdbEntryData& data,
                                      ServerUid uid);

   /**
      Remove the entry completely, without leaving a tombstone.

      This is used for the entries deleted on the server and for the
      tombstones after propagating their deletion to the server.
    */
   bool PurgeEntry(Id entry);

   /**
      Forget the UIDs of all the messages of the book entries.

      This is used when the UIDVALIDITY of the folder changes: the UIDs of
      all the entries which were uploaded become UNKNOWN_SERVER_UID.
    */
   bool ForgetServerUids(Id book);

   /**
      Start synchronizing the book with a different server folder.

      Forget everything about the synchronization of the book with its
      previous folder, if any: all its entries become dirty and never
      uploaded, so that they're uploaded to the new folder, its tombstones
      are removed, as there is nothing to delete in the new folder, and the
      sync state is reset to just the new folder name.

      Notice that just forgetting the server UIDs, as ForgetServerUids()
      does, wouldn't be enough, as the entries which were uploaded and are
      not found in the new folder would be considered to have been deleted
      on the server.
    */
   bool ResetBookSyncState(Id book, const String& serverFolder);

   /**
      Check if the book has local changes to upload to the server.

      These are the dirty entries and the tombstones, except for those
      whose message UID is not known yet (see UNKNOWN_SERVER_UID), as their
      messages can't be deleted until it becomes known.

      If an error occurs, it is logged and true is returned, as it's safer
      to try synchronizing the book in this case.
    */
   bool HasChangesToPush(Id book) const;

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

   // Prepare a statement which is not cached, this is used for dynamically
   // generated SQL. Return null pointer on error.
   StatementPtr PrepareUncached(const std::string& sql) const;

   // Log the last error with the given context.
   void LogError(const String& context) const;

   // Mark the store as changed.
   void OnChange() { m_generation++; }

   // Function binding the parameters of a statement.
   using StatementBinder = std::function<void (Statement&)>;

   // Read SyncEntry from the statement selecting its columns.
   static SyncEntry ReadSyncEntry(const Statement& stmt);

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
