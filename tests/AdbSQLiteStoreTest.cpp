///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/AdbSQLiteStoreTest.cpp
// Purpose:     Tests for the SQLite address book store
// Author:      Vadim Zeitlin
// Created:     2026-12-15
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#include "MTests.h"

#include "FakeClock.h"
#include "TempDatabase.h"

#include <wx/file.h>
#include <wx/log.h>

#include <sqlite3.h>

namespace
{

// Create entry data with the given name and some other fields.
AdbEntryData MakeEntry(const String& name, const String& path = String())
{
   static int s_counter = 0;

   AdbEntryData data;
   data.fields[AdbField_NickName] = name;
   data.fields[AdbField_FullName] = "Full " + name;
   data.fields[AdbField_EMail] = name.Lower() + "@example.com";
   data.meta.id = String::Format("00000000-0000-7000-8000-%012d", ++s_counter);
   data.meta.created = 1657013652;
   data.meta.modified = 1796844446;
   data.path = path;

   return data;
}

} // anonymous namespace

TEST_CASE("AdbSQLiteStore::Books", "[adb][store]")
{
   TempDatabase db;
   auto store = db.Open();

   CHECK( store->GetBookNames().empty() );
   CHECK( !store->FindBook("Personal") );

   const auto id = store->CreateBook("Personal");
   REQUIRE( id );
   CHECK( store->FindBook("Personal") == id );
   CHECK( store->FindBook("personal") == id );
   CHECK( store->GetBookName(*id) == "Personal" );

   CHECK( store->GetBookTitle(*id).empty() );
   CHECK( store->SetBookTitle(*id, "My contacts") );
   CHECK( store->GetBookTitle(*id) == "My contacts" );

   CHECK( store->GetBookDescription(*id).empty() );
   CHECK( store->SetBookDescription(*id, "People I know") );
   CHECK( store->GetBookDescription(*id) == "People I know" );

   {
      // Book names are case-insensitive, so this must fail.
      wxLogNull noLog;
      CHECK( !store->CreateBook("PERSONAL") );
   }

   const auto id2 = store->CreateBook("Autocollected");
   REQUIRE( id2 );
   CHECK( store->GetBookNames() ==
            std::vector<String>{"Autocollected", "Personal"} );

   CHECK( store->DeleteBook(*id2) );
   CHECK( store->GetBookNames() == std::vector<String>{"Personal"} );
}

