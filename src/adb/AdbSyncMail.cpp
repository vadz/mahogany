///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbSyncMail.cpp
// Purpose:     Synchronization of the address books with a mail folder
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

#  include "MApplication.h"
#  include "Mdefaults.h"

#  include <wx/log.h>
#  include <wx/utils.h>
#endif //USE_PCH

#include <wx/progdlg.h>

#include "adb/AdbSyncMail.h"
#include "adb/ProvSQLite.h"

#include "MEvent.h"
#include "MFolder.h"
#include "MailFolderCC.h"
#include "Moptions.h"


// ============================================================================
// implementation
// ============================================================================

namespace
{

// AdbSyncFolder implementation using MailFolderCC.
class MailSyncFolder : public AdbSyncFolder
{
public:
   explicit MailSyncFolder(MailFolderCC& mf) : m_mf(mf) { }

   std::optional<ServerUid> GetUIDValidity() override
   {
      const UIdType uidValidity = m_mf.GetUIDValidity();
      if ( uidValidity == UID_ILLEGAL )
         return std::nullopt;

      return uidValidity;
   }

   std::optional<FolderSummary> GetSummary() override
   {
      MsgnoType count = 0;
      UIdType lastUid = 0;
      if ( !m_mf.GetMessageCountAndLastUID(count, lastUid) )
         return std::nullopt;

      return FolderSummary{count, lastUid};
   }

   std::optional<std::vector<MessageInfo>>
   GetMessagesAfter(ServerUid lastUid) override
   {
      std::vector<MessageInfo> infos;
      const auto callback = [&infos](UIdType uid, const char *messageId)
      {
         MessageInfo info;
         info.uid = uid;
         if ( messageId )
            info.messageId = String::FromUTF8(messageId);

         infos.push_back(info);
      };

      if ( !m_mf.GetMessageIdsAfter(lastUid, callback) )
         return std::nullopt;

      return infos;
   }

   std::optional<std::vector<ServerUid>> GetAllUids() override
   {
      UIdArray uids;
      if ( !m_mf.GetAllUIDs(uids) )
         return std::nullopt;

      return std::vector<ServerUid>(uids.begin(), uids.end());
   }

   bool GetMessages(const std::vector<ServerUid>& uids,
                    const MessageCallback& callback) override
   {
      std::string text;
      for ( const auto uid : uids )
      {
         if ( !m_mf.GetRawMessage(uid, text) )
            return false;

         // Empty text means that the message doesn't exist any more.
         if ( !text.empty() )
            callback(uid, text);
      }

      return true;
   }

   bool AppendMessages(const std::vector<std::string>& messages) override
   {
      // Mark the messages as seen, as there is no reason for them to appear
      // as new if the folder is viewed in a mail client.
      return m_mf.AppendRawMessages(messages, MailFolder::MSG_STAT_SEEN);
   }

   bool DeleteMessages(const std::vector<ServerUid>& uids) override
   {
      const UIdArray uidsToDelete(uids.begin(), uids.end());

      return m_mf.DeleteMessages(&uidsToDelete,
                                 MailFolder::DELETE_NO_EXPUNGE);
   }

