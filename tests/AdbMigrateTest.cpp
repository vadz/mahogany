///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/AdbMigrateTest.cpp
// Purpose:     Tests for migrating the .adb books to the SQLite store
// Author:      Vadim Zeitlin
// Created:     2026-12-16
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#include "MTests.h"

#include "adb/AdbMigrate.h"
#include "adb/ProvSQLite.h"

#include "TempDatabase.h"

#include <wx/datetime.h>

namespace
{

// Create entry data as it would be read from an .adb book.
AdbEntryData MakeOldEntry(const String& name,
                          const String& email,
                          const String& path = String())
{
   AdbEntryData data;
   data.fields[AdbField_NickName] = name;
   data.fields[AdbField_FullName] = name;
   data.fields[AdbField_EMail] = email;
   data.path = path;

   return data;
}

// Assign the unique id required for adding the entry to the store.
AdbEntryData WithId(AdbEntryData data)
{
   static int s_counter = 0;

   data.meta.id = String::Format("00000000-0000-7000-8000-%012d",
                                 ++s_counter);
   return data;
}

} // anonymous namespace

TEST_CASE("AdbMigrateEntry::Comment", "[adb][migrate]")
{
   AdbMigrateOptions options;
   AdbMigrateStats stats;

   AdbEntryData data = MakeOldEntry("John", "john@example.com");

   const time_t
      created = wxDateTime(5, wxDateTime::Jul, 2022, 11, 34, 12).GetTicks();

   SECTION("Autocollected")
   {
      data.fields[AdbField_Comments] =
         "This entry was automatically added on 05/Jul/2022 11:34:12.";

      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.fields[AdbField_Comments].empty() );
      CHECK( data.meta.autoCollected );
      CHECK( data.meta.created == created );
   }

   SECTION("Case")
   {
      data.fields[AdbField_Comments] =
         "This entry was automatically added on 05/JUL/2022 11:34:12.";

      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.meta.created == created );
   }

   SECTION("Other")
   {
      const String comments[] =
      {
         "This entry was automatically added on 05/Jul/2022 11:34:12. "
         "And then edited by the user.",
         "This entry was automatically added on 05/Foo/2022 11:34:12.",
         "This entry was automatically added on 05/Jul/2022.",
         "This entry was automatically added on .",
         "Just a comment.",
      };

      for ( const auto& comment : comments )
      {
         INFO( comment );

         data.fields[AdbField_Comments] = comment;
         REQUIRE( AdbMigrateEntry(data, options, stats) );
         CHECK( data.fields[AdbField_Comments] == comment );
         CHECK( !data.meta.autoCollected );
         CHECK( !data.meta.created );
      }
   }

   CHECK( stats.skipped == 0 );
}

TEST_CASE("AdbMigrateEntry::NameWithSlash", "[adb][migrate]")
{
   AdbMigrateOptions options;
   AdbMigrateStats stats;

   // The old code stored the entry with name "Sales/Team" as "Team" in the
   // subgroup "Sales" of its group.
   AdbEntryData data = MakeOldEntry("Team", "team@example.com");
   data.fields[AdbField_FullName] = "Sales/Team";

   SECTION("Root")
   {
      data.path = "Sales";
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.path == "" );
   }

   SECTION("Group")
   {
      data.path = "Work/Sales";
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.path == "Work" );
   }

   SECTION("Several")
   {
      data.fields[AdbField_FullName] = "Acme/Sales/Team";
      data.path = "Work/Acme/Sales";
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.path == "Work" );
   }

   SECTION("Different")
   {
      // Not stored in the subgroup named after the name.
      data.path = "Work/NotSales";
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.path == "Work/NotSales" );

      // This would match, but the nick name is different, so the slash in
      // the full name must have been entered by the user.
      data.fields[AdbField_NickName] = "sales";
      data.path = "Work/Sales";
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.path == "Work/Sales" );
   }

   // The nick name is not changed, as it can't contain slashes.
   CHECK( data.fields[AdbField_NickName] != "Sales/Team" );
}