TEST_CASE("AdbSQLiteStore::Entries", "[adb][store]")
{
   TempDatabase db;
   auto store = db.Open();

   const auto book = store->CreateBook("Test");
   REQUIRE( book );

   AdbEntryData data = MakeEntry("John");
   data.fields[AdbField_Comments] = String::FromUTF8("Line 1\nZ\xc3\xa9lie");
   data.fields[AdbField_ExpandPriority] = "-1";
   data.emails = {"second@example.com", "first@example.com"};
   data.folders = {"INBOX", "Lists/wx-dev"};
   data.meta.autoCollected = true;

   const auto entry = store->AddEntry(*book, data);
   REQUIRE( entry );

   CHECK( store->GetEntryCount(*book) == 1 );
   CHECK( store->GetEntryNames(*book, "") == std::vector<String>{"John"} );
   CHECK( store->FindEntry(*book, "", "John") == entry );
   CHECK( !store->FindEntry(*book, "", "john") );
   CHECK( store->FindEntryById(*book, data.meta.id) == entry );

   auto loaded = store->LoadEntry(*entry);
   REQUIRE( loaded );
   CHECK( *loaded == data );

   SECTION("Update")
   {
      data.fields[AdbField_FullName] = "John Doe";
      data.fields[AdbField_H_City] = "Paris";
      data.emails = {"third@example.com"};
      data.folders.clear();
      data.meta.created.reset();
      data.meta.autoCollected = false;
      CHECK( store->UpdateEntry(*entry, data) );

      loaded = store->LoadEntry(*entry);
      REQUIRE( loaded );
      CHECK( *loaded == data );
   }

   SECTION("ExpandPriority")
   {
      // Only -1 is preserved, the other values are lost.
      data.fields[AdbField_ExpandPriority] = "5";
      CHECK( store->UpdateEntry(*entry, data) );

      loaded = store->LoadEntry(*entry);
      REQUIRE( loaded );
      CHECK( loaded->fields[AdbField_ExpandPriority].empty() );

      data.fields[AdbField_ExpandPriority] = "-1";
      CHECK( store->UpdateEntry(*entry, data) );

      loaded = store->LoadEntry(*entry);
      REQUIRE( loaded );
      CHECK( loaded->fields[AdbField_ExpandPriority] == "-1" );
   }

   SECTION("Rename")
   {
      data.fields[AdbField_NickName] = "Johnny";
      data.path = "Friends";
      CHECK( store->UpdateEntry(*entry, data) );

      CHECK( store->GetEntryNames(*book, "").empty() );
      CHECK( store->GetEntryNames(*book, "Friends") ==
               std::vector<String>{"Johnny"} );
      CHECK( store->FindEntry(*book, "Friends", "Johnny") == entry );
   }

   SECTION("Duplicate")
   {
      wxLogNull noLog;

      // Same name in the same group.
      AdbEntryData data2 = MakeEntry("John");
      CHECK( !store->AddEntry(*book, data2) );

      // Same name in another group is fine.
      data2.path = "Other";
      CHECK( store->AddEntry(*book, data2) );

      // But not the same id.
      AdbEntryData data3 = MakeEntry("Jane");
      data3.meta.id = data.meta.id;
      CHECK( !store->AddEntry(*book, data3) );

      // Renaming to an existing name fails too.
      data3 = MakeEntry("Jane");
      const auto entry3 = store->AddEntry(*book, data3);
      REQUIRE( entry3 );
      data3.fields[AdbField_NickName] = "John";
      CHECK( !store->UpdateEntry(*entry3, data3) );
   }

   SECTION("Delete")
   {
      CHECK( store->DeleteEntry(*entry) );
      CHECK( store->GetEntryCount(*book) == 0 );
      CHECK( !store->FindEntry(*book, "", "John") );

      // The name can be reused after deleting the entry.
      CHECK( store->AddEntry(*book, MakeEntry("John")) );
   }

   SECTION("DeleteBook")
   {
      CHECK( store->DeleteBook(*book) );

      wxLogNull noLog;
      CHECK( !store->LoadEntry(*entry) );
   }
}

TEST_CASE("AdbSQLiteStore::SyncState", "[adb][store][sync]")
{
   TempDatabase db;
   auto store = db.Open();

   const auto book = store->CreateBook("Test");
   REQUIRE( book );

   auto state = store->GetBookSyncState(*book);
   REQUIRE( state );
   CHECK( *state == AdbSQLiteStore::BookSyncState() );

   AdbSQLiteStore::BookSyncState newState;
   newState.serverFolder = "Contacts/Test";
   newState.uidValidity = 1796844446;
   newState.lastUid = 17;
   CHECK( store->SetBookSyncState(*book, newState) );

   state = store->GetBookSyncState(*book);
   REQUIRE( state );
   CHECK( *state == newState );

   // Summary of an empty folder is different from no summary at all.
   newState.summary = AdbSQLiteStore::FolderSummary();
   CHECK( store->SetBookSyncState(*book, newState) );

   state = store->GetBookSyncState(*book);
   REQUIRE( state );
   CHECK( *state == newState );

   newState.summary->count = 12;
   newState.summary->lastUid = 15;
   CHECK( store->SetBookSyncState(*book, newState) );

   state = store->GetBookSyncState(*book);
   REQUIRE( state );
   CHECK( *state == newState );

   // Check that the state persists.
   store.reset();
   store = db.Open();
   state = store->GetBookSyncState(*book);
   REQUIRE( state );
   CHECK( *state == newState );

   CHECK( store->SetBookSyncState(*book, AdbSQLiteStore::BookSyncState()) );
   state = store->GetBookSyncState(*book);
   REQUIRE( state );
   CHECK( *state == AdbSQLiteStore::BookSyncState() );

   wxLogNull noLog;
   CHECK( !store->GetBookSyncState(*book + 1) );
}

