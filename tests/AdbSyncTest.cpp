///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/AdbSyncTest.cpp
// Purpose:     Tests for the address books synchronization
// Author:      Vadim Zeitlin
// Created:     2026-12-17
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#include "MTests.h"

#include "FakeClock.h"
#include "TempDatabase.h"

#include "adb/AdbMessage.h"
#include "adb/AdbSync.h"

#include <wx/log.h>

#include <map>
#include <set>

namespace Catch
{

template <>
struct StringMaker<AdbSyncResult>
{
   static std::string convert(const AdbSyncResult& r)
   {
      return "{uploaded=" + std::to_string(r.uploaded) +
             ", downloaded=" + std::to_string(r.downloaded) +
             ", deletedLocally=" + std::to_string(r.deletedLocally) +
             ", deletedOnServer=" + std::to_string(r.deletedOnServer) + "}";
   }
};

} // namespace Catch

namespace
{

using Id = AdbSQLiteStore::Id;
using ServerUid = AdbSQLiteStore::ServerUid;

// Arbitrary time used as the start time in the tests.
constexpr time_t START_TIME = 1800000000;

// Return the result with the given number of changes.
AdbSyncResult Result(int uploaded,
                     int downloaded,
                     int deletedLocally = 0,
                     int deletedOnServer = 0)
{
   AdbSyncResult result;
   result.uploaded = uploaded;
   result.downloaded = downloaded;
   result.deletedLocally = deletedLocally;
   result.deletedOnServer = deletedOnServer;
   return result;
}

// Return the entry id with the given number, ids with smaller numbers are
// smaller.
String MakeId(int n)
{
   return String::Format("00000000-0000-7000-8000-%012d", n);
}

// Create an entry with the given name and id created now.
AdbEntryData MakeEntry(const String& name, int n)
{
   AdbEntryData data;
   data.fields[AdbField_NickName] = name;
   data.fields[AdbField_FullName] = "Full " + name;
   data.fields[AdbField_EMail] = name.Lower() + "@example.com";
   data.meta.id = MakeId(n);
   data.meta.created =
   data.meta.modified = AdbEntryMetadata::Now();

   return data;
}

// Return all e-mail addresses of the entry.
std::set<String> GetAllEMails(const AdbEntryData& data)
{
   std::set<String> emails(data.emails.begin(), data.emails.end());
   emails.insert(data.fields[AdbField_EMail]);
   return emails;
}

// Log target collecting all the messages, except the debug ones.
class LogCollector : public wxLog
{
public:
   LogCollector() : m_old(wxLog::SetActiveTarget(this)) { }
   ~LogCollector() override { wxLog::SetActiveTarget(m_old); }

   // Return true if any message contains the given text.
   bool Contains(const String& text) const
   {
      for ( const auto& msg : m_messages )
      {
         if ( msg.Contains(text) )
            return true;
      }

      return false;
   }

   void Clear() { m_messages.clear(); }

protected:
   void DoLogTextAtLevel(wxLogLevel level, const wxString& msg) override
   {
      if ( level <= wxLOG_Message )
         m_messages.push_back(msg);
   }

private:
   wxLog* const m_old;
   std::vector<String> m_messages;
};

// Folder storing the messages in memory.
class MemoryFolder : public AdbSyncFolder
{
public:
   // Append a message directly, return its UID.
   ServerUid Append(const std::string& message)
   {
      m_messages[m_nextUid] = message;
      return m_nextUid++;
   }

   // Return the number of messages.
   size_t GetCount() const { return m_messages.size(); }

   // Return the text of the message containing the entry with this id.
   std::string GetEntryMessage(const String& id) const
   {
      for ( const auto& [uid, message] : m_messages )
      {
         const auto msgid = AdbParseMessageId(GetMessageId(message));
         if ( msgid && msgid->id == id )
            return message;
      }

      return std::string();
   }

   // Simulate a reset of the folder, giving new UIDs to all messages.
   void Reset()
   {
      m_uidValidity++;

      std::map<ServerUid, std::string> messages;
      for ( auto& [uid, message] : m_messages )
         messages[m_nextUid++] = std::move(message);

      m_messages = std::move(messages);
   }

