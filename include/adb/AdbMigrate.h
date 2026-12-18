///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   include/adb/AdbMigrate.h
// Purpose:     Functions for migrating the .adb books to the SQLite store
// Author:      Vadim Zeitlin
// Created:     2026-12-16
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_ADB_ADBMIGRATE_H_
#define M_ADB_ADBMIGRATE_H_

#include "adb/AdbEntryData.h"
#include "adb/AdbSQLiteStore.h"

#include <functional>

class AdbBook;
class AdbEntryGroup;
class wxArrayString;
class wxFrame;

/// Options affecting the conversion of the entries by AdbMigrateEntry().
struct AdbMigrateOptions
{
   /// True if the entries come from the book used for autocollection.
   bool autocollectBook = false;

   /**
      Return true if the given address should be removed from the entry.

      This is only used for the autocollect book, to remove the addresses
      which wouldn't be collected with the current options. If it is empty,
      no addresses are removed.
    */
   std::function<bool (const String&)> ignoreAddress;
};

/// Statistics of the migration, updated by the functions below.
struct AdbMigrateStats
{
   /// Number of entries added to the book.
   size_t added = 0;

   /// Number of entries merged into the already existing ones.
   size_t merged = 0;

   /// Number of entries skipped because they had no addresses left.
   size_t skipped = 0;

   /// Number of addresses removed by AdbMigrateOptions::ignoreAddress.
   size_t removedAddresses = 0;
};

/**
   Return all the data of an entry of any book.

   The fields are returned as they are stored, without the default values
   provided by AdbEntry::GetField().

   @param entry the entry to get the data of
   @param path the path of the group containing the entry in its book, which
      can't be retrieved from the entry itself
 */
AdbEntryData AdbGetEntryData(const AdbEntry& entry, const String& path);

/**
   Convert the data of an entry of an .adb book to the form used by the SQLite
   books.

   This does the following:

   - If the comment consists only of "This entry was automatically added on
     ..." added by the old autocollect code, in English or in the current
     language, it is removed and the entry metadata is updated to indicate
     that it was autocollected at the date from the comment.
   - Entries whose full name contains slashes were stored in the subgroups
     named after the components of their name before the last slash, which
     are removed from the path.
   - For the autocollect book, the path of the entry group is the folder in
     which it was collected: it is added to the entry folders and the entry
     is moved to the book root. The addresses for which
     AdbMigrateOptions::ignoreAddress returns true are removed too.

   Notice that the entry metadata id is not set by this function.

   @return false if the entry should be skipped because it has no addresses
      left after removing the ignored ones
 */
bool AdbMigrateEntry(AdbEntryData& data,
                     const AdbMigrateOptions& options,
                     AdbMigrateStats& stats);

/**
   Merge the data of another entry into this one.

   The empty fields of this entry are set to the values of the other one,
   other addresses and folders are added to it and the earliest creation time
   is kept. The name and path of the entry are not changed.

   @return true if the data was changed
 */
bool AdbMergeEntryData(AdbEntryData& data, const AdbEntryData& other);

/**
   Add the entry to the book or merge it into an existing one.

   If an entry with the same e-mail address as the primary address of this
   entry or, failing that, with the same name in the same group, already
   exists in the book, this entry is merged into it using AdbMergeEntryData().
   Otherwise, the entry is added to the book, so its metadata must have a
   non-empty id.

   Entries with the same address are only merged if they're either both used
   for address expansion or both not used for it, i.e. have expand priority
   of -1, so that merging them doesn't change which addresses are expanded.

   This makes it possible to migrate the same entries several times, e.g. on
   different machines, without creating duplicates.

   @return false if an error occurred, it is logged by this function
 */
bool AdbAddOrMergeEntry(AdbSQLiteStore& store,
                        AdbSQLiteStore::Id book,
                        const AdbEntryData& data,
                        AdbMigrateStats& stats);

/**
   Migrate all entries of the given book to the SQLite book with the given
   name.

   The SQLite book is created if it doesn't exist yet, otherwise the entries
   are merged into the existing book. The title and description of the old
   book are copied to the SQLite book if they're set in the former but not
   in the latter.

   All changes are done in a single transaction, so either all entries are
   migrated or none of them are.

   @param store the store containing the SQLite books
   @param book the book to migrate the entries of, it isn't modified
   @param newName the name of the SQLite book to migrate the entries to
   @param options the options for AdbMigrateEntry()
   @param stats updated with the results of the migration
   @param progress called after processing each entry, may be empty
   @return false if an error occurred, it is logged by this function
 */
bool AdbMigrateBook(AdbSQLiteStore& store,
                    AdbBook& book,
                    const String& newName,
                    const AdbMigrateOptions& options,
                    AdbMigrateStats& stats,
                    const std::function<void ()>& progress = {});

/**
   Update the list of books after migrating them.

   The arrays contain the names of the books and their providers, as stored
   in the configuration: the books using the native provider (or with empty
   provider, which means that it is autodetected) which were migrated are
   replaced with the new SQLite books, the other ones are kept.

   @param books the names of the books, updated by this function
   @param providers the names of their providers, updated by this function
   @param getNewName returns the name of the SQLite book to which the book
      with the given name was migrated or an empty string if it wasn't
 */
void AdbMigrateBookList(wxArrayString& books,
                        wxArrayString& providers,
                        const std::function<String (const String&)>&
                           getNewName);

/// The name of the native ADB provider used for the .adb books.
constexpr const char* NATIVE_ADB_PROVIDER_NAME = "FCDataProvider";

/// The context in which AdbMigrateBooks() is called.
enum class AdbMigrateCaller
{
   /// "Import old address books" command of the ADB editor.
   Editor,

   /// Program startup, to offer importing the books once.
   Startup
};

/**
   Import all the .adb books into the SQLite store.

   This interactively imports all books using the native provider in the list
   of the books used by the ADB editor and for the address expansion and the
   books used for autocollection into the SQLite books with the same names
   and, if this succeeds, updates the configuration to use the new books.

   The ADB editor saves its list of books when it is closed, which would
   overwrite the changes done by this function, so it can only be called by
   the editor itself while it is shown, and the editor must then save its
   list of books before calling it and reload it afterwards.

   When called at startup, this function does nothing if it had already
   offered importing the books before, which is remembered in the
   MP_ADB_IMPORT_OFFERED option, if the SQLite store already contains any
   books or if there are no books to import, and asks the user whether to
   import them otherwise, mentioning that it can be done later too. Either
   way, it doesn't give any messages if there is nothing to import.

   This function is not used by the unit tests, unlike the other ones in this
   file, and is defined in a separate source file.

   @param parent the parent frame for the dialogs
   @param caller the context in which this function is called
   @return true if the books were imported, false on error, if cancelled or
      if there was nothing to do
 */
bool AdbMigrateBooks(wxFrame *parent, AdbMigrateCaller caller);

#endif // M_ADB_ADBMIGRATE_H_