TEST_CASE("AdbSQLiteStore::SyncEntries", "[adb][store][sync]")
{
   TempDatabase db;
   auto store = db.Open();

   const auto book = store->CreateBook("Test");
   REQUIRE( book );

   const AdbEntryData data = MakeEntry("John");
   const auto entry = store->AddEntry(*book, data);
   REQUIRE( entry );

   // New entries are dirty and were never uploaded.
   auto sync = store->FindSyncEntry(*book, data.meta.id);
   REQUIRE( sync );
   CHECK( sync->id == *entry );
   CHECK( sync->uuid == data.meta.id );
   CHECK( !sync->serverUid );
   CHECK( sync->rev == data.meta.modified );
   CHECK( sync->dirty );
   CHECK( !sync->deleted );

   CHECK( !store->FindSyncEntry(*book, MakeEntry("Jane").meta.id) );

   CHECK( store->HasChangesToPush(*book) );

   SECTION("RevisionFromCreated")
   {
      // The creation time is used if the modification time is unknown.
      AdbEntryData data2 = MakeEntry("Jim");
      data2.meta.modified.reset();
      REQUIRE( store->AddEntry(*book, data2) );

      sync = store->FindSyncEntry(*book, data2.meta.id);
      REQUIRE( sync );
      CHECK( sync->rev == data2.meta.created );

      data2 = MakeEntry("Joe");
      data2.meta.created.reset();
      data2.meta.modified.reset();
      REQUIRE( store->AddEntry(*book, data2) );

      sync = store->FindSyncEntry(*book, data2.meta.id);
      REQUIRE( sync );
      CHECK( !sync->rev );
   }

   SECTION("Upload")
   {
      CHECK( store->MarkEntryUploaded(*entry) );
      sync = store->FindSyncEntry(*book, data.meta.id);
      REQUIRE( sync );
      CHECK( sync->serverUid == AdbSQLiteStore::UNKNOWN_SERVER_UID );
      CHECK( !sync->dirty );
      CHECK( !store->HasChangesToPush(*book) );

      CHECK( store->SetServerUid(*entry, 42) );
      sync = store->FindSyncEntry(*book, data.meta.id);
      REQUIRE( sync );
      CHECK( sync->serverUid == 42 );
      CHECK( !sync->dirty );

      // Changing the entry makes it dirty again.
      CHECK( store->UpdateEntry(*entry, data) );
      sync = store->FindSyncEntry(*book, data.meta.id);
      REQUIRE( sync );
      CHECK( sync->serverUid == 42 );
      CHECK( sync->dirty );
      CHECK( store->HasChangesToPush(*book) );

      CHECK( store->ForgetServerUids(*book) );
      sync = store->FindSyncEntry(*book, data.meta.id);
      REQUIRE( sync );
      CHECK( sync->serverUid == AdbSQLiteStore::UNKNOWN_SERVER_UID );
   }

   SECTION("ForgetNeverUploaded")
   {
      // Entries never uploaded don't get the unknown UID.
      CHECK( store->ForgetServerUids(*book) );
      sync = store->FindSyncEntry(*book, data.meta.id);
      REQUIRE( sync );
      CHECK( !sync->serverUid );
   }

   SECTION("Tombstone")
   {
      // Deleting an entry which was never uploaded removes it completely.
      CHECK( store->DeleteEntry(*entry) );
      CHECK( !store->FindSyncEntry(*book, data.meta.id) );
      CHECK( store->GetSyncEntries(*book).empty() );
   }

   SECTION("TombstoneUploaded")
   {
      // But an entry which was uploaded becomes a tombstone, even if the
      // UID of its message is not known yet.
      CHECK( store->MarkEntryUploaded(*entry) );

      FakeClock clock(1800000000);
      CHECK( store->DeleteEntry(*entry) );
      CHECK( !store->FindEntryById(*book, data.meta.id) );

      sync = store->FindSyncEntry(*book, data.meta.id);
      REQUIRE( sync );
      CHECK( sync->deleted );
      CHECK( sync->dirty );
      CHECK( sync->serverUid == AdbSQLiteStore::UNKNOWN_SERVER_UID );

      // The deletion time is recorded.
      CHECK( sync->rev == clock.Now() );

      // But it can't be deleted from the server before its UID is known.
      CHECK( !store->HasChangesToPush(*book) );

      CHECK( store->SetServerUid(*entry, 42) );
      CHECK( store->HasChangesToPush(*book) );

      const auto all = store->GetSyncEntries(*book);
      REQUIRE( all.size() == 1 );
      CHECK( all[0].id == *entry );

      CHECK( store->PurgeEntry(*entry) );
      CHECK( !store->FindSyncEntry(*book, data.meta.id) );
      CHECK( store->GetSyncEntries(*book).empty() );
   }

   SECTION("TombstoneGroup")
   {
      AdbEntryData data2 = MakeEntry("Jane", "Friends");
      const auto entry2 = store->AddEntry(*book, data2);
      REQUIRE( entry2 );
      CHECK( store->SetServerUid(*entry2, 7) );

      CHECK( store->DeleteGroup(*book, "Friends") );

      sync = store->FindSyncEntry(*book, data2.meta.id);
      REQUIRE( sync );
      CHECK( sync->deleted );
      CHECK( sync->serverUid == 7 );
      REQUIRE( sync->rev );
      CHECK( *sync->rev != *data2.meta.modified );
   }

   SECTION("Purge")
   {
      CHECK( store->PurgeEntry(*entry) );
      CHECK( !store->FindSyncEntry(*book, data.meta.id) );
      CHECK( store->GetEntryCount(*book) == 0 );

      // FTS index must be updated too.
      CHECK( store->Lookup(*book, "", "Full", AdbLookup_FullName,
                           AdbLookup_StartsWith).empty() );
   }

   SECTION("ResetBookSyncState")
   {
      CHECK( store->SetServerUid(*entry, 42) );
      CHECK( store->MarkEntryUploaded(*entry) );

      const AdbEntryData data2 = MakeEntry("Jane");
      const auto entry2 = store->AddEntry(*book, data2);
      REQUIRE( entry2 );
      CHECK( store->SetServerUid(*entry2, 7) );
      CHECK( store->DeleteEntry(*entry2) );

      AdbSQLiteStore::BookSyncState state;
      state.serverFolder = "Old/Test";
      state.uidValidity = 1796844446;
      state.lastUid = 42;
      CHECK( store->SetBookSyncState(*book, state) );

      CHECK( store->ResetBookSyncState(*book, "New/Test") );

      // The tombstone is gone and the entry must be uploaded again.
      const auto all = store->GetSyncEntries(*book);
      REQUIRE( all.size() == 1 );
      CHECK( all[0].id == *entry );
      CHECK( !all[0].serverUid );
      CHECK( all[0].dirty );
      CHECK( !all[0].deleted );

      // The entry data is preserved.
      const auto loaded = store->LoadEntry(*entry);
      REQUIRE( loaded );
      CHECK( loaded->meta == data.meta );

      const auto newState = store->GetBookSyncState(*book);
      REQUIRE( newState );
      CHECK( newState->serverFolder == "New/Test" );
      CHECK( newState->uidValidity == 0 );
      CHECK( newState->lastUid == 0 );
   }
}