   // Make the next call to DeleteMessages() fail.
   void FailNextDelete() { m_failNextDelete = true; }

   // Number of calls to AppendMessages().
   int GetAppendCallsCount() const { return m_appendCalls; }

   // Number of calls to GetAllUids(), which is expensive for real folders.
   int GetListCallsCount() const { return m_listCalls; }

   // Append the given message during the next call to GetAllUids(), to
   // simulate another machine uploading it during synchronization.
   void AppendDuringNextListing(const std::string& message)
   {
      m_appendDuringListing = message;
   }


   std::optional<ServerUid> GetUIDValidity() override
   {
      return m_uidValidity;
   }

   std::optional<FolderSummary> GetSummary() override
   {
      FolderSummary summary;
      summary.count = m_messages.size();
      if ( !m_messages.empty() )
         summary.lastUid = m_messages.rbegin()->first;

      return summary;
   }

   std::optional<std::vector<MessageInfo>>
   GetMessagesAfter(ServerUid lastUid) override
   {
      std::vector<MessageInfo> infos;
      for ( auto it = m_messages.upper_bound(lastUid);
            it != m_messages.end();
            ++it )
      {
         infos.push_back({it->first, GetMessageId(it->second)});
      }

      return infos;
   }

   std::optional<std::vector<ServerUid>> GetAllUids() override
   {
      m_listCalls++;

      if ( !m_appendDuringListing.empty() )
      {
         Append(m_appendDuringListing);
         m_appendDuringListing.clear();
      }

      std::vector<ServerUid> uids;
      for ( const auto& [uid, message] : m_messages )
         uids.push_back(uid);

      return uids;
   }

   bool GetMessages(const std::vector<ServerUid>& uids,
                    const MessageCallback& callback) override
   {
      for ( const auto uid : uids )
      {
         const auto it = m_messages.find(uid);
         if ( it != m_messages.end() )
            callback(uid, it->second);
      }

      return true;
   }

   bool AppendMessages(const std::vector<std::string>& messages) override
   {
      m_appendCalls++;

      for ( const auto& message : messages )
         Append(message);

      return true;
   }

   bool DeleteMessages(const std::vector<ServerUid>& uids) override
   {
      if ( m_failNextDelete )
      {
         m_failNextDelete = false;
         wxLogError("Simulated deletion failure.");
         return false;
      }

      for ( const auto uid : uids )
      {
         if ( m_messages.count(uid) )
            m_deleted.insert(uid);
      }

      return true;
   }

   bool Expunge() override
   {
      for ( const auto uid : m_deleted )
         m_messages.erase(uid);

      m_deleted.clear();

      return true;
   }

private:
   // Extract the Message-ID header value from the message.
   static String GetMessageId(const std::string& message)
   {
      const std::string header = "\r\nMessage-ID: ";
      const size_t start = message.find(header);
      if ( start == std::string::npos )
         return String();

      const size_t end = message.find("\r\n", start + header.size());
      return message.substr(start + header.size(),
                            end - start - header.size());
   }

   ServerUid m_uidValidity = 1;
   ServerUid m_nextUid = 1;
   std::map<ServerUid, std::string> m_messages;
   std::set<ServerUid> m_deleted;
   bool m_failNextDelete = false;
   int m_appendCalls = 0;
   int m_listCalls = 0;
   std::string m_appendDuringListing;
};

// One of the machines using the same server folder.
class Machine
{
public:
   Machine()
      : m_store(m_db.Open())
   {
      const auto book = m_store->CreateBook("Test");
      REQUIRE( book );
      m_book = *book;
   }

   AdbSQLiteStore& GetStore() const { return *m_store; }
   Id GetBook() const { return m_book; }

   AdbSyncResult Sync(MemoryFolder& folder,
                      const AdbSyncProgress& progress = AdbSyncProgress())
   {
      const auto result = AdbSyncBook(*m_store, m_book, folder, progress);
      REQUIRE( result );
      return *result;
   }

