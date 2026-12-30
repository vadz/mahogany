///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/AdbMessageTest.cpp
// Purpose:     Tests for the messages storing ADB entries on the server
// Author:      Vadim Zeitlin
// Created:     2026-12-17
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#include "MTests.h"

#include "adb/AdbMessage.h"
#include "mail/MimeDecode.h"

#include <wx/base64.h>
#include <wx/log.h>

namespace
{

const char* const ENTRY_ID = "01a25cdc-29d1-70ef-95fd-2dd52580ffdb";

// 2026-12-09 19:27:26 UTC.
constexpr time_t ENTRY_REV = 1796844446;

AdbEntryData MakeEntry()
{
   AdbEntryData data;
   data.fields[AdbField_NickName] = "jlp";
   data.fields[AdbField_FullName] = "Jean-Luc Picard";
   data.fields[AdbField_EMail] = "picard@enterprise.example";
   data.meta.id = ENTRY_ID;
   data.meta.created = 1657013652;
   data.meta.modified = ENTRY_REV;

   return data;
}

// Return the lines of the message, without the line terminators, checking
// that all of them use CRLF.
std::vector<std::string> GetLines(const std::string& message)
{
   std::vector<std::string> lines;

   size_t start = 0;
   while ( start < message.size() )
   {
      const size_t end = message.find("\r\n", start);
      REQUIRE( end != std::string::npos );

      const std::string line = message.substr(start, end - start);
      CHECK( line.find('\n') == std::string::npos );
      CHECK( line.find('\r') == std::string::npos );

      lines.push_back(line);
      start = end + 2;
   }

   return lines;
}

// Return the value of the given header, including its continuation lines.
std::string GetHeader(const std::string& message, const std::string& name)
{
   std::string value;
   bool inHeader = false;
   for ( const auto& line : GetLines(message) )
   {
      if ( line.empty() )
         break;

      if ( line[0] == ' ' )
      {
         if ( inHeader )
            value += line;
         continue;
      }

      inHeader = line.compare(0, name.size() + 2, name + ": ") == 0;
      if ( inHeader )
         value = line.substr(name.size() + 2);
   }

   return value;
}

// Return the body of the message.
std::string GetBody(const std::string& message)
{
   const size_t pos = message.find("\r\n\r\n");
   REQUIRE( pos != std::string::npos );

   return message.substr(pos + 4);
}

// Log target collecting the warnings.
class WarningsCollector : public wxLog
{
public:
   WarningsCollector() : m_old(wxLog::SetActiveTarget(this)) { }
   ~WarningsCollector() override { wxLog::SetActiveTarget(m_old); }

   const wxArrayString& Get() const { return m_warnings; }

protected:
   void DoLogTextAtLevel(wxLogLevel level, const wxString& msg) override
   {
      if ( level == wxLOG_Warning )
         m_warnings.push_back(msg);
   }

private:
   wxLog* const m_old;
   wxArrayString m_warnings;
};

} // anonymous namespace

TEST_CASE("AdbMessageId", "[adb][message]")
{
   AdbMessageId msgid;
   msgid.id = ENTRY_ID;
   msgid.rev = ENTRY_REV;

   const String s = AdbFormatMessageId(msgid);
   CHECK( s == "<01a25cdc-29d1-70ef-95fd-2dd52580ffdb.20261209T192726Z"
               "@mahogany>" );
   CHECK( AdbParseMessageId(s) == msgid );

   // Surrounding whitespace is ignored.
   CHECK( AdbParseMessageId(" " + s + "\t") == msgid );

   SECTION("UnknownRev")
   {
      msgid.rev.reset();
      const String s2 = AdbFormatMessageId(msgid);
      CHECK( s2.Contains(".19700101T000000Z@") );
      CHECK( AdbParseMessageId(s2) == msgid );
   }

   SECTION("Escaping")
   {
      // Ids from vCards created by other programs may contain any
      // characters.
      for ( const String id : { String("a.b"),
                                String("Some_Id-42"),
                                String("id@example.com"),
                                String("a b<c>\"d\"=e"),
                                String::FromUTF8("\xc3\xa9t\xc3\xa9") } )
      {
         INFO("id \"" << id.utf8_string() << "\"");

         msgid.id = id;
         const String s2 = AdbFormatMessageId(msgid);

         // Only the characters allowed in the Message-ID must be used.
         const String local = s2.AfterFirst('<').BeforeLast('@');
         for ( const wxUniChar ch : local )
            CHECK( ((wxIsalnum(ch) && ch.IsAscii()) || wxStrchr("-_=.", ch)) );
         CHECK( local.Freq('.') == 1 );

         CHECK( AdbParseMessageId(s2) == msgid );
      }

      msgid.id = "a.b@c";
      CHECK( AdbFormatMessageId(msgid) ==
               "<a=2Eb=40c.20261209T192726Z@mahogany>" );
   }

   SECTION("Invalid")
   {
      CHECK( !AdbParseMessageId("") );
      CHECK( !AdbParseMessageId("<12345.67890@example.com>") );
      CHECK( !AdbParseMessageId("<01a25cdc@mahogany>") );
      CHECK( !AdbParseMessageId("<01a25cdc.notatime@mahogany>") );
      CHECK( !AdbParseMessageId("<.20261209T192726Z@mahogany>") );
      CHECK( !AdbParseMessageId("01a25cdc.20261209T192726Z@mahogany") );
      CHECK( !AdbParseMessageId("<a b.20261209T192726Z@mahogany>") );
      CHECK( !AdbParseMessageId("<a=ZZ.20261209T192726Z@mahogany>") );
      CHECK( !AdbParseMessageId("<a=4.20261209T192726Z@mahogany>") );
      CHECK( !AdbParseMessageId("<a=2e.20261209T192726Z@mahogany>") );
   }
}