TEST_CASE("AdbSQLiteStore::StoreServerEntry", "[adb][store][sync]")
{
   TempDatabase db;
   auto store = db.Open();

   const auto book = store->CreateBook("Test");
   REQUIRE( book );

   AdbEntryData data = MakeEntry("John");
   data.emails = {"john.doe@example.org"};
   data.folders = {"INBOX"};
   data.meta.autoCollected = true;

   SECTION("New")
   {
      const auto entry = store->StoreServerEntry(*book, data, 5);
      REQUIRE( entry );

      const auto loaded = store->LoadEntry(*entry);
      REQUIRE( loaded );
      CHECK( *loaded == data );

      const auto sync = store->FindSyncEntry(*book, data.meta.id);
      REQUIRE( sync );
      CHECK( sync->serverUid == 5 );
      CHECK( !sync->dirty );
   }

   SECTION("Existing")
   {
      const auto entry = store->AddEntry(*book, data);
      REQUIRE( entry );

      data.fields[AdbField_FullName] = "John Doe";
      data.fields[AdbField_NickName] = "Johnny";
      data.path = "Friends";
      data.emails.clear();
      data.meta.modified = *data.meta.modified + 60;
      CHECK( store->StoreServerEntry(*book, data, 6) == entry );

      const auto loaded = store->LoadEntry(*entry);
      REQUIRE( loaded );
      CHECK( *loaded == data );

      const auto sync = store->FindSyncEntry(*book, data.meta.id);
      REQUIRE( sync );
      CHECK( sync->serverUid == 6 );
      CHECK( !sync->dirty );
   }

   SECTION("Tombstone")
   {
      const auto entry = store->AddEntry(*book, data);
      REQUIRE( entry );
      CHECK( store->SetServerUid(*entry, 3) );
      CHECK( store->DeleteEntry(*entry) );

      // Another entry with the same name may have been created after
      // deleting this one, so it is restored in another group.
      const auto other = store->AddEntry(*book, MakeEntry("John"));
      REQUIRE( other );

      data.path = "Restored";
      const auto restored = store->StoreServerEntry(*book, data, 8);
      REQUIRE( restored );

      const auto loaded = store->LoadEntry(*restored);
      REQUIRE( loaded );
      CHECK( *loaded == data );

      const auto sync = store->FindSyncEntry(*book, data.meta.id);
      REQUIRE( sync );
      CHECK( sync->id == *restored );
      CHECK( sync->serverUid == 8 );
      CHECK( !sync->dirty );
      CHECK( !sync->deleted );

      CHECK( store->GetSyncEntries(*book).size() == 2 );
   }

   SECTION("Conflict")
   {
      REQUIRE( store->AddEntry(*book, MakeEntry("John")) );

      wxLogNull noLog;
      CHECK( !store->StoreServerEntry(*book, data, 9) );
      CHECK( !store->FindSyncEntry(*book, data.meta.id) );
   }
}

