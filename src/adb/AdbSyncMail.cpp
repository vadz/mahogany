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

#  include <wx/log.h>
#endif //USE_PCH

#include "adb/AdbSyncMail.h"

#include "MFolder.h"
#include "MailFolderCC.h"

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

} // anonymous namespace

std::optional<AdbSyncResult> AdbSyncBookWithFolder(AdbSQLiteStore& store,
                                                   AdbSQLiteStore::Id book,
                                                   const MFolder *folder)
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

   return AdbSyncBook(store, book, syncFolder);
}
