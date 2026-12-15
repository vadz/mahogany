///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/AdbVCardTest.cpp
// Purpose:     Tests for conversion between ADB entries and vCards
// Author:      Vadim Zeitlin
// Created:     2026-12-10
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#include "MTests.h"

#include "adb/AdbVCard.h"

#include <wx/arrstr.h>

namespace
{

// Convert the data to vCard text and back.
AdbEntryData RoundTrip(const AdbEntryData& data)
{
   const std::string text = vCard::Write(AdbEntryToVCard(data));

   wxArrayString errors;
   const auto cards = vCard::Parse(text, &errors);
   CHECK( errors.empty() );
   REQUIRE( cards.size() == 1 );

   return AdbEntryFromVCard(cards[0]);
}

// Check that all fields are the same, to give better messages than just
// comparing the entire structs.
void CheckSame(const AdbEntryData& data, const AdbEntryData& data2)
{
   for ( size_t n = 0; n < AdbField_Max; n++ )
   {
      INFO("field " << n);
      CHECK( data2.fields[n] == data.fields[n] );
   }

   CHECK( data2.emails == data.emails );
   CHECK( data2.meta.id == data.meta.id );
   CHECK( data2.meta.created == data.meta.created );
   CHECK( data2.meta.modified == data.meta.modified );
   CHECK( data2.meta.autoCollected == data.meta.autoCollected );
   CHECK( data2.path == data.path );
   CHECK( data2.folders == data.folders );

   CHECK( data2 == data );
}

// Parse a single card from the text and convert it to entry data.
AdbEntryData FromText(const std::string& text)
{
   const auto cards = vCard::Parse(text);
   REQUIRE( cards.size() == 1 );

   return AdbEntryFromVCard(cards[0]);
}

} // anonymous namespace

TEST_CASE("AdbVCard::Autocollected", "[vcard][adb]")
{
   AdbEntryData data;
   data.fields[AdbField_NickName] = "John Doe";
   data.fields[AdbField_FullName] = "John Doe";
   data.fields[AdbField_EMail] = "john@example.com";
   data.meta.id = "01a25cdc-29d1-70ef-95fd-2dd52580ffdb";
   data.meta.created = 1796844446;
   data.meta.modified = 1796844446;
   data.meta.autoCollected = true;
   data.folders = {"Sunset/IMAP/INBOX", "Sunset/IMAP/Lists/wx-dev"};

   CHECK( vCard::Write(AdbEntryToVCard(data)) ==
            "BEGIN:VCARD\r\n"
            "VERSION:4.0\r\n"
            "UID:urn:uuid:01a25cdc-29d1-70ef-95fd-2dd52580ffdb\r\n"
            "FN:John Doe\r\n"
            "NICKNAME:John Doe\r\n"
            "EMAIL;PREF=1:john@example.com\r\n"
            "CREATED:20261209T192726Z\r\n"
            "REV:20261209T192726Z\r\n"
            "X-MAHOGANY-AUTOCOLLECTED:1\r\n"
            "X-MAHOGANY-FOLDER:Sunset/IMAP/INBOX\r\n"
            "X-MAHOGANY-FOLDER:Sunset/IMAP/Lists/wx-dev\r\n"
            "END:VCARD\r\n" );

   CheckSame(data, RoundTrip(data));
}

TEST_CASE("AdbVCard::AllFields", "[vcard][adb]")
{
   AdbEntryData data;

   // Use values with all the special characters in them in all fields, as
   // well as non-ASCII characters and long values requiring folding.
   const String special = String::FromUTF8("\xc3\xa9t\xc3\xa9, x;y\\z: \"q\"");
   for ( size_t n = 0; n < AdbField_Max; n++ )
   {
      // Skip the field which is not used at all and the one corresponding to
      // the end of the work address page, which is not a real field (unlike
      // the other page ends, it doesn't coincide with the next page start).
      if ( n != AdbField_OtherEMails && n != AdbField_O_AddrPageLast )
         data.fields[n] = String::Format("Field %zu %s", n, special);
   }

   data.fields[AdbField_Comments] =
      "This is a long comment spanning several lines.\n"
      "And it is so long that it doesn't fit in a single vCard line and so "
      "must be folded.\r\nEven several times.";

   data.emails = {"second@example.com", "third, with comma@example.com"};
   data.meta.id = "01a25cdc-29d1-70ef-95fd-2dd52580ffdb";
   data.meta.created = 1657013652;
   data.meta.modified = 1796844446;
   data.path = "Friends/Old; really old";
   data.folders = {"INBOX", special};

   // The comment uses CR LF which is converted to just LF, so take it into
   // account when comparing.
   AdbEntryData expected = data;
   expected.fields[AdbField_Comments].Replace("\r\n", "\n");

   CheckSame(expected, RoundTrip(data));
}