TEST_CASE("AdbSQLiteStore::Groups", "[adb][store]")
{
   TempDatabase db;
   auto store = db.Open();

   const auto book = store->CreateBook("Test");
   REQUIRE( book );

   for ( const auto& path : { "", "Work", "Friends/Old", "Friends/Old/Very",
                              "Friends", "Friends/New", "Friends 2",
                              "Friends0" } )
   {
      REQUIRE( store->AddEntry(*book, MakeEntry("A", path)) );
      REQUIRE( store->AddEntry(*book, MakeEntry("B", path)) );
   }

   CHECK( store->GetEntryCount(*book) == 16 );

   CHECK( store->GetGroupNames(*book, "") ==
            std::vector<String>{"Friends", "Friends 2", "Friends0", "Work"} );
   CHECK( store->GetGroupNames(*book, "Friends") ==
            std::vector<String>{"New", "Old"} );
   CHECK( store->GetGroupNames(*book, "Friends/Old") ==
            std::vector<String>{"Very"} );
   CHECK( store->GetGroupNames(*book, "Work").empty() );
   CHECK( store->GetGroupNames(*book, "Nonexistent").empty() );

   CHECK( store->GetEntryNames(*book, "Friends/Old") ==
            std::vector<String>{"A", "B"} );

   CHECK( store->GroupExists(*book, "") );
   CHECK( store->GroupExists(*book, "Friends") );
   CHECK( store->GroupExists(*book, "Friends/Old/Very") );
   CHECK( !store->GroupExists(*book, "Friend") );
   CHECK( !store->GroupExists(*book, "Friends/Old/Very/Much") );

   CHECK( store->DeleteGroup(*book, "Friends") );
   CHECK( store->GetEntryCount(*book) == 8 );
   CHECK( !store->GroupExists(*book, "Friends") );
   CHECK( !store->GroupExists(*book, "Friends/Old") );
   CHECK( store->GetGroupNames(*book, "") ==
            std::vector<String>{"Friends 2", "Friends0", "Work"} );
}

TEST_CASE("AdbSQLiteStore::Order", "[adb][store]")
{
   TempDatabase db;
   auto store = db.Open();

   for ( const auto& name : { "beta", "Gamma", "alpha" } )
      REQUIRE( store->CreateBook(name) );

   const auto book = store->FindBook("alpha");
   REQUIRE( book );

   for ( const auto& name : { "b", "C", "a", "B" } )
   {
      REQUIRE( store->AddEntry(*book, MakeEntry(name)) );
      REQUIRE( store->AddEntry(*book, MakeEntry("x", name)) );
   }

   // All names are sorted case-insensitively, with the names differing only
   // in case sorted case-sensitively.
   CHECK( store->GetBookNames() ==
            std::vector<String>{"alpha", "beta", "Gamma"} );
   CHECK( store->GetEntryNames(*book, "") ==
            std::vector<String>{"a", "B", "b", "C"} );
   CHECK( store->GetGroupNames(*book, "") ==
            std::vector<String>{"a", "B", "b", "C"} );
}