   bool Expunge() override
   {
      // This function doesn't return anything, but logs the errors itself.
      m_mf.ExpungeMessages();

      return m_mf.IsOpened();
   }

private:
   MailFolderCC& m_mf;
};

// Return the folder used for synchronizing the book with the given name,
// creating it if it doesn't exist yet.
MFolder *GetOrCreateBookFolder(const MFolder& parent, const String& bookName)
{
   const String fullname = parent.GetFullName() + '/' + bookName;
   if ( MFolder * const folder = MFolder::Get(fullname) )
      return folder;

   if ( parent.GetType() != MF_IMAP )
   {
      wxLogError(_("Folder \"%s\" used for synchronizing the address books "
                   "must be an IMAP folder."),
                 parent.GetFullName());
      return nullptr;
   }

   // Don't add the delimiter if the parent is the root folder of the server.
   String path = MailFolder::GetLogicalMailboxName(parent.GetPath());
   if ( !path.empty() )
      path += MailFolder::GetFolderDelimiter(&parent);
   path += bookName;

   // The folder is created on the server when it's opened for the first time.
   MFolder * const folder = MFolder::Create(fullname, MF_IMAP);
   if ( !folder )
   {
      wxLogError(_("Failed to create the folder \"%s\" for synchronizing "
                   "the address book \"%s\"."),
                 fullname,
                 bookName);
      return nullptr;
   }

   folder->SetPath(path);

   MEventManager::Send(new MEventFolderTreeChangeData
                           (
                              fullname,
                              MEventFolderTreeChangeData::Create
                           ));

   return folder;
}

// Synchronize the book with its folder under the given parent.
std::optional<AdbSyncResult>
SyncBookWithFolderUnder(AdbSQLiteStore& store,
                        AdbSQLiteStore::Id book,
                        const MFolder& parent,
                        const AdbSyncProgress& progress)
{
   const String bookName = store.GetBookName(book);

   MFolder_obj folder(GetOrCreateBookFolder(parent, bookName));
   if ( !folder )
      return std::nullopt;

   const auto state = store.GetBookSyncState(book);
   if ( !state )
      return std::nullopt;

   // If the book was synchronized with a different folder before, the
   // information about it is useless and even harmful, as we'd consider all
   // the entries which are not in the new folder as deleted.
   const String fullname = folder->GetFullName();
   if ( state->serverFolder != fullname )
   {
      if ( !state->serverFolder.empty() )
      {
         wxLogMessage(_("Address book \"%s\" is now synchronized with the "
                        "folder \"%s\" instead of \"%s\", all its entries "
                        "will be uploaded to the new folder."),
                      bookName,
                      fullname,
                      state->serverFolder);
      }

      if ( !store.ResetBookSyncState(book, fullname) )
         return std::nullopt;
   }

   return AdbSyncBookWithFolder(store, book, folder, progress);
}

// Progress dialog shown while synchronizing the books.
class SyncProgressDialog
{
public:
   explicit SyncProgressDialog(wxWindow *parent)
      : m_dialog(_("Synchronizing address books"),
                 _("Synchronizing address books..."),
                 PROGRESS_RANGE,
                 parent,
                 wxPD_APP_MODAL | wxPD_ELAPSED_TIME)
   {
   }

   SyncProgressDialog(const SyncProgressDialog&) = delete;
   SyncProgressDialog& operator=(const SyncProgressDialog&) = delete;

   // Called before starting to synchronize the book with the given name.
   void StartBook(const String& name)
   {
      m_book = name;

      m_dialog.Pulse(String::Format(_("Synchronizing address book "
                                      "\"%s\"..."),
                                    m_book));
   }

   // Called with the progress of the current book.
   void Update(AdbSyncStep step, size_t done, size_t total)
   {
      String fmt;
      switch ( step )
      {
         case AdbSyncStep::Check:
            m_dialog.Pulse(String::Format(_("Checking address book \"%s\" "
                                            "on the server..."),
                                          m_book));
            return;

         case AdbSyncStep::Download:
            fmt = _("Downloading entries of address book \"%s\": "
                    "%zu of %zu");
            break;

         case AdbSyncStep::Upload:
            fmt = _("Uploading entries of address book \"%s\": %zu of %zu");
            break;

         case AdbSyncStep::Delete:
            fmt = _("Deleting entries of address book \"%s\" from the "
                    "server: %zu of %zu");
            break;
      }

      // Never reach the maximum value, as the dialog would either be hidden
      // or would wait for the user to close it if we did, and we reuse it
      // for all the steps.
      int value = 0;
      if ( total )
      {
         value = std::min(static_cast<int>(done * PROGRESS_RANGE / total),
                          PROGRESS_RANGE - 1);
      }

      m_dialog.Update(value, String::Format(fmt, m_book, done, total));
   }

private:
   static constexpr int PROGRESS_RANGE = 100;

