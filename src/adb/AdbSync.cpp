///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbSync.cpp
// Purpose:     Synchronization of the address books with the server
// Author:      Vadim Zeitlin
// Created:     2026-12-17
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

#ifndef  USE_PCH
#  include "Mcommon.h"

#  include <wx/log.h>
#endif //USE_PCH

#include "adb/AdbSync.h"
#include "adb/AdbMessage.h"
#include "adb/AdbMigrate.h"

#include <algorithm>
#include <map>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

// ----------------------------------------------------------------------------
// constants
// ----------------------------------------------------------------------------

namespace
{

// Number of messages retrieved, uploaded or deleted at once.
constexpr size_t SYNC_BATCH_SIZE = 100;

} // anonymous namespace

// ============================================================================
// implementation
// ============================================================================

namespace
{

using Id = AdbSQLiteStore::Id;
using ServerUid = AdbSQLiteStore::ServerUid;
using SyncEntry = AdbSQLiteStore::SyncEntry;
using FolderSummary = AdbSQLiteStore::FolderSummary;

// Return the name of the entry, including its group, for the log messages.
String GetEntryName(const AdbEntryData& data)
{
   const String& name = data.fields[AdbField_NickName];

   return data.path.empty() ? name : data.path + "/" + name;
}

// Return the revision to use for the result of merging the two entries: it
// must be newer than both of them for the other clients to use it, even if
// they were modified during the current second.
time_t GetMergedRevision(const AdbEntryData& data1, const AdbEntryData& data2)
{
   time_t rev = AdbEntryMetadata::Now();
   for ( const auto& data : { &data1, &data2 } )
   {
      if ( const auto rev2 = AdbGetEntryRevision(data->meta) )
         rev = std::max(rev, *rev2 + 1);
   }

   return rev;
}

// Class doing the actual work of AdbSyncBook().
class BookSynchronizer
{
public:
   BookSynchronizer(AdbSQLiteStore& store,
                    Id book,
                    AdbSyncFolder& folder,
                    const AdbSyncProgress& progress)
      : m_store(store),
        m_book(book),
        m_folder(folder),
        m_progress(progress)
   {
   }

   std::optional<AdbSyncResult> Run();

private:
   // Message to download, as it is newer than the local entry, if any.
   struct PendingDownload
   {
      // UID of the message.
      ServerUid uid = 0;

      // UIDs of the older duplicates of this message, which are deleted
      // only once this message is successfully downloaded.
      std::vector<ServerUid> duplicates;

      // The local entry with the same id, if any.
      std::optional<SyncEntry> local;
   };

   // The synchronization steps.
   bool Pull();
   bool Push();

   // Return true if the folder is known not to have changed since the last
   // synchronization, false if it changed or if we don't know, or nothing
   // on error.
   std::optional<bool> IsFolderUnchanged();

   // Forget the summary of the folder before changing the book or the
   // folder, as it's not known to correspond to the book any more.
   bool ForgetSummary();

   // Pull helpers.
   bool CheckUIDValidity();
   bool DownloadAll(const std::vector<PendingDownload>& downloads);
   bool ProcessDownloaded(const PendingDownload& download,
                          const std::string& message);
   bool StoreEntry(const AdbEntryData& data,
                   ServerUid uid,
                   const std::optional<SyncEntry>& local);
   // Check for the entries deleted on the server, given the UIDs of all
   // messages in the folder: seenIds is only non-null if all messages were
   // checked and contains the ids of all entries seen.
   bool CheckDeleted(const std::vector<ServerUid>& uids,
                     const std::unordered_set<String>* seenIds);
   bool DeleteMarked();

   // Return the summary of the folder with the given messages after
   // deleting the ones marked for deletion, if all of them have been
   // processed, i.e. none of them has UID greater than lastUid.
   std::optional<FolderSummary>
   GetSummaryAfterPull(const std::vector<ServerUid>& uids,
                       ServerUid lastUid) const;

   // Remember that the message must be deleted from the server.
   void MarkForDeletion(ServerUid uid) { m_toDelete.push_back(uid); }