TEST_CASE("AdbSQLiteStore::Persistence", "[adb][store]")
{
   TempDatabase db;

   AdbEntryData data = MakeEntry("John", "Friends");
   data.emails = {"other@example.com"};

   {
      auto store = db.Open();
      const auto book = store->CreateBook("Test");
      REQUIRE( book );
      CHECK( store->SetBookDescription(*book, "Description") );
      REQUIRE( store->AddEntry(*book, data) );
   }

   auto store = db.Open();
   const auto book = store->FindBook("Test");
   REQUIRE( book );
   CHECK( store->GetBookDescription(*book) == "Description" );

   const auto entry = store->FindEntry(*book, "Friends", "John");
   REQUIRE( entry );

   const auto loaded = store->LoadEntry(*entry);
   REQUIRE( loaded );
   CHECK( *loaded == data );
}

TEST_CASE("AdbSQLiteStore::Transaction", "[adb][store]")
{
   TempDatabase db;
   auto store = db.Open();

   const auto book = store->CreateBook("Test");
   REQUIRE( book );

   {
      AdbSQLiteStore::Transaction transaction(*store);
      REQUIRE( store->AddEntry(*book, MakeEntry("Rolled back")) );
   }

   CHECK( store->GetEntryCount(*book) == 0 );

   {
      AdbSQLiteStore::Transaction transaction(*store);
      REQUIRE( store->AddEntry(*book, MakeEntry("Committed")) );
      CHECK( transaction.Commit() );
   }

   CHECK( store->GetEntryNames(*book, "") ==
            std::vector<String>{"Committed"} );
}

TEST_CASE("AdbSQLiteStore::Generation", "[adb][store]")
{
   TempDatabase db;
   auto store = db.Open();

   auto generation = store->GetGeneration();
   CHECK( generation != 0 );

   const auto checkChanged = [&]()
   {
      CHECK( store->GetGeneration() != generation );
      generation = store->GetGeneration();
   };

   const auto book = store->CreateBook("Test");
   REQUIRE( book );
   checkChanged();

   const auto entry = store->AddEntry(*book, MakeEntry("John"));
   REQUIRE( entry );
   checkChanged();

   // Read-only operations don't change it.
   store->GetEntryNames(*book, "");
   store->LoadEntry(*entry);
   CHECK( store->GetGeneration() == generation );

   CHECK( store->UpdateEntry(*entry, MakeEntry("Jim")) );
   checkChanged();

   CHECK( store->DeleteEntry(*entry) );
   checkChanged();
}

TEST_CASE("AdbSQLiteStore::Errors", "[adb][store]")
{
   wxLogNull noLog;

   // Directory doesn't exist.
   CHECK( !AdbSQLiteStore::Open("/nonexistent/dir/test.db") );

   TempDatabase db;

   // File which is not a database.
   {
      wxFile file(db.GetPath(), wxFile::write);
      REQUIRE( file.Write("This is not a database") );
   }

   CHECK( !AdbSQLiteStore::Open(db.GetPath()) );
}

namespace
{

// Return the results of the lookup as a string of comma-separated full paths
// of the entries, each followed by the field in which it matched.
String DoLookup(const AdbSQLiteStore& store,
                AdbSQLiteStore::Id book,
                const String& what,
                int where = AdbLookup_NickName |
                            AdbLookup_FullName |
                            AdbLookup_EMail,
                int how = AdbLookup_StartsWith,
                const String& path = String())
{
   String result;
   for ( const auto& m : store.Lookup(book, path, what, where, how) )
   {
      if ( !result.empty() )
         result += ", ";

      if ( !m.path.empty() )
         result << m.path << '/';
      result << m.name << ':';

      switch ( m.match )
      {
         case AdbLookup_NickName:     result += "nick"; break;
         case AdbLookup_FullName:     result += "name"; break;
         case AdbLookup_Organization: result += "org";  break;
         case AdbLookup_HomePage:     result += "www";  break;
         case AdbLookup_EMail:        result += "mail"; break;
         default:                     result += "???";  break;
      }
   }

   return result;
}

} // anonymous namespace