TEST_CASE("AdbVCard::Address", "[vcard][adb]")
{
   AdbEntryData data;
   data.fields[AdbField_NickName] = "Jane";
   data.fields[AdbField_FullName] = "Jane Roe";
   data.fields[AdbField_H_StreetNo] = "123";
   data.fields[AdbField_H_Street] = "Main Street";
   data.fields[AdbField_H_City] = "Any Town";
   data.fields[AdbField_H_Locality] = "CA";
   data.fields[AdbField_H_Postcode] = "91921-1234";
   data.fields[AdbField_H_Country] = "U.S.A";
   data.fields[AdbField_O_Street] = "Rue de la Paix";
   data.fields[AdbField_O_Fax] = "+33 1 23 45 67 89";

   const auto card = AdbEntryToVCard(data);

   const auto adrs = card.FindAll("ADR");
   REQUIRE( adrs.size() == 2 );
   CHECK( adrs[0]->HasParamValue("TYPE", "home") );
   CHECK( adrs[0]->value == ";;123 Main Street;Any Town;CA;91921-1234;U.S.A;"
                            ";;;123;Main Street;;;;;;" );
   CHECK( adrs[1]->HasParamValue("TYPE", "work") );
   CHECK( adrs[1]->value == ";;Rue de la Paix;;;;;;;;;Rue de la Paix;;;;;;" );

   const auto tels = card.FindAll("TEL");
   REQUIRE( tels.size() == 1 );
   CHECK( tels[0]->GetParamValues("TYPE") == std::vector<String>{"work", "fax"} );
   CHECK( tels[0]->GetText() == "+33 1 23 45 67 89" );

   CheckSame(data, RoundTrip(data));

   // Addresses without the components added by RFC 9554 should still be
   // read correctly.
   const auto data2 = FromText
   (
      "BEGIN:VCARD\r\n"
      "VERSION:4.0\r\n"
      "FN:Jane Roe\r\n"
      "ADR;TYPE=work:PO 1;Bldg 2;10 Downing St;London;;SW1A 2AA;UK\r\n"
      "END:VCARD\r\n"
   );

   CHECK( data2.fields[AdbField_O_POBox] == "PO 1" );
   CHECK( data2.fields[AdbField_O_StreetNo] == "" );
   CHECK( data2.fields[AdbField_O_Street] == "10 Downing St" );
   CHECK( data2.fields[AdbField_O_City] == "London" );
   CHECK( data2.fields[AdbField_O_Postcode] == "SW1A 2AA" );
   CHECK( data2.fields[AdbField_O_Country] == "UK" );
   CHECK( data2.fields[AdbField_H_Street] == "" );
}

TEST_CASE("AdbVCard::Birthday", "[vcard][adb]")
{
   AdbEntryData data;
   data.fields[AdbField_NickName] = "x";

   data.fields[AdbField_Birthday] = "19700101";
   CHECK( vCard::Write(AdbEntryToVCard(data)).find("\r\nBDAY:19700101\r\n")
            != std::string::npos );
   CheckSame(data, RoundTrip(data));

   data.fields[AdbField_Birthday] = "1 Jan 1970";
   CHECK( vCard::Write(AdbEntryToVCard(data)).find("\r\nBDAY;VALUE=text:1 Jan 1970\r\n")
            != std::string::npos );
   CheckSame(data, RoundTrip(data));
}

TEST_CASE("AdbVCard::Foreign", "[vcard][adb]")
{
   SECTION("vCard3")
   {
      // This is similar to what many programs still produce.
      const auto data = FromText
      (
         "BEGIN:VCARD\r\n"
         "VERSION:3.0\r\n"
         "PRODID:-//Some Program//EN\r\n"
         "N:Doe;John;Q.;Mr.;Jr.\r\n"
         "FN:John Q. Doe\r\n"
         "ORG:Example Inc.;Research\r\n"
         "EMAIL;TYPE=INTERNET:other@example.com\r\n"
         "EMAIL;TYPE=INTERNET,pref:john@example.com\r\n"
         "TEL;TYPE=CELL:+1 555 0100\r\n"
         "TEL;TYPE=WORK,VOICE:+1 555 0101\r\n"
         "item1.URL:https://example.com/\r\n"
         "PHOTO;ENCODING=b;TYPE=JPEG:/9j/4AAQSkZJRgABAQ\r\n"
         " AAAQABAAD\r\n"
         "END:VCARD\r\n"
      );

      CHECK( data.fields[AdbField_NickName] == "John Q. Doe" );
      CHECK( data.fields[AdbField_FullName] == "John Q. Doe" );
      CHECK( data.fields[AdbField_FamilyName] == "Doe" );
      CHECK( data.fields[AdbField_FirstName] == "John" );
      CHECK( data.fields[AdbField_Prefix] == "Mr." );
      CHECK( data.fields[AdbField_Organization] == "Example Inc., Research" );
      CHECK( data.fields[AdbField_EMail] == "john@example.com" );
      CHECK( data.emails == std::vector<String>{"other@example.com"} );
      CHECK( data.fields[AdbField_H_Phone] == "+1 555 0100" );
      CHECK( data.fields[AdbField_O_Phone] == "+1 555 0101" );
      CHECK( data.fields[AdbField_HomePage] == "https://example.com/" );
      CHECK( data.meta.id.empty() );
      CHECK( !data.meta.created );
      CHECK( data.path.empty() );
   }

   SECTION("Pref")
   {
      const auto data = FromText
      (
         "BEGIN:VCARD\r\n"
         "VERSION:4.0\r\n"
         "UID:6f1b4c5e-0a6f-4b7a-9d8e-1b2c3d4e5f60\r\n"
         "FN:\r\n"
         "EMAIL;PREF=50:fifty@example.com\r\n"
         "EMAIL:none@example.com\r\n"
         "EMAIL;PREF=10:ten@example.com\r\n"
         "REV:2022-07-05T09:34:12Z\r\n"
         "END:VCARD\r\n"
      );

      CHECK( data.fields[AdbField_EMail] == "ten@example.com" );
      CHECK( data.emails ==
               std::vector<String>{"fifty@example.com", "none@example.com"} );

      // Without the nick and full names, the e-mail is used as nick name.
      CHECK( data.fields[AdbField_NickName] == "ten@example.com" );
      CHECK( data.fields[AdbField_FullName] == "" );

      // UID without "urn:uuid:" prefix is used as is.
      CHECK( data.meta.id == "6f1b4c5e-0a6f-4b7a-9d8e-1b2c3d4e5f60" );
      CHECK( data.meta.modified == 1657013652 );
   }
}