   void Add(const AdbEntryData& data)
   {
      REQUIRE( m_store->AddEntry(m_book, data) );
   }

   std::optional<AdbEntryData> Find(const String& name,
                                    const String& path = String()) const
   {
      const auto id = m_store->FindEntry(m_book, path, name);
      if ( !id )
         return std::nullopt;

      return m_store->LoadEntry(*id);
   }

   // Modify the entry with the given name using the provided function.
   template <typename F>
   void Modify(const String& name, const F& func)
   {
      const auto id = m_store->FindEntry(m_book, String(), name);
      REQUIRE( id );

      auto data = m_store->LoadEntry(*id);
      REQUIRE( data );

      func(*data);
      data->meta.modified = AdbEntryMetadata::Now();

      REQUIRE( m_store->UpdateEntry(*id, *data) );
   }

   void SetFullName(const String& name, const String& fullName)
   {
      Modify(name, [&](AdbEntryData& data)
                   {
                      data.fields[AdbField_FullName] = fullName;
                   });
   }

   void Delete(const String& name)
   {
      const auto id = m_store->FindEntry(m_book, String(), name);
      REQUIRE( id );
      REQUIRE( m_store->DeleteEntry(*id) );
   }

   // Forget the summary of the folder, forcing a full synchronization.
   void ForgetSummary()
   {
      auto state = m_store->GetBookSyncState(m_book);
      REQUIRE( state );

      state->summary.reset();
      REQUIRE( m_store->SetBookSyncState(m_book, *state) );
   }

   bool HasSummary() const
   {
      const auto state = m_store->GetBookSyncState(m_book);
      REQUIRE( state );

      return state->summary.has_value();
   }

   size_t GetSyncEntriesCount() const
   {
      return m_store->GetSyncEntries(m_book).size();
   }

   // Check that all entries are synchronized and their UIDs are known.
   bool IsClean() const
   {
      for ( const auto& entry : m_store->GetSyncEntries(m_book) )
      {
         if ( entry.dirty ||
               entry.deleted ||
                  !entry.serverUid ||
                     *entry.serverUid == AdbSQLiteStore::UNKNOWN_SERVER_UID )
         {
            return false;
         }
      }

      return true;
   }

private:
   TempDatabase m_db;
   std::shared_ptr<AdbSQLiteStore> m_store;
   Id m_book = 0;
};

// Fixture with two machines sharing the same folder.
class SyncFixture
{
public:
   SyncFixture() = default;

   // Add two entries on the first machine and synchronize both of them.
   void AddInitialEntries()
   {
      a.Add(MakeEntry("john", 1));
      a.Add(MakeEntry("jane", 2));

      CHECK( a.Sync(folder) == Result(2, 0) );
      CHECK( a.IsClean() );
      CHECK( folder.GetCount() == 2 );

      CHECK( b.Sync(folder) == Result(0, 2) );
      CHECK( b.IsClean() );
      CHECK( b.Find("john") == a.Find("john") );
      CHECK( b.Find("jane") == a.Find("jane") );

      CheckNothingToDo();
   }

   // Check that synchronizing both machines doesn't do anything.
   void CheckNothingToDo()
   {
      CHECK( a.Sync(folder) == AdbSyncResult() );
      CHECK( b.Sync(folder) == AdbSyncResult() );

      // The above is normally done without checking all messages, so also
      // check that the full synchronization doesn't find anything to do
      // neither, i.e. that the summary of the folder could be trusted.
      a.ForgetSummary();
      b.ForgetSummary();

      CHECK( a.Sync(folder) == AdbSyncResult() );
      CHECK( b.Sync(folder) == AdbSyncResult() );

      CHECK( a.HasSummary() );
      CHECK( b.HasSummary() );
   }

   FakeClock clock{START_TIME};
   LogCollector log;
   MemoryFolder folder;
   Machine a, b;
};

} // anonymous namespace