TEST_CASE("AdbSQLiteStore::Lookup", "[adb][store]")
{
   TempDatabase db;
   auto store = db.Open();

   const auto book = store->CreateBook("Test");
   REQUIRE( book );

   auto john = MakeEntry("jdoe");
   john.fields[AdbField_FullName] = "John Doe";
   john.fields[AdbField_Organization] = "ACME Corp";
   john.emails.push_back("John@Work.org");
   REQUIRE( store->AddEntry(*book, john) );

   auto zelie = MakeEntry("zm");
   zelie.fields[AdbField_FullName] = String::FromUTF8("Z\xc3\xa9lie Martin");
   REQUIRE( store->AddEntry(*book, zelie) );

   auto elodie = MakeEntry(String::FromUTF8("\xc3\x89LODIE"));
   elodie.fields[AdbField_FullName].clear();
   elodie.fields[AdbField_FirstName] = String::FromUTF8("\xc3\x89lodie");
   elodie.fields[AdbField_FamilyName] = "Dupont";
   REQUIRE( store->AddEntry(*book, elodie) );

   auto ignored = MakeEntry("johnny");
   ignored.fields[AdbField_FullName] = "John Ignored";
   ignored.fields[AdbField_ExpandPriority] = "-1";
   REQUIRE( store->AddEntry(*book, ignored) );

   // Another book, which must not be searched.
   const auto other = store->CreateBook("Other");
   REQUIRE( other );
   REQUIRE( store->AddEntry(*other, MakeEntry("jdoe2")) );

   SECTION("StartsWith")
   {
      CHECK( DoLookup(*store, *book, "jd") == "jdoe:nick" );
      CHECK( DoLookup(*store, *book, "JO") == "jdoe:name" );

      // Names are matched by any word in them, ignoring accents.
      CHECK( DoLookup(*store, *book, "doe") == "jdoe:name" );
      CHECK( DoLookup(*store, *book, "zel") == "zm:name" );
      CHECK( DoLookup(*store, *book, "john d") == "jdoe:name" );
      CHECK( DoLookup(*store, *book, "john m") == "" );
      CHECK( DoLookup(*store, *book, "dup") ==
               String::FromUTF8("\xc3\x89LODIE:name") );

      // Non-ASCII characters are compared case-insensitively too, but only
      // if the current locale supports it.
      const String upperE = String::FromUTF8("\xc3\x89");
      if ( upperE.Lower() == String::FromUTF8("\xc3\xa9") )
      {
         CHECK( DoLookup(*store, *book, String::FromUTF8("\xc3\xa9lo")) ==
                  String::FromUTF8("\xc3\x89LODIE:nick") );
      }
      else
      {
         WARN( "Skipping non-ASCII case-insensitive lookup test." );
      }

      // All e-mail addresses are used.
      CHECK( DoLookup(*store, *book, "zm@") == "zm:mail" );
      CHECK( DoLookup(*store, *book, "john@w") == "jdoe:mail" );

      // Strings without any words don't match any names.
      CHECK( DoLookup(*store, *book, "@") == "" );
   }

   SECTION("Exact")
   {
      CHECK( DoLookup(*store, *book, "jd", AdbLookup_NickName,
                      AdbLookup_Match) == "" );
      CHECK( DoLookup(*store, *book, "JDOE", AdbLookup_NickName,
                      AdbLookup_Match) == "jdoe:nick" );
      CHECK( DoLookup(*store, *book, "john doe", AdbLookup_FullName,
                      AdbLookup_Match) == "jdoe:name" );
      CHECK( DoLookup(*store, *book, "john@work.org", AdbLookup_EMail,
                      AdbLookup_Match) == "jdoe:mail" );
   }

   SECTION("Substring")
   {
      CHECK( DoLookup(*store, *book, "OE", AdbLookup_FullName,
                      AdbLookup_Substring) == "jdoe:name" );
      CHECK( DoLookup(*store, *book, "work", AdbLookup_EMail,
                      AdbLookup_Substring) == "jdoe:mail" );
      CHECK( DoLookup(*store, *book, "corp", AdbLookup_Organization,
                      AdbLookup_Substring) == "jdoe:org" );
   }

   SECTION("Wildcards")
   {
      CHECK( DoLookup(*store, *book, "j*e") == "jdoe:nick" );
      CHECK( DoLookup(*store, *book, "j?e", AdbLookup_NickName,
                      AdbLookup_Substring) == "" );
      CHECK( DoLookup(*store, *book, "jd?e", AdbLookup_NickName,
                      AdbLookup_Substring) == "jdoe:nick" );
      CHECK( DoLookup(*store, *book, "*@work.*", AdbLookup_EMail,
                      AdbLookup_Match) == "jdoe:mail" );
   }

   SECTION("CaseSensitive")
   {
      CHECK( DoLookup(*store, *book, "JD", AdbLookup_NickName,
                      AdbLookup_StartsWith | AdbLookup_CaseSensitive) == "" );
      CHECK( DoLookup(*store, *book, "jd", AdbLookup_NickName,
                      AdbLookup_StartsWith | AdbLookup_CaseSensitive) ==
               "jdoe:nick" );
      CHECK( DoLookup(*store, *book, "John@", AdbLookup_EMail,
                      AdbLookup_StartsWith | AdbLookup_CaseSensitive) ==
               "jdoe:mail" );
   }

   SECTION("Changes")
   {
      const auto id = store->FindEntry(*book, "", "jdoe");
      REQUIRE( id );

      john.fields[AdbField_FullName] = "Jack Smith";
      john.emails.clear();
      REQUIRE( store->UpdateEntry(*id, john) );
      CHECK( DoLookup(*store, *book, "doe") == "" );
      CHECK( DoLookup(*store, *book, "smi") == "jdoe:name" );
      CHECK( DoLookup(*store, *book, "john@") == "" );

      REQUIRE( store->DeleteEntry(*id) );
      CHECK( DoLookup(*store, *book, "smi") == "" );
      CHECK( DoLookup(*store, *book, "jd") == "" );

      REQUIRE( store->DeleteBook(*book) );
      CHECK( DoLookup(*store, *book, "zel") == "" );

      // Check that the full text index was correctly updated by the triggers,
      // including when deleting the entries of the deleted book.
      sqlite3* raw = nullptr;
      REQUIRE( sqlite3_open(db.GetPath().utf8_str(), &raw) == SQLITE_OK );
      CHECK( sqlite3_exec(raw,
                          "INSERT INTO entries_names(entries_names) "
                          "VALUES('integrity-check')",
                          nullptr, nullptr, nullptr) == SQLITE_OK );

      sqlite3_stmt* stmt = nullptr;
      REQUIRE( sqlite3_prepare_v2(raw,
                                  "SELECT count(*) FROM entries_names "
                                  "WHERE entries_names MATCH 'zelie'",
                                  -1, &stmt, nullptr) == SQLITE_OK );
      REQUIRE( sqlite3_step(stmt) == SQLITE_ROW );
      CHECK( sqlite3_column_int(stmt, 0) == 0 );
      sqlite3_finalize(stmt);

      sqlite3_close(raw);
   }

   SECTION("Ignored")
   {
      const auto ids = store->FindHiddenEntries(*book);
      REQUIRE( ids.size() == 1 );

      const auto data = store->LoadEntry(ids[0]);
      REQUIRE( data );
      CHECK( data->fields[AdbField_NickName] == "johnny" );

      CHECK( store->FindEntriesByField(*book, AdbField_NickName, "zm").size()
               == 1 );
   }
}