TEST_CASE("AdbGetEntryRevision", "[adb][message]")
{
   AdbEntryMetadata meta;
   CHECK( !AdbGetEntryRevision(meta) );

   meta.created = 1657013652;
   CHECK( AdbGetEntryRevision(meta) == 1657013652 );

   meta.modified = ENTRY_REV;
   CHECK( AdbGetEntryRevision(meta) == ENTRY_REV );
}

TEST_CASE("AdbEntryToMessage", "[adb][message]")
{
   AdbEntryData data = MakeEntry();

   const std::string message = AdbEntryToMessage(data);

   const auto lines = GetLines(message);
   REQUIRE( lines.size() > 8 );
   CHECK( lines[0] == "From: Mahogany <mahogany@localhost>" );
   CHECK( lines[1] == "Subject: Jean-Luc Picard" );
   CHECK( lines[2] == "Date: Wed, 09 Dec 2026 19:27:26 +0000" );
   CHECK( lines[3] == "Message-ID: <01a25cdc-29d1-70ef-95fd-2dd52580ffdb."
                      "20261209T192726Z@mahogany>" );
   CHECK( lines[4] == "MIME-Version: 1.0" );
   CHECK( lines[5] == "Content-Type: text/vcard; charset=utf-8" );
   CHECK( lines[6] == "Content-Transfer-Encoding: quoted-printable" );
   CHECK( lines[7] == "" );
   CHECK( lines[8] == "BEGIN:VCARD" );
   CHECK( lines.back() == "END:VCARD" );

   WarningsCollector warnings;

   auto data2 = AdbEntryFromMessage(message);
   REQUIRE( data2 );
   CHECK( *data2 == data );

   SECTION("NickNameSubject")
   {
      data.fields[AdbField_FullName].clear();
      CHECK( GetHeader(AdbEntryToMessage(data), "Subject") == "jlp" );
   }

   SECTION("ForeignId")
   {
      data.meta.id = "id@example.com";

      data2 = AdbEntryFromMessage(AdbEntryToMessage(data));
      REQUIRE( data2 );
      CHECK( *data2 == data );
   }

   SECTION("UnknownModified")
   {
      // The creation time is used if the modification time is unknown.
      data.meta.modified.reset();

      const std::string message2 = AdbEntryToMessage(data);
      CHECK( GetHeader(message2, "Message-ID").find(".20220705T093412Z@")
               != std::string::npos );
      CHECK( GetHeader(message2, "Date") == "Tue, 05 Jul 2022 09:34:12 +0000" );

      data2 = AdbEntryFromMessage(message2);
      REQUIRE( data2 );
      CHECK( *data2 == data );

      // And if it is unknown too, the epoch is used.
      data.meta.created.reset();

      data2 = AdbEntryFromMessage(AdbEntryToMessage(data));
      REQUIRE( data2 );
      CHECK( *data2 == data );
   }

   CHECK( warnings.Get().empty() );
}

