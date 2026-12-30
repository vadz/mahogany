///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   include/adb/AdbSync.h
// Purpose:     Synchronization of the address books with the server
// Author:      Vadim Zeitlin
// Created:     2026-12-17
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_ADB_ADBSYNC_H_
#define M_ADB_ADBSYNC_H_

#include "adb/AdbSQLiteStore.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

/**
   Folder on the server used for synchronizing an address book.

   This is an abstract interface implemented using MailFolder in the program
   and in memory in the unit tests.

   The folder is already opened when it is passed to AdbSyncBook().

   All functions return false or nothing on error, after logging it.
 */
class AdbSyncFolder
{
public:
   using ServerUid = AdbSQLiteStore::ServerUid;
   using FolderSummary = AdbSQLiteStore::FolderSummary;

   /// UID and Message-ID of a message.
   struct MessageInfo
   {
      ServerUid uid = 0;
      String messageId;
   };

   AdbSyncFolder() = default;
   AdbSyncFolder(const AdbSyncFolder&) = delete;
   AdbSyncFolder& operator=(const AdbSyncFolder&) = delete;

   virtual ~AdbSyncFolder() = default;

   /// Return the UIDVALIDITY value of the folder.
   virtual std::optional<ServerUid> GetUIDValidity() = 0;

   /**
      Return the number of messages in the folder and the UID of the last
      one.

      This is used to check if the folder changed since the last
      synchronization and must be cheap, i.e. it must not retrieve the UIDs
      of all messages.
    */
   virtual std::optional<FolderSummary> GetSummary() = 0;

   /**
      Return the UIDs and Message-IDs of the messages with greater UIDs.

      This should only use the message envelopes and not retrieve the
      messages themselves.

      The messages marked as deleted but not expunged yet may or may not be
      returned.
    */
   virtual std::optional<std::vector<MessageInfo>>
   GetMessagesAfter(ServerUid lastUid) = 0;

   /// Return the UIDs of all messages in the folder.
   virtual std::optional<std::vector<ServerUid>> GetAllUids() = 0;

   /// Callback used by GetMessages().
   using MessageCallback =
      std::function<void (ServerUid uid, const std::string& message)>;

   /**
      Retrieve the full text of the given messages.

      The callback is called for each of the messages in some unspecified
      order. The messages which don't exist any more are silently skipped.
    */
   virtual bool GetMessages(const std::vector<ServerUid>& uids,
                            const MessageCallback& callback) = 0;

   /// Append the messages to the folder.
   virtual bool AppendMessages(const std::vector<std::string>& messages) = 0;

   /**
      Mark the messages as deleted.

      The UIDs of the messages which don't exist any more are ignored.
    */
   virtual bool DeleteMessages(const std::vector<ServerUid>& uids) = 0;

   /// Expunge the messages marked as deleted.
   virtual bool Expunge() = 0;
};

/**
   Statistics of a single book synchronization.
 */
struct AdbSyncResult
{
   /// Number of entries uploaded to the server.
   int uploaded = 0;

   /// Number of entries downloaded from the server.
   int downloaded = 0;

   /// Number of entries deleted locally as they were deleted on the server.
   int deletedLocally = 0;

   /// Number of entries deleted on the server as they were deleted locally.
   int deletedOnServer = 0;

   bool operator==(const AdbSyncResult&) const = default;

   /// Add the statistics of another synchronization to this one.
   AdbSyncResult& operator+=(const AdbSyncResult& other)
   {
      uploaded += other.uploaded;
      downloaded += other.downloaded;
      deletedLocally += other.deletedLocally;
      deletedOnServer += other.deletedOnServer;

      return *this;
   }
};

/// Step of the synchronization, used for reporting its progress.
enum class AdbSyncStep
{
   /// Retrieving the information about the messages on the server.
   Check,

   /// Downloading the entries changed on the server.
   Download,

   /// Uploading the entries changed locally.
   Upload,

   /// Deleting the messages of the entries deleted locally from the server.
   Delete
};

/**
   Callback used for reporting the synchronization progress.

   For AdbSyncStep::Check, which consists of a single server command, it is
   only called before this command, with both @a done and @a total being 0.

   For the other steps, it is called only if there is something to do, once
   before starting the step, with @a done being 0, and then after processing
   each batch of entries, with @a done eventually becoming equal to @a total.

   The steps may be repeated, as synchronization consists of several pulls
   and pushes.
 */
using AdbSyncProgress =
   std::function<void (AdbSyncStep step, size_t done, size_t total)>;

/**
   Synchronize the book with the given folder.

   This implements the synchronization algorithm described in the
   "Synchronization" section of doc/adb-sync.md.

   The synchronization state of the book, i.e. its UIDVALIDITY, the last
   UID and the summary of the folder, is updated, but its server folder is
   not used nor changed by this function, the caller is responsible for
   opening the correct folder.

   If the folder summary is the same as after the last synchronization and
   the book has no local changes, nothing else is done, which makes calling
   this function cheap in this case.

   A message summarizing the changes, if there were any, and the conflicts
   are logged using wxLogMessage().

   @param progress optional callback for reporting the progress
   @return the statistics of the synchronization or nothing on error, after
      logging it
 */
std::optional<AdbSyncResult>
AdbSyncBook(AdbSQLiteStore& store,
            AdbSQLiteStore::Id book,
            AdbSyncFolder& folder,
            const AdbSyncProgress& progress = AdbSyncProgress());

#endif // M_ADB_ADBSYNC_H_