TEST_CASE("AdbSQLiteStore::LookupOrder", "[adb][store]")
{
   TempDatabase db;
   auto store = db.Open();

   const auto book = store->CreateBook("Test");
   REQUIRE( book );

   for ( const auto& name : { "b", "a" } )
      REQUIRE( store->AddEntry(*book, MakeEntry(name)) );
   REQUIRE( store->AddEntry(*book, MakeEntry("x", "g")) );
   REQUIRE( store->AddEntry(*book, MakeEntry("y", "g/H")) );
   REQUIRE( store->AddEntry(*book, MakeEntry("z", "F")) );
   REQUIRE( store->AddEntry(*book, MakeEntry("w", "F/E/D")) );

   // The subgroups come first, before the entries of the group itself.
   CHECK( DoLookup(*store, *book, "*") ==
            "F/E/D/w:nick, F/z:nick, g/H/y:nick, g/x:nick, a:nick, b:nick" );
   CHECK( DoLookup(*store, *book, "*", AdbLookup_NickName,
                   AdbLookup_Substring, "g") == "g/H/y:nick, g/x:nick" );

   // Groups are returned in the same order and include the parent groups
   // without any entries.
   CHECK( store->GetAllGroupPaths(*book) ==
            std::vector<String>{"F/E/D", "F/E", "F", "g/H", "g"} );

   std::vector<String> paths{"a", "a/b", "B", "a/B/c", ""};
   AdbSQLiteStore::SortPathsForLookup(paths);
   CHECK( paths == std::vector<String>{"a/B/c", "a/b", "a", "B", ""} );
}