TEST_CASE("AdbEntryToMessage::Encoding", "[adb][message]")
{
   AdbEntryData data = MakeEntry();
   data.fields[AdbField_FullName] =
      String::FromUTF8("Z\xc3\xa9lie \xc3\x98rsted");
   data.fields[AdbField_Comments] = String::FromUTF8(
      "Line with = sign and trailing space \n"
      "Very long line with non-ASCII characters: \xc3\xa9\xc3\xa8\xc3\xaa "
      "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82 \xe2\x82\xac and "
      "much more text to make it longer than 76 characters for sure, "
      "even after vCard folding.\n"
      "=?utf-8?Q?not_an_encoded_word?=");
   data.fields[AdbField_H_City] = "Paris";
   data.emails = { "jlp@example.org", "picard@example.net" };
   data.folders = { "INBOX", String::FromUTF8("Lists/\xc3\xa9t\xc3\xa9") };
   data.path = "Starfleet/Captains";
   data.meta.autoCollected = true;

   const std::string message = AdbEntryToMessage(data);

   // The message must use only 7-bit characters.
   for ( const char ch : message )
   {
      INFO("char " << static_cast<int>(static_cast<unsigned char>(ch)));
      CHECK( static_cast<unsigned char>(ch) < 128 );
   }

   // And the body lines must be short, as required by RFC 2045.
   for ( const auto& line : GetLines(GetBody(message)) )
   {
      INFO("line \"" << line << "\"");
      CHECK( line.size() <= 76 );
   }

   CHECK( MIME::DecodeHeader(GetHeader(message, "Subject")) ==
            data.fields[AdbField_FullName] );

   const auto data2 = AdbEntryFromMessage(message);
   REQUIRE( data2 );
   CHECK( *data2 == data );

   SECTION("LongSubject")
   {
      String name;
      for ( int n = 0; n < 10; n++ )
         name += String::FromUTF8("\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5"
                                  "\xd1\x82 ");
      data.fields[AdbField_FullName] = name;

      const std::string message2 = AdbEntryToMessage(data);
      CHECK( MIME::DecodeHeader(GetHeader(message2, "Subject")) == name );

      const auto data3 = AdbEntryFromMessage(message2);
      REQUIRE( data3 );
      CHECK( *data3 == data );
   }

   SECTION("ControlChars")
   {
      // Line breaks can't appear in the headers.
      data.fields[AdbField_FullName] = "Evil\r\nBcc: victim@example.com";

      const std::string message2 = AdbEntryToMessage(data);
      CHECK( GetHeader(message2, "Subject") ==
               "Evil  Bcc: victim@example.com" );
      CHECK( GetHeader(message2, "Bcc").empty() );
   }
}

TEST_CASE("AdbEntryFromMessage", "[adb][message]")
{
   const AdbEntryData data = MakeEntry();
   const std::string message = AdbEntryToMessage(data);

   SECTION("LF")
   {
      std::string lf = message;
      size_t pos = 0;
      while ( (pos = lf.find("\r\n", pos)) != std::string::npos )
         lf.erase(pos, 1);

      const auto data2 = AdbEntryFromMessage(lf);
      REQUIRE( data2 );
      CHECK( *data2 == data );
   }

   const auto replaceBody = [&](const std::string& encoding,
                                const std::string& body)
   {
      std::string m = message;
      m.replace(m.find("quoted-printable"), strlen("quoted-printable"),
                encoding);
      m.replace(m.find("\r\n\r\n") + 4, std::string::npos, body);
      return m;
   };

   const std::string card =
      "BEGIN:VCARD\r\n"
      "VERSION:4.0\r\n"
      "UID:urn:uuid:01a25cdc-29d1-70ef-95fd-2dd52580ffdb\r\n"
      "REV:20261209T192726Z\r\n"
      "FN:John Doe\r\n"
      "NICKNAME:john\r\n"
      "EMAIL:john@example.com\r\n"
      "END:VCARD\r\n";

   SECTION("Base64")
   {
      const std::string
         encoded = wxBase64Encode(card.data(), card.size()).ToStdString();

      std::string body;
      for ( size_t n = 0; n < encoded.size(); n += 60 )
         body += encoded.substr(n, 60) + "\r\n";

      const auto data2 = AdbEntryFromMessage(replaceBody("BASE64", body));
      REQUIRE( data2 );
      CHECK( data2->fields[AdbField_NickName] == "john" );
      CHECK( data2->fields[AdbField_EMail] == "john@example.com" );
   }

   SECTION("MessageIdWins")
   {
      // The id and revision from the Message-ID are used even if the card
      // contains different ones, but this results in warnings.
      std::string other = card;
      other.replace(other.find("01a25cdc"), 8, "deadbeef");
      other.replace(other.find("20261209T192726Z"), 16, "20200101T000000Z");

      WarningsCollector warnings;

      const auto data2 = AdbEntryFromMessage(replaceBody("8bit", other));
      REQUIRE( data2 );
      CHECK( data2->meta.id == ENTRY_ID );
      CHECK( data2->meta.modified == ENTRY_REV );
      CHECK( data2->fields[AdbField_NickName] == "john" );

      CHECK( warnings.Get().size() == 2 );
   }

   SECTION("FoldedHeader")
   {
      std::string m = message;
      m.replace(m.find("Message-ID: <"), strlen("Message-ID: <"),
                "Message-ID:\r\n <");

      const auto data2 = AdbEntryFromMessage(m);
      REQUIRE( data2 );
      CHECK( *data2 == data );
   }

   SECTION("Invalid")
   {
      wxLogNull noLog;

      std::string m = message;
      m.replace(m.find("@mahogany>"), strlen("@mahogany>"), "@example.com>");
      CHECK( !AdbEntryFromMessage(m) );

      CHECK( !AdbEntryFromMessage(replaceBody("7bit", "Not a vCard\r\n")) );
      CHECK( !AdbEntryFromMessage("") );
      CHECK( !AdbEntryFromMessage("Subject: no body") );
   }
}