TEST_CASE_METHOD(SyncFixture, "AdbSync", "[adb][sync]")
{
   AddInitialEntries();

   SECTION("Modify")
   {
      clock.Advance();
      a.SetFullName("john", "John Smith");

      CHECK( a.Sync(folder) == Result(1, 0) );
      CHECK( folder.GetCount() == 2 );

      CHECK( b.Sync(folder) == Result(0, 1) );
      REQUIRE( b.Find("john") );
      CHECK( b.Find("john")->fields[AdbField_FullName] == "John Smith" );
      CHECK( b.Find("john") == a.Find("john") );
      CHECK( a.IsClean() );
      CHECK( b.IsClean() );

      CheckNothingToDo();
   }

   SECTION("Move")
   {
      clock.Advance();
      a.Modify("john", [](AdbEntryData& data) { data.path = "Friends"; });

      CHECK( a.Sync(folder) == Result(1, 0) );
      CHECK( b.Sync(folder) == Result(0, 1) );
      CHECK( !b.Find("john") );
      CHECK( b.Find("john", "Friends") );

      CheckNothingToDo();
   }

   SECTION("Delete")
   {
      clock.Advance();
      a.Delete("john");

      CHECK( a.Sync(folder) == Result(0, 0, 0, 1) );
      CHECK( folder.GetCount() == 1 );
      CHECK( a.GetSyncEntriesCount() == 1 );

      CHECK( b.Sync(folder) == Result(0, 0, 1, 0) );
      CHECK( !b.Find("john") );
      CHECK( b.GetSyncEntriesCount() == 1 );

      CheckNothingToDo();
   }

   SECTION("ConcurrentModify")
   {
      clock.Advance();
      a.SetFullName("john", "John A");
      clock.Advance();
      b.SetFullName("john", "John B");

      // The newest change wins independently of the synchronization order.
      SECTION("NewerSyncedLast")
      {
         CHECK( a.Sync(folder) == Result(1, 0) );

         CHECK( b.Sync(folder) == Result(1, 0) );
         CHECK( log.Contains("were discarded") );

         CHECK( a.Sync(folder) == Result(0, 1) );
      }

      SECTION("NewerSyncedFirst")
      {
         CHECK( b.Sync(folder) == Result(1, 0) );

         CHECK( a.Sync(folder) == Result(0, 1) );
         CHECK( log.Contains("were discarded") );
      }

      CHECK( a.Find("john")->fields[AdbField_FullName] == "John B" );
      CHECK( b.Find("john") == a.Find("john") );
      CHECK( folder.GetCount() == 2 );

      CheckNothingToDo();
   }

   SECTION("DeleteModified")
   {
      clock.Advance();
      b.SetFullName("john", "John B");
      clock.Advance();
      a.Delete("john");

      // The deletion is newer, so it wins, if the modification is
      // synchronized first.
      CHECK( b.Sync(folder) == Result(1, 0) );
      CHECK( a.Sync(folder) == Result(0, 0, 0, 1) );
      CHECK( b.Sync(folder) == Result(0, 0, 1, 0) );

      CHECK( !a.Find("john") );
      CHECK( !b.Find("john") );
      CHECK( folder.GetCount() == 1 );

      CheckNothingToDo();
   }

   SECTION("ModifyDeleted")
   {
      clock.Advance();
      a.Delete("john");
      clock.Advance();
      b.SetFullName("john", "John B");

      // The modification is newer, so it wins.
      SECTION("DeletionSyncedFirst")
      {
         CHECK( a.Sync(folder) == Result(0, 0, 0, 1) );

         CHECK( b.Sync(folder) == Result(1, 0) );
         CHECK( log.Contains("was kept") );

         CHECK( a.Sync(folder) == Result(0, 1) );
      }

      SECTION("ModificationSyncedFirst")
      {
         CHECK( b.Sync(folder) == Result(1, 0) );

         CHECK( a.Sync(folder) == Result(0, 1) );
         CHECK( log.Contains("was restored") );
      }

      REQUIRE( a.Find("john") );
      CHECK( a.Find("john")->fields[AdbField_FullName] == "John B" );
      CHECK( b.Find("john") == a.Find("john") );
      CHECK( folder.GetCount() == 2 );

      CheckNothingToDo();
   }

   SECTION("OlderModificationAfterDeletion")
   {
      // Unlike above, the modification is older than the deletion, but it
      // still wins, as the tombstone doesn't exist any more when it is
      // synchronized, which ensures that no changes are lost.
      clock.Advance();
      b.SetFullName("john", "John B");
      clock.Advance();
      a.Delete("john");

      CHECK( a.Sync(folder) == Result(0, 0, 0, 1) );
      CHECK( b.Sync(folder) == Result(1, 0) );
      CHECK( a.Sync(folder) == Result(0, 1) );

      REQUIRE( a.Find("john") );
      CHECK( b.Find("john") == a.Find("john") );

      CheckNothingToDo();
   }

   SECTION("Crash")
   {
      clock.Advance();
      a.SetFullName("john", "John Smith");

      // Simulate a crash after uploading the new version of the entry but
      // before deleting the old one.
      folder.FailNextDelete();
      CHECK( !AdbSyncBook(a.GetStore(), a.GetBook(), folder) );
      CHECK( folder.GetCount() == 3 );

      SECTION("OtherMachineFirst")
      {
         // The other machine gets the new version and removes the old one.
         CHECK( b.Sync(folder) == Result(0, 1) );
         CHECK( folder.GetCount() == 2 );

         // And this machine uploads it again.
         CHECK( a.Sync(folder) == Result(1, 0) );
      }

      SECTION("SameMachineFirst")
      {
         CHECK( a.Sync(folder) == Result(1, 0) );
         CHECK( folder.GetCount() == 2 );

         CHECK( b.Sync(folder) == Result(0, 1) );
      }

      CHECK( folder.GetCount() == 2 );
      CHECK( b.Find("john") == a.Find("john") );
      CHECK( a.IsClean() );
      CHECK( b.IsClean() );

      CheckNothingToDo();
   }

   SECTION("Duplicate")
   {
      const std::string oldMessage = folder.GetEntryMessage(MakeId(1));
      REQUIRE( !oldMessage.empty() );

      clock.Advance();
      a.SetFullName("john", "John Smith");
      CHECK( a.Sync(folder) == Result(1, 0) );

      // Add a copy of the old version of the entry, as if another machine
      // crashed before deleting it after uploading a new one.
      folder.Append(oldMessage);
      CHECK( folder.GetCount() == 3 );

      CHECK( b.Sync(folder) == Result(0, 1) );
      CHECK( log.Contains("older version") );
      CHECK( folder.GetCount() == 2 );
      CHECK( b.Find("john") == a.Find("john") );

      CheckNothingToDo();
   }

   SECTION("UIDValidity")
   {
      folder.Reset();

      CHECK( a.Sync(folder) == AdbSyncResult() );
      CHECK( log.Contains("was reset") );
      CHECK( a.IsClean() );

      CHECK( b.Sync(folder) == AdbSyncResult() );
      CHECK( b.IsClean() );
      CHECK( folder.GetCount() == 2 );

      // Check that the new UIDs are used correctly.
      clock.Advance();
      a.Delete("john");
      CHECK( a.Sync(folder) == Result(0, 0, 0, 1) );
      CHECK( b.Sync(folder) == Result(0, 0, 1, 0) );

      CheckNothingToDo();
   }

   SECTION("DeleteAfterReset")
   {
      // The tombstone has the UID which is not valid any more, so it must
      // be found again.
      folder.Reset();
      clock.Advance();
      a.Delete("john");

      CHECK( a.Sync(folder) == Result(0, 0, 0, 1) );
      CHECK( folder.GetCount() == 1 );
      CHECK( a.GetSyncEntriesCount() == 1 );

      CHECK( b.Sync(folder) == Result(0, 0, 1, 0) );

      CheckNothingToDo();
   }

   SECTION("ChangeFolder")
   {
      // Switching to another, empty, folder must upload all entries to it
      // rather than consider that they were deleted on the server.
      MemoryFolder folder2;
      REQUIRE( a.GetStore().ResetBookSyncState(a.GetBook(), "New") );
      CHECK( a.Sync(folder2) == Result(2, 0) );
      CHECK( a.IsClean() );
      CHECK( folder2.GetCount() == 2 );

      // The other machine uploads its entries again, as it can't know if
      // they had been modified since the version on the server, but the
      // old messages are replaced with the new ones.
      REQUIRE( b.GetStore().ResetBookSyncState(b.GetBook(), "New") );
      CHECK( b.Sync(folder2) == Result(2, 0) );
      CHECK( b.IsClean() );
      CHECK( folder2.GetCount() == 2 );

      CHECK( a.Sync(folder2) == AdbSyncResult() );
      CHECK( a.IsClean() );
      CHECK( b.Find("john") == a.Find("john") );
      CHECK( b.Find("jane") == a.Find("jane") );
   }

   SECTION("Foreign")
   {
      // Messages not containing entries are just ignored.
      folder.Append("From: someone@example.com\r\n"
                    "Message-ID: <12345@example.com>\r\n"
                    "Subject: Hello\r\n"
                    "\r\n"
                    "Hello\r\n");

      CheckNothingToDo();
      CHECK( folder.GetCount() == 3 );
   }

   SECTION("Invalid")
   {
      // Invalid messages are skipped after giving an error.
      folder.Append("From: someone@example.com\r\n"
                    "Message-ID: <" + MakeId(9).ToStdString() +
                    ".20300101T000000Z@mahogany>\r\n"
                    "Subject: Hello\r\n"
                    "\r\n"
                    "Hello\r\n");

      CheckNothingToDo();
      CHECK( log.Contains("valid vCard") );
      CHECK( folder.GetCount() == 3 );
   }
}