TEST_CASE("AdbMigrateEntry::Autocollect", "[adb][migrate]")
{
   AdbMigrateOptions options;
   options.autocollectBook = true;
   options.ignoreAddress = [](const String& email)
   {
      return email.Contains("noreply");
   };

   AdbMigrateStats stats;

   SECTION("Folder")
   {
      AdbEntryData data = MakeOldEntry("John", "john@example.com",
                                       "Lists/wx-dev");
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.path == "" );
      CHECK( data.folders == std::vector<String>{"Lists/wx-dev"} );

      data = MakeOldEntry("John", "john@example.com");
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.folders.empty() );
   }

   SECTION("FolderAndSlash")
   {
      AdbEntryData data = MakeOldEntry("Team", "team@example.com",
                                       "INBOX/Sales");
      data.fields[AdbField_FullName] = "Sales/Team";
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.path == "" );
      CHECK( data.folders == std::vector<String>{"INBOX"} );
   }

   SECTION("Ignore")
   {
      AdbEntryData data = MakeOldEntry("Bot", "noreply@example.com");
      data.emails = { "bot@example.com", "noreply2@example.com" };
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.fields[AdbField_EMail] == "bot@example.com" );
      CHECK( data.emails.empty() );
      CHECK( stats.removedAddresses == 2 );
      CHECK( stats.skipped == 0 );

      data = MakeOldEntry("Bot", "noreply@example.com");
      CHECK( !AdbMigrateEntry(data, options, stats) );
      CHECK( stats.removedAddresses == 3 );
      CHECK( stats.skipped == 1 );
   }

   SECTION("NotAutocollect")
   {
      options.autocollectBook = false;

      AdbEntryData data = MakeOldEntry("Bot", "noreply@example.com", "Work");
      REQUIRE( AdbMigrateEntry(data, options, stats) );
      CHECK( data.path == "Work" );
      CHECK( data.folders.empty() );
      CHECK( data.fields[AdbField_EMail] == "noreply@example.com" );
      CHECK( stats.removedAddresses == 0 );
   }
}

TEST_CASE("AdbMergeEntryData", "[adb][migrate]")
{
   AdbEntryData data = MakeOldEntry("John", "john@example.com", "Work");
   data.fields[AdbField_Comments] = "Original comment";
   data.emails = { "john@work.example.com" };
   data.folders = { "INBOX" };
   data.meta.created = 2000;
   data.meta.autoCollected = true;

   AdbEntryData other = MakeOldEntry("Johnny", "JOHN@example.com", "Other");
   other.fields[AdbField_FullName] = "John Doe";
   other.fields[AdbField_Comments] = "Other comment";
   other.fields[AdbField_Organization] = "Acme";
   other.emails = { "John@Work.example.com", "jd@example.org" };
   other.folders = { "Lists", "INBOX" };
   other.meta.created = 1000;
   other.meta.autoCollected = true;

   CHECK( AdbMergeEntryData(data, other) );

   CHECK( data.fields[AdbField_NickName] == "John" );
   CHECK( data.path == "Work" );
   CHECK( data.fields[AdbField_FullName] == "John" );
   CHECK( data.fields[AdbField_Comments] == "Original comment" );
   CHECK( data.fields[AdbField_Organization] == "Acme" );
   CHECK( data.fields[AdbField_EMail] == "john@example.com" );
   CHECK( data.emails == std::vector<String>{"john@work.example.com",
                                             "jd@example.org"} );
   CHECK( data.folders == std::vector<String>{"INBOX", "Lists"} );
   CHECK( data.meta.created == 1000 );
   CHECK( data.meta.autoCollected );

   // Merging the same data again doesn't change anything.
   const AdbEntryData merged = data;
   CHECK( !AdbMergeEntryData(data, other) );
   CHECK( data == merged );

   SECTION("NoPrimary")
   {
      data.fields[AdbField_EMail].clear();
      data.emails.clear();

      CHECK( AdbMergeEntryData(data, other) );
      CHECK( data.fields[AdbField_EMail] == "JOHN@example.com" );
      CHECK( data.emails == std::vector<String>{"John@Work.example.com",
                                                "jd@example.org"} );
   }

   SECTION("NotAutocollected")
   {
      other.meta.autoCollected = false;
      CHECK( AdbMergeEntryData(data, other) );
      CHECK( !data.meta.autoCollected );
   }
}

