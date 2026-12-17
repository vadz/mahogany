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

/**
   Synchronize the book with the given mail folder.

   This opens the folder, which must already exist, and synchronizes the
   book with it using AdbSyncBook().

   Only the folders handled by c-client, i.e. IMAP and local ones, can be
   used for synchronization.

   @return the synchronization statistics or nothing on error, after
      logging it
 */
std::optional<AdbSyncResult> AdbSyncBookWithFolder(AdbSQLiteStore& store,
                                                   AdbSQLiteStore::Id book,
                                                   const MFolder *folder);

#endif // M_ADB_ADBSYNCMAIL_H_
