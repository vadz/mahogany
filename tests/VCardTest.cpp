///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/VCardTest.cpp
// Purpose:     Tests for vCard reading and writing
// Author:      Vadim Zeitlin
// Created:     2026-12-10
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#include "MTests.h"

#include "adb/VCard.h"

#include <wx/arrstr.h>

using namespace vCard;

namespace
{

// Split the text into physical lines, checking that they all end with CRLF.
std::vector<std::string> SplitLines(const std::string& text)
{
   std::vector<std::string> lines;
   size_t pos = 0;
   while ( pos < text.size() )
   {
      const size_t posEOL = text.find("\r\n", pos);
      REQUIRE( posEOL != std::string::npos );

      lines.push_back(text.substr(pos, posEOL - pos));
      pos = posEOL + 2;
   }

   return lines;
}

// Return the card from the text which must contain exactly one of them.
Card ParseSingle(const std::string& text)
{
   wxArrayString errors;
   const auto cards = Parse(text, &errors);
   CHECK( errors.empty() );
   REQUIRE( cards.size() == 1 );

   return cards[0];
}

} // anonymous namespace

TEST_CASE("vCard::Text", "[vcard]")
{
   Property prop("NOTE");

   SECTION("Plain")
   {
      prop.SetText("Hello world");
      CHECK( prop.value == "Hello world" );
      CHECK( prop.GetText() == "Hello world" );
   }

   SECTION("Special")
   {
      const String text = "a,b;c\\d\ne:f";
      prop.SetText(text);
      CHECK( prop.value == "a\\,b;c\\\\d\\ne:f" );
      CHECK( prop.GetText() == text );
   }

   SECTION("CRLF")
   {
      prop.SetText("one\r\ntwo\rthree");
      CHECK( prop.value == "one\\ntwo\\nthree" );
      CHECK( prop.GetText() == "one\ntwo\nthree" );
   }

   SECTION("Unescape")
   {
      // Uppercase "\N" and escaped semicolons should be accepted too, as well
      // as a trailing backslash, even if it's invalid.
      prop.value = "x\\Ny\\;z\\";
      CHECK( prop.GetText() == "x\ny;z\\" );
   }
}

TEST_CASE("vCard::Components", "[vcard]")
{
   Property prop("N");

   prop.SetComponents({"Doe", "John", "", "Dr.", ""});
   CHECK( prop.value == "Doe;John;;Dr.;" );

   auto components = prop.GetComponents();
   REQUIRE( components.size() == 5 );
   CHECK( components[0] == "Doe" );
   CHECK( components[1] == "John" );
   CHECK( components[3] == "Dr." );

   prop.SetComponents({"a;b", "c,d", "e\\f"});
   CHECK( prop.value == "a\\;b;c\\,d;e\\\\f" );

   components = prop.GetComponents();
   REQUIRE( components.size() == 3 );
   CHECK( components[0] == "a;b" );
   CHECK( components[1] == "c,d" );
   CHECK( components[2] == "e\\f" );

   prop.value = "";
   CHECK( prop.GetComponents() == std::vector<String>{""} );
}

TEST_CASE("vCard::Params", "[vcard]")
{
   Property prop("TEL", "123");
   prop.AddParam("type", "home");
   prop.AddParam("TYPE", "voice");
   prop.AddParam("PREF", "1");

   REQUIRE( prop.params.size() == 2 );
   CHECK( prop.params[0].name == "TYPE" );
   CHECK( prop.GetParamValues("type") == std::vector<String>{"home", "voice"} );
   CHECK( prop.HasParamValue("Type", "HOME") );
   CHECK( !prop.HasParamValue("TYPE", "work") );

   Card card;
   card.Add(prop);

   const auto text = Write(card);
   CHECK( text.find("\r\nTEL;TYPE=home,voice;PREF=1:123\r\n") != std::string::npos );

   // Values containing special characters must be quoted and encoded.
   prop.params.clear();
   prop.AddParam("X-TEST", "a,b:c;d");
   prop.AddParam("X-TEST", "quote\" caret^ newline\n");
   card.properties = {prop};

   const auto text2 = Write(card);
   CHECK( text2.find("TEL;X-TEST=\"a,b:c;d\",quote^' caret^^ newline^n:123")
            != std::string::npos );

   const auto card2 = ParseSingle(text2);
   REQUIRE( card2.properties.size() == 1 );
   CHECK( card2.properties[0].GetParamValues("X-TEST") ==
            std::vector<String>{"a,b:c;d", "quote\" caret^ newline\n"} );
   CHECK( card2.properties[0].value == "123" );
}

TEST_CASE("vCard::Write", "[vcard]")
{
   Card card;
   card.Add(Property("FN", "John Doe"));

   CHECK( Write(card) ==
            "BEGIN:VCARD\r\n"
            "VERSION:4.0\r\n"
            "FN:John Doe\r\n"
            "END:VCARD\r\n" );

   SECTION("Group")
   {
      Property prop("EMAIL", "john@example.com");
      prop.group = "item1";
      card.properties = {prop};

      CHECK( Write(card).find("\r\nitem1.EMAIL:john@example.com\r\n")
               != std::string::npos );
   }
}

