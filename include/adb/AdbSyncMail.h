///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   include/adb/AdbSyncMail.h
// Purpose:     Synchronization of the address books with a mail folder
// Author:      Vadim Zeitlin
// Created:     2026-12-17
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_ADB_ADBSYNCMAIL_H_
#define M_ADB_ADBSYNCMAIL_H_

#include "adb/AdbSync.h"

class MFolder;
class wxWindow;

/**
   Synchronize the book with the given mail folder.

   This opens the folder, which must already exist, and synchronizes the
   book with it using AdbSyncBook().

   Only the folders handled by c-client, i.e. IMAP and local ones, can be
   used for synchronization.

   @param progress optional callback for reporting the progress
   @return the synchronization statistics or nothing on error, after
      logging it
 */
std::optional<AdbSyncResult>
AdbSyncBookWithFolder(AdbSQLiteStore& store,
                      AdbSQLiteStore::Id book,
                      const MFolder *folder,
                      const AdbSyncProgress& progress = AdbSyncProgress());

/**
   Check if the synchronization of the address books is configured.

   It is configured if MP_ADB_SYNC_FOLDER option is set.
 */
bool AdbIsSyncConfigured();

/**
   Synchronize the given SQLite address books with the server.

   The books are synchronized with the subfolders of the folder specified by
   MP_ADB_SYNC_FOLDER option, named after them, which are created if they
   don't exist yet.

   Failing to synchronize one of the books doesn't prevent synchronizing the
   other ones.

   In addition to the messages logged for each book by AdbSyncBook(), a
   message with the total number of changes in all books is logged after
   them if there were any.

   @param parent the parent window for the progress indicator
   @param names the names of the books to synchronize, which must exist
   @return true if all books were synchronized, false if synchronization is
      not configured or if it failed for any book, after logging the error
 */
bool AdbSyncBooks(wxWindow *parent, const std::vector<String>& names);

/**
   Synchronize all the SQLite address books with the server.

   This is the same as calling AdbSyncBooks() with the names of all books.
 */
bool AdbSyncAllBooks(wxWindow *parent);

/**
   Synchronize the books automatically if necessary.

   This function must be called once a minute. It does nothing if
   synchronization is not configured or if MP_ADB_SYNC_INTERVAL is 0.
   Otherwise, it synchronizes all the books if this interval expired since
   they were last synchronized by it, which is always the case when it's
   called for the first time, and only the books with local changes
   otherwise.

   It also does nothing while a modal dialog is shown or while the entry
   being edited in the address book editor has unsaved changes, and doesn't
   retry until the interval expires if synchronization failed. If the editor
   is shown and synchronization changed any entries, the books are reloaded
   in it.

   Unlike AdbSyncBooks(), the progress dialog is only shown if
   synchronization takes long, and the normal messages are only shown in the
   log window, not in the info bar. Errors are still shown as usual.
 */
void AdbSyncOnTimer();

/**
   Send the local changes to the server before exiting.

   This synchronizes the books with local changes, if automatic
   synchronization is enabled, as AdbSyncOnTimer() does.
 */
void AdbSyncOnExit();

#endif // M_ADB_ADBSYNCMAIL_H_