TEST_CASE_METHOD(SyncFixture, "AdbSync::Summary", "[adb][sync]")
{
   AddInitialEntries();

   // When nothing changes, the messages in the folder are not checked.
   int listCalls = folder.GetListCallsCount();
   CHECK( a.Sync(folder) == AdbSyncResult() );
   CHECK( b.Sync(folder) == AdbSyncResult() );
   CHECK( folder.GetListCallsCount() == listCalls );

   // When there are only local changes, there is only the pull after
   // pushing them.
   clock.Advance();
   a.SetFullName("john", "John Smith");
   CHECK( a.Sync(folder) == Result(1, 0) );
   CHECK( folder.GetListCallsCount() == listCalls + 1 );

   // And the other machine notices the change in the folder.
   listCalls = folder.GetListCallsCount();
   CHECK( b.Sync(folder) == Result(0, 1) );
   CHECK( folder.GetListCallsCount() == listCalls + 1 );
   CHECK( b.Find("john") == a.Find("john") );

   SECTION("AppendDuringSync")
   {
      // A message added by another machine during the synchronization is
      // not processed by it, so the summary of the folder including it must
      // not be stored, otherwise it would never be downloaded.
      folder.AppendDuringNextListing(
         AdbEntryToMessage(MakeEntry("jim", 3)));

      clock.Advance();
      b.SetFullName("jane", "Jane Doe");
      CHECK( b.Sync(folder) == Result(1, 0) );
      CHECK( !b.HasSummary() );

      CHECK( b.Sync(folder) == Result(0, 1) );
      CHECK( b.Find("jim") );

      CHECK( a.Sync(folder) == Result(0, 2) );
      CHECK( a.Find("jim") == b.Find("jim") );
      CHECK( a.Find("jane") == b.Find("jane") );
   }

   SECTION("DeleteLast")
   {
      // Deleting the last message changes only the number of messages.
      clock.Advance();
      a.Delete("john");
      CHECK( a.Sync(folder) == Result(0, 0, 0, 1) );
      CHECK( b.Sync(folder) == Result(0, 0, 1, 0) );
   }

   CheckNothingToDo();
}