   // Forbid background processing, e.g. checking for new mail on timer,
   // while synchronizing, as this could result in reentrant c-client calls.
   MAppCriticalSection m_appCS;

   wxProgressDialog m_dialog;

   // Name of the book being synchronized.
   String m_book;
};

} // anonymous namespace

std::optional<AdbSyncResult>
AdbSyncBookWithFolder(AdbSQLiteStore& store,
                      AdbSQLiteStore::Id book,
                      const MFolder *folder,
                      const AdbSyncProgress& progress)
{
   CHECK( folder, std::nullopt, "null folder" );

   MailFolder_obj mf(MailFolder::OpenFolder(folder));
   if ( !mf )
   {
      wxLogError(_("Failed to open the folder \"%s\" used for synchronizing "
                   "the address book \"%s\"."),
                 folder->GetFullName(),
                 store.GetBookName(book));
      return std::nullopt;
   }

   const auto mfCC = dynamic_cast<MailFolderCC *>(mf.get());
   if ( !mfCC )
   {
      wxLogError(_("Folder \"%s\" can't be used for synchronizing the "
                   "address book \"%s\"."),
                 folder->GetFullName(),
                 store.GetBookName(book));
      return std::nullopt;
   }

   MailSyncFolder syncFolder(*mfCC);

   return AdbSyncBook(store, book, syncFolder, progress);
}

bool AdbIsSyncConfigured()
{
   return !READ_APPCONFIG_TEXT(MP_ADB_SYNC_FOLDER).empty();
}

bool AdbSyncBooks(wxWindow *parent, const std::vector<String>& names)
{
   const String parentName = READ_APPCONFIG_TEXT(MP_ADB_SYNC_FOLDER);
   if ( parentName.empty() )
   {
      wxLogError(_("Address books synchronization is not configured, please "
                   "choose the folder to use for it in the \"Synchronize\" "
                   "page of the program options dialog."));
      return false;
   }

   MFolder_obj parentFolder(parentName);
   if ( !parentFolder )
   {
      wxLogError(_("Folder \"%s\" used for synchronizing the address books "
                   "doesn't exist."),
                 parentName);
      return false;
   }

   const auto store = GetSQLiteAdbStore();
   if ( !store )
      return false;

   wxBusyCursor busyCursor;

   SyncProgressDialog dialog(parent);
   const AdbSyncProgress progress =
      [&dialog](AdbSyncStep step, size_t done, size_t total)
   {
      dialog.Update(step, done, total);
   };

   bool ok = true;
   AdbSyncResult total;
   for ( const auto& name : names )
   {
      dialog.StartBook(name);

      std::optional<AdbSyncResult> result;
      if ( const auto book = store->FindBook(name) )
      {
         result = SyncBookWithFolderUnder(*store,
                                          *book,
                                          *parentFolder,
                                          progress);
      }
      else
      {
         wxLogError(_("Address book \"%s\" doesn't exist."), name);
      }

      if ( result )
      {
         total += *result;
      }
      else
      {
         wxLogError(_("Synchronizing the address book \"%s\" failed."),
                    name);
         ok = false;
      }
   }

   // The changes in each book were already logged by AdbSyncBook(), but
   // also log the total, which is shown as the main message if the log
   // messages are shown in a dialog, with the per-book ones in its details.
   if ( total != AdbSyncResult() )
   {
      wxLogMessage(_("Address books synchronized: %d entries uploaded, %d "
                     "downloaded, %d deleted locally and %d deleted on the "
                     "server."),
                   total.uploaded,
                   total.downloaded,
                   total.deletedLocally,
                   total.deletedOnServer);
   }

   return ok;
}

bool AdbSyncAllBooks(wxWindow *parent)
{
   const auto store = GetSQLiteAdbStore();
   if ( !store )
      return false;

   return AdbSyncBooks(parent, store->GetBookNames());
}