   // Mark the message containing the old version of the entry, if any, for
   // deletion, if it is different from the new one.
   void MarkOldVersionForDeletion(const SyncEntry& entry, ServerUid uid);

   // Set the UID of the message of the entry and delete the old version.
   bool ReplaceServerUid(const SyncEntry& entry, ServerUid uid);

   // Return the name of the local entry for the log messages.
   String GetLocalEntryName(const SyncEntry& entry) const;

   // Report the progress if we have a callback for it.
   void ReportProgress(AdbSyncStep step, size_t done = 0, size_t total = 0)
   {
      if ( m_progress )
         m_progress(step, done, total);
   }

   // Call the function for each batch of at most SYNC_BATCH_SIZE elements
   // of the vector, stop and return false if it returns false.
   //
   // Also report the progress of the given step before the first batch and
   // after each of them.
   template <typename T, typename F>
   bool ForEachBatch(AdbSyncStep step, const std::vector<T>& all, const F& func)
   {
      const size_t total = all.size();
      if ( !total )
         return true;

      ReportProgress(step, 0, total);

      for ( size_t start = 0; start < total; start += SYNC_BATCH_SIZE )
      {
         const size_t end = std::min(start + SYNC_BATCH_SIZE, total);

         if ( !func(std::vector<T>(all.begin() + start, all.begin() + end)) )
            return false;

         ReportProgress(step, end, total);
      }

      return true;
   }


   AdbSQLiteStore& m_store;
   const Id m_book;
   AdbSyncFolder& m_folder;
   const AdbSyncProgress& m_progress;

   AdbSQLiteStore::BookSyncState m_state;
   AdbSyncResult m_result;