TEST_CASE_METHOD(SyncFixture, "AdbSync::Merge", "[adb][sync]")
{
   // Create the entry with the same name on both machines.
   auto dataA = MakeEntry("john", 1);
   dataA.fields[AdbField_EMail] = "john@a.example.com";
   auto dataB = MakeEntry("john", 2);
   dataB.fields[AdbField_EMail] = "john@b.example.com";
   dataB.fields[AdbField_Comments] = "Created on B";

   // Check that the result doesn't depend on which entry has the smaller
   // id, as long as they are merged into the one with the smaller id.
   String idKept;
   SECTION("SmallerSyncedFirst")
   {
      idKept = dataA.meta.id;
   }

   SECTION("LargerSyncedFirst")
   {
      std::swap(dataA.meta.id, dataB.meta.id);
      idKept = dataB.meta.id;
   }

   a.Add(dataA);
   b.Add(dataB);

   CHECK( a.Sync(folder) == Result(1, 0) );

   const auto result = b.Sync(folder);
   CHECK( result.uploaded == 1 );
   CHECK( log.Contains("were merged") );

   CHECK( a.Sync(folder) == Result(0, 1) );

   const auto john = a.Find("john");
   REQUIRE( john );
   CHECK( john->meta.id == idKept );
   CHECK( GetAllEMails(*john) ==
            std::set<String>{"john@a.example.com", "john@b.example.com"} );
   CHECK( john->fields[AdbField_Comments] == "Created on B" );
   CHECK( b.Find("john") == john );

   CHECK( folder.GetCount() == 1 );
   CHECK( a.GetSyncEntriesCount() == 1 );
   CHECK( b.GetSyncEntriesCount() == 1 );
   CHECK( a.IsClean() );
   CHECK( b.IsClean() );

   CheckNothingToDo();
}

