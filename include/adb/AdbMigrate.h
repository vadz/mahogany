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

#endif // M_ADB_ADBMIGRATE_H_