TEST_CASE("AdbAddOrMergeEntry", "[adb][migrate]")
{
   TempDatabase db;
   auto store = db.Open();

   const auto book = store->CreateBook("test");
   REQUIRE( book );

   AdbMigrateStats stats;

   const auto add = [&](const AdbEntryData& data)
   {
      REQUIRE( AdbAddOrMergeEntry(*store, *book, WithId(data), stats) );
   };

   const auto load = [&](const String& path, const String& name)
   {
      const auto id = store->FindEntry(*book, path, name);
      REQUIRE( id );

      const auto data = store->LoadEntry(*id);
      REQUIRE( data );

      return *data;
   };

   AdbEntryData john = MakeOldEntry("John", "john@example.com");
   john.emails = { "jd@example.org" };
   john.folders = { "INBOX" };
   add(john);

   AdbEntryData jane = MakeOldEntry("Jane", "jane@example.com", "Work");
   jane.fields[AdbField_ExpandPriority] = "-1";
   add(jane);

   CHECK( stats.added == 2 );
   CHECK( stats.merged == 0 );

   SECTION("SameEMail")
   {
      AdbEntryData other = MakeOldEntry("Johnny", "John@Example.com");
      other.fields[AdbField_Organization] = "Acme";
      other.folders = { "Lists" };
      add(other);

      CHECK( stats.added == 2 );
      CHECK( stats.merged == 1 );
      CHECK( !store->FindEntry(*book, "", "Johnny") );

      const auto data = load("", "John");
      CHECK( data.fields[AdbField_Organization] == "Acme" );
      CHECK( data.folders == std::vector<String>{"INBOX", "Lists"} );
      CHECK( data.meta.modified );
   }

   SECTION("OtherEMail")
   {
      add(MakeOldEntry("Johnny", "JD@example.org", "Elsewhere"));
      CHECK( stats.merged == 1 );

      CHECK( store->GetEntryCount(*book) == 2 );
   }

   SECTION("Hidden")
   {
      // Entries used for expansion are not merged into the ones which are
      // not, as this would hide their addresses.
      AdbEntryData janet = MakeOldEntry("Janet", "JANE@example.com");
      janet.emails = { "janet@example.com" };
      add(janet);
      CHECK( stats.added == 3 );
      CHECK( stats.merged == 0 );

      CHECK( load("", "Janet").fields[AdbField_ExpandPriority].empty() );
      CHECK( load("Work", "Jane").emails.empty() );

      // But they are merged with the other entries which are.
      add(MakeOldEntry("Jane Doe", "janet@example.com"));
      CHECK( stats.added == 3 );
      CHECK( stats.merged == 1 );

      // And the hidden entries are merged with each other.
      AdbEntryData hidden = MakeOldEntry("Old Jane", "Jane@Example.com");
      hidden.fields[AdbField_ExpandPriority] = "-1";
      hidden.emails = { "jane.old@example.com" };
      add(hidden);
      CHECK( stats.added == 3 );
      CHECK( stats.merged == 2 );

      CHECK( load("Work", "Jane").emails ==
               std::vector<String>{"jane.old@example.com"} );
      CHECK( load("", "Janet").emails ==
               std::vector<String>{"janet@example.com"} );

      // Entries with the same name are merged in any case.
      AdbEntryData john2 = MakeOldEntry("John", "john.hidden@example.com");
      john2.fields[AdbField_ExpandPriority] = "-1";
      add(john2);
      CHECK( stats.added == 3 );
      CHECK( stats.merged == 3 );
   }

   SECTION("SameName")
   {
      add(MakeOldEntry("John", "john2@example.com"));
      CHECK( stats.added == 2 );
      CHECK( stats.merged == 1 );

      const auto data = load("", "John");
      CHECK( data.fields[AdbField_EMail] == "john@example.com" );
      CHECK( data.emails == std::vector<String>{"jd@example.org",
                                                "john2@example.com"} );

      // The same name in a different group is a different entry.
      add(MakeOldEntry("John", "john3@example.com", "Work"));
      CHECK( stats.added == 3 );
      CHECK( stats.merged == 1 );
   }

   SECTION("Again")
   {
      const auto before = load("", "John");

      // Migrating the same entries again doesn't change anything.
      add(john);
      add(jane);
      CHECK( stats.added == 2 );
      CHECK( stats.merged == 2 );
      CHECK( store->GetEntryCount(*book) == 2 );

      CHECK( load("", "John") == before );
   }
}

TEST_CASE("AdbMigrateBookList", "[adb][migrate]")
{
   wxArrayString books, providers;

   const auto add = [&](const char* book, const char* provider)
   {
      books.push_back(book);
      providers.push_back(provider);
   };

   add("/home/user/.M/work.adb", "FCDataProvider");
   add("friends.adb", "");
   add("other", "SQLiteDataProvider");
   add("/home/user/.M/autocollect.adb", "FCDataProvider");
   add("notmigrated.adb", "FCDataProvider");
   add("autocollect.adb", "FCDataProvider");

   // The provider of the last book is missing, it is autodetected.
   books.push_back("/home/user/old/work.adb");

   const auto getNewName = [](const String& name)
   {
      if ( name == "/home/user/.M/work.adb" )
         return String("work");
      if ( name == "friends.adb" )
         return String("friends");
      if ( name.EndsWith("autocollect.adb") )
         return String("autocollect");
      if ( name == "/home/user/old/work.adb" )
         return String("work-2");

      return String();
   };

   AdbMigrateBookList(books, providers, getNewName);

   const auto sqlite = String(SQLITE_ADB_PROVIDER_NAME);
   CHECK( books == wxArrayString{"work",
                                 "friends",
                                 "other",
                                 "autocollect",
                                 "notmigrated.adb",
                                 "work-2"} );
   CHECK( providers == wxArrayString{sqlite,
                                     sqlite,
                                     sqlite,
                                     sqlite,
                                     "FCDataProvider",
                                     sqlite} );
}
