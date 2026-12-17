///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbMessage.cpp
// Purpose:     Messages used for storing ADB entries on the server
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

#ifndef USE_PCH
#  include "Mcommon.h"
#endif // USE_PCH

#include "Mcclient.h"

#include "adb/AdbMessage.h"
#include "adb/AdbVCard.h"
#include "mail/MimeDecode.h"

#include <wx/datetime.h>

#include <memory>

// ----------------------------------------------------------------------------
// constants
// ----------------------------------------------------------------------------

namespace
{

// Domain used in the Message-ID of all messages containing entries.
const char* const MESSAGE_ID_DOMAIN = "@mahogany>";

// Sender of all messages, it is only used to make the messages look normal
// in the mail clients.
const char* const MESSAGE_FROM = "Mahogany <mahogany@localhost>";

// Character used for escaping the characters which can't appear in the
// Message-ID in the entry ids, it is allowed in it by RFC 5322.
const char MESSAGE_ID_ESCAPE = '=';

} // anonymous namespace

// ============================================================================
// implementation
// ============================================================================

// ----------------------------------------------------------------------------
// helpers
// ----------------------------------------------------------------------------

namespace
{

// Owner of the memory allocated by c-client.
struct CClientDeleter
{
   void operator()(void* p) const { fs_give(&p); }
};

using CClientPtr = std::unique_ptr<unsigned char, CClientDeleter>;

// Return the value of the hexadecimal digit or -1 if it is not one.
int HexValue(char ch)
{
   if ( ch >= '0' && ch <= '9' )
      return ch - '0';
   if ( ch >= 'A' && ch <= 'F' )
      return ch - 'A' + 10;

   return -1;
}

// Return true if the character can appear unescaped in the entry id part of
// the Message-ID.
bool IsMessageIdChar(unsigned char ch)
{
   return (ch >= 'a' && ch <= 'z') ||
          (ch >= 'A' && ch <= 'Z') ||
          (ch >= '0' && ch <= '9') ||
          ch == '-' || ch == '_';
}

// Escape the entry id for using it in the Message-ID.
std::string EscapeMessageEntryId(const String& id)
{
   static const char* const hexDigits = "0123456789ABCDEF";

   std::string out;
   for ( const unsigned char ch : std::string(id.utf8_string()) )
   {
      if ( IsMessageIdChar(ch) )
      {
         out += static_cast<char>(ch);
      }
      else
      {
         out += MESSAGE_ID_ESCAPE;
         out += hexDigits[ch >> 4];
         out += hexDigits[ch & 0xf];
      }
   }

   return out;
}

// Unescape the entry id escaped by EscapeMessageEntryId(), return nothing if
// it is invalid.
std::optional<String> UnescapeMessageEntryId(const std::string& s)
{
   std::string utf8;
   for ( size_t n = 0; n < s.size(); n++ )
   {
      const unsigned char ch = s[n];
      if ( IsMessageIdChar(ch) )
      {
         utf8 += static_cast<char>(ch);
         continue;
      }

      if ( ch != MESSAGE_ID_ESCAPE || n + 2 >= s.size() )
         return std::nullopt;

      const int hi = HexValue(s[n + 1]),
                lo = HexValue(s[n + 2]);
      if ( hi == -1 || lo == -1 )
         return std::nullopt;

      utf8 += static_cast<char>(hi * 16 + lo);
      n += 2;
   }

   const String id = String::FromUTF8(utf8);
   if ( id.empty() )
      return std::nullopt;

   return id;
}

// Return the text with control characters, which can't appear in the
// headers, replaced with spaces.
String ReplaceControlChars(const String& text)
{
   String out;
   out.reserve(text.length());
   for ( const wxUniChar ch : text )
      out += ch < 0x20 || ch == 0x7f ? wxUniChar(' ') : ch;

   return out;
}

// Format the time as required by RFC 5322 for the Date header.
std::string FormatDate(time_t t)
{
   static const char* const weekDays[] =
      { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
   static const char* const months[] =
      { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

   const wxDateTime dt(t);
   const wxDateTime::Tm tm = dt.GetTm(wxDateTime::UTC);

   return wxString::Format("%s, %02d %s %d %02d:%02d:%02d +0000",
                           weekDays[dt.GetWeekDay(wxDateTime::UTC)],
                           tm.mday,
                           months[tm.mon],
                           tm.year,
                           tm.hour,
                           tm.min,
                           tm.sec).ToStdString();
}

// Format the revision for the messages.
String FormatRevision(const std::optional<time_t>& rev)
{
   return rev ? vCard::FormatTimestamp(*rev) : String("unknown");
}

// Message headers and body.
struct ParsedMessage
{
   // Header names are lower case and the values are unfolded.
   std::vector<std::pair<std::string, std::string>> headers;

   std::string body;

   // Return the value of the first header with the given lower case name or
   // an empty string if there is no such header.
   std::string GetHeader(const char* name) const
   {
      for ( const auto& h : headers )
      {
         if ( h.first == name )
            return h.second;
      }

      return std::string();
   }
};

// Remove the leading and trailing whitespace from the string.
std::string Trim(const std::string& s)
{
   const size_t start = s.find_first_not_of(" \t\r\n");
   if ( start == std::string::npos )
      return std::string();

   const size_t end = s.find_last_not_of(" \t\r\n");
   return s.substr(start, end - start + 1);
}

// Split the message into headers and body.
ParsedMessage ParseMessage(const std::string& message)
{
   ParsedMessage parsed;

   size_t start = 0;
   while ( start < message.size() )
   {
      size_t end = message.find('\n', start);
      const size_t next = end == std::string::npos ? message.size() : end + 1;
      if ( end == std::string::npos )
         end = message.size();

      std::string line = message.substr(start, end - start);
      if ( !line.empty() && line.back() == '\r' )
         line.pop_back();

      start = next;

      if ( line.empty() )
      {
         parsed.body = message.substr(start);
         break;
      }

      if ( line[0] == ' ' || line[0] == '\t' )
      {
         // Continuation of the previous header.
         if ( !parsed.headers.empty() )
            parsed.headers.back().second += line;
         continue;
      }

      const size_t colon = line.find(':');
      if ( colon == std::string::npos )
         continue;

      std::string name = line.substr(0, colon);
      for ( auto& ch : name )
      {
         if ( ch >= 'A' && ch <= 'Z' )
            ch += 'a' - 'A';
      }

      parsed.headers.emplace_back(Trim(name), line.substr(colon + 1));
   }

   for ( auto& h : parsed.headers )
      h.second = Trim(h.second);

   return parsed;
}

} // anonymous namespace

// ----------------------------------------------------------------------------
// Message-ID
// ----------------------------------------------------------------------------

std::optional<time_t> AdbGetEntryRevision(const AdbEntryMetadata& meta)
{
   return meta.modified ? meta.modified : meta.created;
}

String AdbFormatMessageId(const AdbMessageId& msgid)
{
   wxCHECK_MSG( !msgid.id.empty(), String(), "entry id must be non-empty" );

   return "<" + EscapeMessageEntryId(msgid.id) + "." +
          vCard::FormatTimestamp(msgid.rev.value_or(0)) + MESSAGE_ID_DOMAIN;
}

std::optional<AdbMessageId> AdbParseMessageId(const String& messageId)
{
   String s = messageId;
   s.Trim(true).Trim(false);

   if ( !s.StartsWith("<") || !s.EndsWith(MESSAGE_ID_DOMAIN) )
      return std::nullopt;

   s = s.substr(1, s.length() - 1 - strlen(MESSAGE_ID_DOMAIN));

   const size_t dot = s.rfind('.');
   if ( dot == String::npos )
      return std::nullopt;

   const auto id = UnescapeMessageEntryId(s.substr(0, dot).utf8_string());
   if ( !id )
      return std::nullopt;

   const auto rev = vCard::ParseTimestamp(s.substr(dot + 1));
   if ( !rev )
      return std::nullopt;

   AdbMessageId msgid;
   msgid.id = *id;
   if ( *rev != 0 )
      msgid.rev = rev;

   return msgid;
}

// ----------------------------------------------------------------------------
// messages
// ----------------------------------------------------------------------------

std::string AdbEntryToMessage(const AdbEntryData& data)
{
   wxCHECK_MSG( !data.meta.id.empty(), std::string(),
                "entry id must be non-empty" );

   AdbMessageId msgid;
   msgid.id = data.meta.id;
   msgid.rev = AdbGetEntryRevision(data.meta);

   String subject = data.fields[AdbField_FullName];
   if ( subject.empty() )
      subject = data.fields[AdbField_NickName];

   const time_t date = msgid.rev.value_or(time(nullptr));

   // The vCard text uses CRLF, as required by rfc822_8bit().
   std::string card = vCard::Write(AdbEntryToVCard(data));
   unsigned long lenQP;
   const CClientPtr
      qp(rfc822_8bit(reinterpret_cast<unsigned char*>(card.data()),
                     card.size(),
                     &lenQP));

   std::string message;
   message += "From: ";
   message += MESSAGE_FROM;
   message += "\r\nSubject: ";
   message += MIME::EncodeHeader(ReplaceControlChars(subject),
                                 wxFONTENCODING_UTF8);
   message += "\r\nDate: ";
   message += FormatDate(date);
   message += "\r\nMessage-ID: ";
   message += AdbFormatMessageId(msgid).ToStdString();
   message += "\r\n"
              "MIME-Version: 1.0\r\n"
              "Content-Type: text/vcard; charset=utf-8\r\n"
              "Content-Transfer-Encoding: quoted-printable\r\n"
              "\r\n";
   message.append(reinterpret_cast<const char*>(qp.get()), lenQP);

   return message;
}

std::optional<AdbEntryData> AdbEntryFromMessage(const std::string& message)
{
   const ParsedMessage parsed = ParseMessage(message);

   const String messageId = parsed.GetHeader("message-id");
   const auto msgid = AdbParseMessageId(messageId);
   if ( !msgid )
   {
      wxLogError(_("Message with Message-ID \"%s\" doesn't contain an "
                   "address book entry."), messageId);
      return std::nullopt;
   }

   std::string encoding = parsed.GetHeader("content-transfer-encoding");
   for ( auto& ch : encoding )
   {
      if ( ch >= 'A' && ch <= 'Z' )
         ch += 'a' - 'A';
   }

   // Decode the body if necessary, using c-client functions.
   using Decoder = void* (*)(unsigned char*, unsigned long, unsigned long*);
   Decoder decode = nullptr;
   if ( encoding == "quoted-printable" )
   {
      decode = [](unsigned char* src, unsigned long len, unsigned long* lenOut)
               -> void*
               {
                  return rfc822_qprint(src, len, lenOut);
               };
   }
   else if ( encoding == "base64" )
   {
      decode = rfc822_base64;
   }
   //else: 7bit, 8bit, binary or nothing at all: use the body as is.

   std::string text;
   if ( decode )
   {
      std::string body = parsed.body;
      unsigned long len = 0;
      const CClientPtr
         decoded(static_cast<unsigned char*>(
                     decode(reinterpret_cast<unsigned char*>(body.data()),
                            body.size(),
                            &len)));
      if ( decoded )
         text.assign(reinterpret_cast<const char*>(decoded.get()), len);
   }
   else
   {
      text = parsed.body;
   }

   const auto cards = vCard::Parse(text);
   if ( cards.empty() )
   {
      wxLogError(_("Message with Message-ID \"%s\" doesn't contain a valid "
                   "vCard."), messageId);
      return std::nullopt;
   }

   AdbEntryData data = AdbEntryFromVCard(cards.front());

   // The id and revision in the vCard must be the same as in the Message-ID,
   // but if they're not, e.g. because the vCard was edited by another
   // program, use the ones from the Message-ID, as explained in the header.
   if ( data.meta.id != msgid->id )
   {
      wxLogWarning(_("Address book entry \"%s\" has id \"%s\" different "
                     "from \"%s\" in the Message-ID of its message, the "
                     "latter will be used."),
                   data.fields[AdbField_NickName],
                   data.meta.id,
                   msgid->id);

      data.meta.id = msgid->id;
   }

   if ( AdbGetEntryRevision(data.meta) != msgid->rev )
   {
      wxLogWarning(_("Address book entry \"%s\" has revision %s different "
                     "from %s in the Message-ID of its message, the latter "
                     "will be used."),
                   data.fields[AdbField_NickName],
                   FormatRevision(AdbGetEntryRevision(data.meta)),
                   FormatRevision(msgid->rev));

      data.meta.modified = msgid->rev;
   }

   return data;
}