TEST_CASE("vCard::Folding", "[vcard]")
{
   // Use characters of different lengths in UTF-8: 1, 2, 3 and 4 bytes.
   const String
      chars = String::FromUTF8("a\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80");
   REQUIRE( chars.utf8_string().length() == 10 );

   // Try different offsets of the multibyte characters relative to the
   // folding position.
   for ( int prefix = 0; prefix < 4; prefix++ )
   {
      INFO("prefix length " << prefix);

      String text(' ', prefix);
      for ( int n = 0; n < 30; n++ )
         text += chars;

      Card card;
      card.Add(Property("NOTE", text));

      const auto output = Write(card);
      const auto lines = SplitLines(output);
      REQUIRE( lines.size() > 4 );

      for ( size_t n = 0; n < lines.size(); n++ )
      {
         const auto& line = lines[n];
         CHECK( line.length() <= 75 );

         // Each line must be valid UTF-8 on its own.
         CHECK( !String::FromUTF8(line.data(), line.size()).empty() );

         // Folding must be done using the lines as long as possible, i.e.
         // fold only if the next character wouldn't fit.
         if ( n + 1 < lines.size() && lines[n + 1][0] == ' ' )
            CHECK( line.length() > 75 - 4 );
      }

      const auto card2 = ParseSingle(output);
      REQUIRE( card2.properties.size() == 1 );
      CHECK( card2.properties[0].GetText() == text );
   }
}

TEST_CASE("vCard::Parse", "[vcard]")
{
   SECTION("Lenient")
   {
      // Use LF line endings, lower case names, a tab for folding and an
      // empty line.
      const auto card = ParseSingle
      (
         "begin:vcard\n"
         "version:4.0\n"
         "\n"
         "fn:John\n"
         "\t Doe\n"
         "item2.email;type=\"work,internet\":john@example.com\n"
         "end:vcard\n"
      );

      CHECK( card.version == "4.0" );
      REQUIRE( card.properties.size() == 2 );

      const auto& fn = card.properties[0];
      CHECK( fn.name == "FN" );
      CHECK( fn.GetText() == "John Doe" );

      const auto& email = card.properties[1];
      CHECK( email.group == "item2" );
      CHECK( email.name == "EMAIL" );
      CHECK( email.GetParamValues("TYPE") ==
               std::vector<String>{"work,internet"} );
      CHECK( email.HasParamValue("TYPE", "internet") );
      CHECK( email.GetText() == "john@example.com" );
   }

   SECTION("vCard21")
   {
      // Parameters without names were used in vCard 2.1.
      const auto card = ParseSingle
      (
         "BEGIN:VCARD\r\n"
         "VERSION:2.1\r\n"
         "TEL;HOME;FAX:+1 234\r\n"
         "END:VCARD\r\n"
      );

      CHECK( card.version == "2.1" );
      REQUIRE( card.properties.size() == 1 );

      const auto& tel = card.properties[0];
      CHECK( tel.HasParamValue("TYPE", "home") );
      CHECK( tel.HasParamValue("TYPE", "fax") );
      CHECK( tel.GetText() == "+1 234" );
   }

   SECTION("QuotedColon")
   {
      const auto card = ParseSingle
      (
         "BEGIN:VCARD\r\n"
         "ADR;LABEL=\"123 Main St.: Apt 1\";TYPE=work:;;123 Main St.;Any Town;;;\r\n"
         "END:VCARD\r\n"
      );

      REQUIRE( card.properties.size() == 1 );

      const auto& adr = card.properties[0];
      CHECK( adr.GetParamValues("LABEL") ==
               std::vector<String>{"123 Main St.: Apt 1"} );
      CHECK( adr.value == ";;123 Main St.;Any Town;;;" );
   }

   SECTION("Multiple")
   {
      const auto cards = Parse
      (
         "BEGIN:VCARD\r\nFN:One\r\nEND:VCARD\r\n"
         "BEGIN:VCARD\r\nFN:Two\r\nEND:VCARD\r\n"
      );

      REQUIRE( cards.size() == 2 );
      CHECK( cards[0].Find("fn")->GetText() == "One" );
      CHECK( cards[1].Find("FN")->GetText() == "Two" );
      CHECK( cards[1].Find("EMAIL") == nullptr );
   }

   SECTION("Latin1")
   {
      // Invalid UTF-8 is interpreted as Latin-1.
      const auto card = ParseSingle
      (
         "BEGIN:VCARD\r\nFN:Z\xe9lie\r\nEND:VCARD\r\n"
      );

      REQUIRE( card.properties.size() == 1 );
      CHECK( card.properties[0].GetText() == String::FromUTF8("Z\xc3\xa9lie") );
   }

   SECTION("QuotedPrintable")
   {
      // This is how Outlook writes non-ASCII values.
      const auto card = ParseSingle
      (
         "BEGIN:VCARD\r\n"
         "VERSION:2.1\r\n"
         "N;CHARSET=Windows-1252;ENCODING=QUOTED-PRINTABLE:M=FCller;J=FCrgen\r\n"
         "NOTE;ENCODING=QUOTED-PRINTABLE:First line=0D=0ASecond line, which is=\r\n"
         " long=3D=\r\n"
         "split\r\n"
         "ADR;WORK;QUOTED-PRINTABLE;CHARSET=UTF-8:;;Stra=C3=9Fe 1;Berlin\r\n"
         "FN;ENCODING=QUOTED-PRINTABLE:Invalid=ZZ=3\r\n"
         "END:VCARD\r\n"
      );

      REQUIRE( card.properties.size() == 4 );

      const auto& n = card.properties[0];
      CHECK( n.params.empty() );
      CHECK( n.GetComponents() ==
               std::vector<String>{String::FromUTF8("M\xc3\xbcller"),
                                   String::FromUTF8("J\xc3\xbcrgen")} );

      // The space at the beginning of the line after the soft line break is
      // part of the value.
      const auto& note = card.properties[1];
      CHECK( note.params.empty() );
      CHECK( note.GetText() ==
               "First line\nSecond line, which is long=split" );

      const auto& adr = card.properties[2];
      REQUIRE( adr.params.size() == 1 );
      CHECK( adr.params[0].name == "TYPE" );
      CHECK( adr.params[0].values == std::vector<String>{"WORK"} );
      CHECK( adr.GetComponents() ==
               std::vector<String>{"", "", String::FromUTF8("Stra\xc3\x9f" "e 1"),
                                   "Berlin"} );

      // Invalid and incomplete escapes are taken literally.
      CHECK( card.properties[3].GetText() == "Invalid=ZZ=3" );
   }

   SECTION("Errors")
   {
      wxArrayString errors;
      const auto cards = Parse
      (
         "FN:Outside\r\n"
         "BEGIN:VCARD\r\n"
         "No colon here\r\n"
         "X-BAD;PARAM=\"unterminated:value\r\n"
         "FN:Inside\r\n",
         &errors
      );

      REQUIRE( errors.size() == 4 );
      CHECK( errors[0] == "line 1: property outside of vCard" );
      CHECK( errors[1] == "line 3: no colon" );
      CHECK( errors[2] == "line 4: unterminated quoted parameter value" );
      CHECK( errors[3] == "line 5: missing END:VCARD" );

      // The card without END should still be returned.
      REQUIRE( cards.size() == 1 );
      REQUIRE( cards[0].properties.size() == 1 );
      CHECK( cards[0].properties[0].GetText() == "Inside" );
   }
}

