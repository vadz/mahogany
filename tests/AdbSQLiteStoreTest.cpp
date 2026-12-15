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

#include "adb/AdbSQLiteStore.h"

#include <wx/file.h>
#include <wx/filename.h>
#include <wx/log.h>

namespace
{

// Temporary database file, removed when the object is destroyed.
class TempDatabase
{
public:
   TempDatabase()
      : m_path(wxFileName::CreateTempFileName("mtests-adb"))
   {
      REQUIRE( !m_path.empty() );

      // Remove the empty file created by CreateTempFileName(), we want to
      // check that the database is created if it doesn't exist.
      wxRemoveFile(m_path);
   }

   ~TempDatabase()
   {
      for ( const char* suffix : { "", "-wal", "-shm" } )
      {
         const String path = m_path + suffix;
         if ( wxFileExists(path) )
            wxRemoveFile(path);
      }
   }

   const String& GetPath() const { return m_path; }

   std::shared_ptr<AdbSQLiteStore> Open() const
   {
      auto store = AdbSQLiteStore::Open(m_path);
      REQUIRE( store );
      return store;
   }

private:
   const String m_path;
};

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