TEST_CASE_METHOD(SyncFixture, "AdbSync::Many", "[adb][sync]")
{
   // Record the progress reports as strings for easy comparison.
   std::vector<std::string> steps;
   const auto progress = [&steps](AdbSyncStep step, size_t done, size_t total)
   {
      std::string s;
      switch ( step )
      {
         case AdbSyncStep::Check:    s = "check"; break;
         case AdbSyncStep::Download: s = "download"; break;
         case AdbSyncStep::Upload:   s = "upload"; break;
         case AdbSyncStep::Delete:   s = "delete"; break;
      }

      if ( total )
         s += " " + std::to_string(done) + "/" + std::to_string(total);

      steps.push_back(s);
   };

   const int count = 250;
   for ( int n = 0; n < count; n++ )
      a.Add(MakeEntry(String::Format("entry%d", n), n + 1));

   CHECK( a.Sync(folder, progress) == Result(count, 0) );
   CHECK( folder.GetAppendCallsCount() == 3 );
   CHECK( folder.GetCount() == count );
   CHECK( a.IsClean() );

   // There are two checks in each pull and the second pull is done because
   // the entries were uploaded.
   CHECK( steps == std::vector<std::string>{
                     "check",
                     "check",
                     "upload 0/250",
                     "upload 100/250",
                     "upload 200/250",
                     "upload 250/250",
                     "check",
                     "check",
                  } );

   steps.clear();
   CHECK( b.Sync(folder, progress) == Result(0, count) );
   CHECK( b.GetSyncEntriesCount() == count );
   CHECK( b.IsClean() );

   CHECK( steps == std::vector<std::string>{
                     "check",
                     "download 0/250",
                     "download 100/250",
                     "download 200/250",
                     "download 250/250",
                     "check",
                  } );

   SECTION("Delete")
   {
      clock.Advance();
      for ( int n = 0; n < 150; n++ )
         b.Delete(String::Format("entry%d", n));

      // The folder didn't change since the last synchronization, so there
      // is no pull before the push, but there is one after it, to update
      // the folder summary.
      steps.clear();
      CHECK( b.Sync(folder, progress) == Result(0, 0, 0, 150) );
      CHECK( steps == std::vector<std::string>{
                        "delete 0/150",
                        "delete 100/150",
                        "delete 150/150",
                        "check",
                        "check",
                     } );

      CHECK( a.Sync(folder) == Result(0, 0, 150, 0) );
      CHECK( folder.GetCount() == count - 150 );
   }

   CheckNothingToDo();
}