TEST_CASE("vCard::Timestamp", "[vcard]")
{
   CHECK( FormatTimestamp(1657013652) == "20220705T093412Z" );
   CHECK( FormatTimestamp(951868799) == "20000229T235959Z" );

   CHECK( ParseTimestamp("20220705T093412Z") == 1657013652 );
   CHECK( ParseTimestamp("2022-07-05T09:34:12Z") == 1657013652 );
   CHECK( ParseTimestamp("20220705T093412.123Z") == 1657013652 );
   CHECK( ParseTimestamp("20220705T093412") == 1657013652 );
   CHECK( ParseTimestamp("20211022T140000-05") == 1634929200 );
   CHECK( ParseTimestamp("20211022T203000+0130") == 1634929200 );
   CHECK( ParseTimestamp("2021-10-22T21:00:00+02:00") == 1634929200 );
   CHECK( ParseTimestamp("19960415") == 829526400 );
   CHECK( ParseTimestamp("20000229T235959Z") == 951868799 );

   CHECK( !ParseTimestamp("") );
   CHECK( !ParseTimestamp("2022") );
   CHECK( !ParseTimestamp("20221305T093412Z") );
   CHECK( !ParseTimestamp("20220005T093412Z") );
   CHECK( !ParseTimestamp("20220700T093412Z") );
   CHECK( !ParseTimestamp("20220230T093412Z") );
   CHECK( !ParseTimestamp("20230229") );
   CHECK( !ParseTimestamp("20220431") );
   CHECK( !ParseTimestamp("20220705T253412Z") );
   CHECK( !ParseTimestamp("20220705X093412Z") );
   CHECK( !ParseTimestamp("20220705T093412Q") );
   CHECK( !ParseTimestamp("20220705T093412Zjunk") );

   // Times before the epoch are valid too.
   CHECK( ParseTimestamp("19691231T235959Z") == -1 );

   const time_t now = time(nullptr);
   CHECK( ParseTimestamp(FormatTimestamp(now)) == now );
}