   // Messages to delete at the end of the current pull.
   std::vector<ServerUid> m_toDelete;
};

std::optional<AdbSyncResult> BookSynchronizer::Run()
{
   const auto state = m_store.GetBookSyncState(m_book);
   if ( !state )
      return std::nullopt;

   m_state = *state;

   // Checking if the folder changed is much cheaper than retrieving the
   // UIDs of all its messages, as the pull does, so don't pull if it didn't,
   // and don't do anything at all if there are no local changes neither,
   // which is the most common case.
   const auto unchanged = IsFolderUnchanged();
   if ( !unchanged )
      return std::nullopt;

   if ( *unchanged )
   {
      if ( !m_store.HasChangesToPush(m_book) )
         return m_result;
   }
   else
   {
      if ( !Pull() )
         return std::nullopt;
   }

   if ( !Push() )
      return std::nullopt;

   // Pull again to find the UIDs of the messages we uploaded, as this allows
   // to detect their deletion on other machines, and to update the summary
   // of the folder after changing it.
   if ( (m_result.uploaded || m_result.deletedOnServer) && !Pull() )
      return std::nullopt;

   return m_result;
}

std::optional<bool> BookSynchronizer::IsFolderUnchanged()
{
   if ( !m_state.summary )
      return false;

   const auto uidValidity = m_folder.GetUIDValidity();
   if ( !uidValidity )
      return std::nullopt;

   if ( *uidValidity != m_state.uidValidity )
      return false;

   const auto summary = m_folder.GetSummary();
   if ( !summary )
      return std::nullopt;

   return *summary == *m_state.summary;
}

bool BookSynchronizer::ForgetSummary()
{
   if ( !m_state.summary )
      return true;

   m_state.summary.reset();

   return m_store.SetBookSyncState(m_book, m_state);
}

// ----------------------------------------------------------------------------
// pull
// ----------------------------------------------------------------------------

bool BookSynchronizer::CheckUIDValidity()
{
   const auto uidValidity = m_folder.GetUIDValidity();
   if ( !uidValidity )
      return false;

   if ( *uidValidity == m_state.uidValidity )
      return true;

   // Don't log anything for the first synchronization.
   if ( m_state.uidValidity )
   {
      wxLogMessage(_("Server folder of the address book \"%s\" was reset, "
                     "all its entries will be checked again."),
                   m_store.GetBookName(m_book));
   }

   AdbSQLiteStore::Transaction transaction(m_store);

   m_state.uidValidity = *uidValidity;
   m_state.lastUid = 0;

   return m_store.ForgetServerUids(m_book) &&
          m_store.SetBookSyncState(m_book, m_state) &&
          transaction.Commit();
}

bool BookSynchronizer::Pull()
{
   ReportProgress(AdbSyncStep::Check);

   // If anything goes wrong during the pull, the book may not correspond to
   // the folder any more, so forget its summary until the end of the pull.
   if ( !ForgetSummary() )
      return false;

   if ( !CheckUIDValidity() )
      return false;

   const auto messages = m_folder.GetMessagesAfter(m_state.lastUid);
   if ( !messages )
      return false;

   // Group the messages by the entry they contain, there may be several
   // messages for the same entry if it was updated without deleting the old
   // message, e.g. because of a crash.
   struct Version
   {
      ServerUid uid;
      std::optional<time_t> rev;
   };

   ServerUid lastUid = m_state.lastUid;
   std::map<String, std::vector<Version>> versions;
   for ( const auto& info : *messages )
   {
      lastUid = std::max(lastUid, info.uid);

      // Ignore the messages which don't contain entries.
      const auto msgid = AdbParseMessageId(info.messageId);
      if ( !msgid )
         continue;

      versions[msgid->id].push_back({info.uid, msgid->rev});
   }

   std::vector<PendingDownload> downloads;
   for ( const auto& [id, all] : versions )
   {
      // Use the most recent version, or the one with the highest UID if
      // there are several of them, as all clients must make the same choice.
      const auto newest = std::max_element(all.begin(), all.end(),
         [](const Version& v1, const Version& v2)
         {
            return std::tie(v1.rev, v1.uid) < std::tie(v2.rev, v2.uid);
         });

      std::vector<ServerUid> duplicates;
      for ( const auto& v : all )
      {
         if ( v.uid != newest->uid )
            duplicates.push_back(v.uid);
      }

      const auto local = m_store.FindSyncEntry(m_book, id);

      if ( !duplicates.empty() )
      {
         wxLogMessage(_("Removing %zu older version(s) of the address book "
                        "entry \"%s\" from the server."),
                      duplicates.size(),
                      local ? GetLocalEntryName(*local) : id);
      }

      if ( !local || newest->rev > local->rev )
      {
         downloads.push_back({newest->uid, duplicates, local});
         continue;
      }

      for ( const auto uid : duplicates )
         MarkForDeletion(uid);

      if ( newest->rev == local->rev )
      {
         // This is the current version of the local entry, typically the
         // message we uploaded ourselves: just remember its UID. Notice that
         // the entry remains dirty if it was, it will be just uploaded again.
         if ( !ReplaceServerUid(*local, newest->uid) )
            return false;
      }
      else if ( local->deleted )
      {
         // The entry was deleted after this version was created, so the
         // message must be deleted, which will be done by the push.
         if ( !ReplaceServerUid(*local, newest->uid) )
            return false;
      }
      else // The local version is newer.
      {
         if ( local->dirty )
         {
            wxLogMessage(_("Changes to the address book entry \"%s\" done "
                           "on another machine were discarded, as it was "
                           "modified more recently on this one."),
                         GetLocalEntryName(*local));
         }

         MarkForDeletion(newest->uid);
      }
   }

   if ( !DownloadAll(downloads) )
      return false;

   // This must be done after downloading the new versions, as the messages
   // containing the old versions of the entries updated on another machine
   // were deleted.
   //
   // If we've just checked all messages in the folder, which happens during
   // the first synchronization and after its reset, we can also detect the
   // deletion of the entries whose message UIDs are not known.
   std::unordered_set<String> seenIds;
   if ( m_state.lastUid == 0 )
   {
      for ( const auto& [id, all] : versions )
         seenIds.insert(id);
   }

   ReportProgress(AdbSyncStep::Check);

   const auto uids = m_folder.GetAllUids();
   if ( !uids )
      return false;

   if ( !CheckDeleted(*uids, m_state.lastUid == 0 ? &seenIds : nullptr) )
      return false;

   // This must be done before DeleteMarked() clears the list of messages to
   // delete.
   const auto summary = GetSummaryAfterPull(*uids, lastUid);

   if ( !DeleteMarked() )
      return false;

   m_state.lastUid = lastUid;
   m_state.summary = summary;

   return m_store.SetBookSyncState(m_book, m_state);
}

bool
BookSynchronizer::DownloadAll(const std::vector<PendingDownload>& downloads)
{
   return ForEachBatch(AdbSyncStep::Download, downloads,
      [this](const std::vector<PendingDownload>& batch)
      {
         std::unordered_map<ServerUid, const PendingDownload*> byUid;
         std::vector<ServerUid> uids;
         for ( const auto& download : batch )
         {
            byUid[download.uid] = &download;
            uids.push_back(download.uid);
         }

         AdbSQLiteStore::Transaction transaction(m_store);

         bool ok = true;
         const auto callback = [&](ServerUid uid, const std::string& message)
         {
            if ( !ok )
               return;

            const auto it = byUid.find(uid);
            if ( it == byUid.end() )
               return;

            ok = ProcessDownloaded(*it->second, message);
         };

         return m_folder.GetMessages(uids, callback) &&
                  ok &&
                     transaction.Commit();
      });
}

bool
BookSynchronizer::ProcessDownloaded(const PendingDownload& download,
                                    const std::string& message)
{
   const auto data = AdbEntryFromMessage(message);
   if ( !data )
   {
      // The error was already logged, just skip this message, don't let it
      // prevent the synchronization of the other entries.
      return true;
   }

   const auto& local = download.local;
   if ( local )
   {
      if ( local->deleted )
      {
         wxLogMessage(_("Address book entry \"%s\" deleted on this machine "
                        "was restored, as it was modified more recently on "
                        "another one."),
                      GetEntryName(*data));
      }
      else if ( local->dirty )
      {
         wxLogMessage(_("Changes to the address book entry \"%s\" done on "
                        "this machine were discarded, as it was modified "
                        "more recently on another one."),
                      GetEntryName(*data));
      }
   }

   if ( !StoreEntry(*data, download.uid, local) )
      return false;

   for ( const auto uid : download.duplicates )
      MarkForDeletion(uid);

   m_result.downloaded++;

   return true;
}

bool
BookSynchronizer::StoreEntry(const AdbEntryData& data,
                             ServerUid uid,
                             const std::optional<SyncEntry>& local)
{
   if ( local )
      MarkOldVersionForDeletion(*local, uid);

   // Check if there is another entry with the same name in the same group:
   // this happens if the same entry was created on several machines and
   // they must be merged, as there can be only one of them.
   const auto otherId = m_store.FindEntry(m_book,
                                          data.path,
                                          data.fields[AdbField_NickName]);
   std::optional<AdbEntryData> other;
   if ( otherId )
   {
      other = m_store.LoadEntry(*otherId);
      if ( !other )
         return false;

      if ( other->meta.id == data.meta.id )
         other.reset();
   }

   if ( !other )
      return m_store.StoreServerEntry(m_book, data, uid).has_value();

   wxLogMessage(_("Address book entry \"%s\" was created on several "
                  "machines, its versions were merged."),
                GetEntryName(data));

   // All clients must keep the same entry, so use the one with the smaller
   // id and merge the other one into it.
   if ( data.meta.id < other->meta.id )
   {
      // Keep the downloaded entry, after deleting the local one, which also
      // deletes its message, if any, from the server during the push.
      if ( !m_store.DeleteEntry(*otherId) )
         return false;

      const auto id = m_store.StoreServerEntry(m_book, data, uid);
      if ( !id )
         return false;

      AdbEntryData merged = data;
      if ( AdbMergeEntryData(merged, *other) )
      {
         // This makes the entry dirty, so that it is uploaded again.
         merged.meta.modified = GetMergedRevision(data, *other);
         if ( !m_store.UpdateEntry(*id, merged) )
            return false;
      }
   }
   else
   {
      // Keep the local entry.
      AdbEntryData merged = *other;
      if ( AdbMergeEntryData(merged, data) )
      {
         merged.meta.modified = GetMergedRevision(data, *other);
         if ( !m_store.UpdateEntry(*otherId, merged) )
            return false;
      }

      // And remove the downloaded one, both from the server and locally, if
      // we had it, e.g. if it was moved to this group on another machine.
      // The message containing its old version was already marked for
      // deletion above.
      MarkForDeletion(uid);

      if ( local && !m_store.PurgeEntry(local->id) )
         return false;
   }

   return true;
}

bool
BookSynchronizer::CheckDeleted(const std::vector<ServerUid>& uids,
                               const std::unordered_set<String>* seenIds)
{
   const std::unordered_set<ServerUid> existing(uids.begin(), uids.end());

   AdbSQLiteStore::Transaction transaction(m_store);

   for ( const auto& entry : m_store.GetSyncEntries(m_book) )
   {
      // Entries which were never uploaded can't have been deleted.
      if ( !entry.serverUid )
         continue;

      if ( *entry.serverUid == AdbSQLiteStore::UNKNOWN_SERVER_UID )
      {
         // Normally we can only detect the deletion of the messages with
         // known UIDs, but if we've just checked all messages in the folder,
         // the message doesn't exist any more if we haven't seen it. Notice
         // that we can't rely on the UID still being unknown, as it is not
         // updated if the message couldn't be downloaded, for example.
         if ( !seenIds || seenIds->count(entry.uuid) )
            continue;
      }
      else if ( existing.count(*entry.serverUid) )
      {
         continue;
      }

      if ( !entry.deleted )
      {
         if ( entry.dirty )
         {
            // Don't lose the local changes, the entry will be uploaded
            // again by the push.
            wxLogMessage(_("Address book entry \"%s\" deleted on another "
                           "machine was kept, as it was modified on this "
                           "one."),
                         GetLocalEntryName(entry));
            continue;
         }

         m_result.deletedLocally++;
      }
      //else: Tombstone whose message was already deleted, nothing more to do.

      if ( !m_store.PurgeEntry(entry.id) )
         return false;
   }

   return transaction.Commit();
}

std::optional<FolderSummary>
BookSynchronizer::GetSummaryAfterPull(const std::vector<ServerUid>& uids,
                                      ServerUid lastUid) const
{
   const std::unordered_set<ServerUid> toDelete(m_toDelete.begin(),
                                                m_toDelete.end());

   FolderSummary summary;
   for ( const auto uid : uids )
   {
      // This message was added after we retrieved the new messages, so it
      // wasn't processed and the book doesn't reflect the folder contents.
      if ( uid > lastUid )
         return std::nullopt;

      if ( toDelete.count(uid) )
         continue;

      summary.count++;
      summary.lastUid = std::max(summary.lastUid, uid);
   }

   return summary;
}

bool BookSynchronizer::DeleteMarked()
{
   if ( m_toDelete.empty() )
      return true;

   if ( !m_folder.DeleteMessages(m_toDelete) || !m_folder.Expunge() )
      return false;

   m_toDelete.clear();

   return true;
}

// ----------------------------------------------------------------------------
// push
// ----------------------------------------------------------------------------

bool BookSynchronizer::Push()
{
   // Notice that the entries selected here must be the same as those
   // checked for by AdbSQLiteStore::HasChangesToPush().
   std::vector<SyncEntry> toUpload,
                          toDelete;
   for ( auto& entry : m_store.GetSyncEntries(m_book) )
   {
      if ( entry.deleted )
      {
         // Tombstones whose message UID is unknown must be kept until it
         // becomes known.
         if ( entry.serverUid != AdbSQLiteStore::UNKNOWN_SERVER_UID )
            toDelete.push_back(entry);
      }
      else if ( entry.dirty )
      {
         toUpload.push_back(entry);
      }
   }

   // Changing the folder makes its summary invalid, it will be updated by
   // the next pull.
   if ( (!toUpload.empty() || !toDelete.empty()) && !ForgetSummary() )
      return false;

   const bool uploaded = ForEachBatch(AdbSyncStep::Upload, toUpload,
      [this](const std::vector<SyncEntry>& batch)
      {
         std::vector<std::string> messages;
         std::vector<ServerUid> oldUids;
         for ( const auto& entry : batch )
         {
            const auto data = m_store.LoadEntry(entry.id);
            if ( !data )
               return false;

            messages.push_back(AdbEntryToMessage(*data));

            if ( entry.serverUid &&
                  *entry.serverUid != AdbSQLiteStore::UNKNOWN_SERVER_UID )
            {
               oldUids.push_back(*entry.serverUid);
            }
         }

         // Delete the old versions only after uploading the new ones and
         // mark the entries as uploaded only after doing both: if anything
         // goes wrong in between, the entries remain dirty and are uploaded
         // again, while the next pull finds the new messages and deletes
         // the remaining old ones.
         if ( !m_folder.AppendMessages(messages) )
            return false;

         if ( !oldUids.empty() && !m_folder.DeleteMessages(oldUids) )
            return false;

         AdbSQLiteStore::Transaction transaction(m_store);
         for ( const auto& entry : batch )
         {
            if ( !m_store.MarkEntryUploaded(entry.id) )
               return false;
         }

         if ( !transaction.Commit() )
            return false;

         m_result.uploaded += static_cast<int>(batch.size());

         return true;
      });

   if ( !uploaded )
      return false;

   const bool deleted = ForEachBatch(AdbSyncStep::Delete, toDelete,
      [this](const std::vector<SyncEntry>& batch)
      {
         std::vector<ServerUid> uids;
         for ( const auto& entry : batch )
         {
            // Tombstones are only created for the uploaded entries, but
            // check for it just in case.
            if ( entry.serverUid )
               uids.push_back(*entry.serverUid);
         }

         if ( !uids.empty() && !m_folder.DeleteMessages(uids) )
            return false;

         AdbSQLiteStore::Transaction transaction(m_store);
         for ( const auto& entry : batch )
         {
            if ( !m_store.PurgeEntry(entry.id) )
               return false;
         }

         if ( !transaction.Commit() )
            return false;

         m_result.deletedOnServer += static_cast<int>(batch.size());

         return true;
      });

   if ( !deleted )
      return false;

   if ( !toUpload.empty() || !toDelete.empty() )
   {
      if ( !m_folder.Expunge() )
         return false;
   }

   return true;
}

// ----------------------------------------------------------------------------
// helpers
// ----------------------------------------------------------------------------

void
BookSynchronizer::MarkOldVersionForDeletion(const SyncEntry& entry,
                                            ServerUid uid)
{
   if ( entry.serverUid &&
         *entry.serverUid != AdbSQLiteStore::UNKNOWN_SERVER_UID &&
            *entry.serverUid != uid )
   {
      MarkForDeletion(*entry.serverUid);
   }
}

bool BookSynchronizer::ReplaceServerUid(const SyncEntry& entry, ServerUid uid)
{
   MarkOldVersionForDeletion(entry, uid);

   return m_store.SetServerUid(entry.id, uid);
}

String BookSynchronizer::GetLocalEntryName(const SyncEntry& entry) const
{
   if ( !entry.deleted )
   {
      if ( const auto data = m_store.LoadEntry(entry.id) )
         return GetEntryName(*data);
   }

   return entry.uuid;
}

} // anonymous namespace

std::optional<AdbSyncResult>
AdbSyncBook(AdbSQLiteStore& store,
            AdbSQLiteStore::Id book,
            AdbSyncFolder& folder,
            const AdbSyncProgress& progress)
{
   const auto result = BookSynchronizer(store, book, folder, progress).Run();
   if ( !result )
      return std::nullopt;

   if ( *result != AdbSyncResult() )
   {
      wxLogMessage(_("Address book \"%s\" synchronized: %d entries "
                     "uploaded, %d downloaded, %d deleted locally and %d "
                     "deleted on the server."),
                   store.GetBookName(book),
                   result->uploaded,
                   result->downloaded,
                   result->deletedLocally,
                   result->deletedOnServer);
   }

   return result;
}
