///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/VCard.cpp
// Purpose:     Reading and writing vCard 4.0 text format
// Author:      Vadim Zeitlin
// Created:     2026-12-10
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

#include "adb/VCard.h"

#include <wx/arrstr.h>
#include <wx/datetime.h>

#include <chrono>

namespace vCard
{

// ----------------------------------------------------------------------------
// local helpers
// ----------------------------------------------------------------------------

namespace
{

// Maximal length of a line, not counting the line terminator, in octets.
constexpr size_t MAX_LINE_LENGTH = 75;

// Escape special characters in a text value.
//
// Semicolons need to be escaped only in the components of structured values,
// but all the other special characters are always escaped.
String EscapeText(const String& text, bool escapeSemicolon)
{
   String out;
   out.reserve(text.length());

   const size_t len = text.length();
   for ( size_t n = 0; n < len; n++ )
   {
      const wxUniChar ch = text[n];
      switch ( ch.GetValue() )
      {
         case '\\':
            out += "\\\\";
            break;

         case ',':
            out += "\\,";
            break;

         case ';':
            if ( escapeSemicolon )
               out += "\\;";
            else
               out += ch;
            break;

         case '\r':
            // CR LF is the same as LF and a lone CR is a line break too.
            if ( n + 1 < len && text[n + 1] == '\n' )
               break;

            out += "\\n";
            break;

         case '\n':
            out += "\\n";
            break;

         default:
            out += ch;
      }
   }

   return out;
}

// Unescape the part of the value between the given positions.
String UnescapeText(const String& value, size_t start, size_t end)
{
   String out;
   out.reserve(end - start);

   for ( size_t n = start; n < end; n++ )
   {
      wxUniChar ch = value[n];
      if ( ch == '\\' && n + 1 < end )
      {
         // Any escaped character stands for itself, except for "\n" (or "\N")
         // which is a line break.
         ch = value[++n];
         if ( ch == 'n' || ch == 'N' )
            ch = '\n';
      }

      out += ch;
   }

   return out;
}

// Decode a parameter value encoded as described in RFC 6868.
String DecodeParamValue(const String& value)
{
   String out;
   out.reserve(value.length());

   const size_t len = value.length();
   for ( size_t n = 0; n < len; n++ )
   {
      const wxUniChar ch = value[n];
      if ( ch == '^' && n + 1 < len )
      {
         switch ( value[n + 1].GetValue() )
         {
            case 'n':
               out += '\n';
               n++;
               continue;

            case '^':
               out += '^';
               n++;
               continue;

            case '\'':
               out += '"';
               n++;
               continue;
         }
      }

      out += ch;
   }

   return out;
}

// Encode a parameter value, quoting it if necessary.
String EncodeParamValue(const String& value)
{
   String out;
   out.reserve(value.length());

   bool needsQuotes = false;
   for ( const wxUniChar ch : value )
   {
      switch ( ch.GetValue() )
      {
         case '^':
            out += "^^";
            break;

         case '\n':
            out += "^n";
            break;

         case '"':
            out += "^'";
            break;

         case ',':
         case ';':
         case ':':
            needsQuotes = true;
            out += ch;
            break;

         default:
            out += ch;
      }
   }

   if ( needsQuotes )
      out = '"' + out + '"';

   return out;
}

// Convert bytes from UTF-8, falling back to Latin-1 for invalid input.
String DecodeText(const std::string& text)
{
   String s = String::FromUTF8(text.data(), text.size());
   if ( s.empty() && !text.empty() )
      s = String(text.data(), wxConvISO8859_1, text.size());

   return s;
}

// Return true if this (raw) content line uses quoted-printable encoding.
//
// This is used before parsing the line, so just check if the part before
// the value contains QUOTED-PRINTABLE, which is used either as the value of
// ENCODING parameter or, in vCard 2.1, as a parameter on its own.
bool IsQuotedPrintableLine(const std::string& line)
{
   const size_t posColon = line.find(':');
   if ( posColon == std::string::npos )
      return false;

   std::string params(line, 0, posColon);
   for ( auto& ch : params )
   {
      if ( ch >= 'a' && ch <= 'z' )
         ch -= 'a' - 'A';
   }

   return params.find("QUOTED-PRINTABLE") != std::string::npos;
}

// Decode quoted-printable text, soft line breaks must have been already
// removed from it.
std::string DecodeQuotedPrintable(const std::string& text)
{
   const auto hexValue = [](char ch)
   {
      if ( ch >= '0' && ch <= '9' )
         return ch - '0';
      if ( ch >= 'A' && ch <= 'F' )
         return ch - 'A' + 10;
      if ( ch >= 'a' && ch <= 'f' )
         return ch - 'a' + 10;

      return -1;
   };

   std::string out;
   out.reserve(text.size());

   for ( size_t n = 0; n < text.size(); n++ )
   {
      if ( text[n] == '=' && n + 2 < text.size() )
      {
         const int hi = hexValue(text[n + 1]),
                   lo = hexValue(text[n + 2]);
         if ( hi != -1 && lo != -1 )
         {
            out += static_cast<char>(hi * 16 + lo);
            n += 2;
            continue;
         }
      }

      // Invalid sequences are taken literally.
      out += text[n];
   }

   return out;
}

// Remove the given value of the parameter with the given name, and the
// parameter itself if it has no values left; return true if it was found.
bool RemoveParamValue(Property& prop, const char* name, const char* value)
{
   for ( auto it = prop.params.begin(); it != prop.params.end(); ++it )
   {
      if ( it->name != name )
         continue;

      auto& values = it->values;
      for ( auto itv = values.begin(); itv != values.end(); ++itv )
      {
         if ( itv->IsSameAs(value, false) )
         {
            values.erase(itv);
            if ( values.empty() )
               prop.params.erase(it);

            return true;
         }
      }
   }

   return false;
}

// Decode the raw value bytes of the property, using its ENCODING and CHARSET
// parameters, if any, and remove these parameters as they don't apply to the
// decoded value.
String DecodeValue(Property& prop, const std::string& raw)
{
   // Encoding is normally given as ENCODING parameter, but can also be
   // specified on its own in vCard 2.1, in which case we have it as TYPE.
   if ( !RemoveParamValue(prop, "ENCODING", "QUOTED-PRINTABLE") &&
        !RemoveParamValue(prop, "TYPE", "QUOTED-PRINTABLE") )
   {
      // There is nothing special to do for the other encodings: 8BIT just
      // means the default, and BASE64 is only used for binary values which
      // we don't decode.
      return DecodeText(raw);
   }

   const std::string bytes = DecodeQuotedPrintable(raw);

   String text;

   const auto charsets = prop.GetParamValues("CHARSET");
   if ( !charsets.empty() )
   {
      wxCSConv conv(charsets[0]);
      if ( conv.IsOk() )
         text = String(bytes.data(), conv, bytes.size());

      for ( auto it = prop.params.begin(); it != prop.params.end(); ++it )
      {
         if ( it->name == "CHARSET" )
         {
            prop.params.erase(it);
            break;
         }
      }
   }

   if ( text.empty() )
      text = DecodeText(bytes);

   // Quoted-printable values contain literal line breaks, which must be
   // escaped as our value is in vCard 4.0 escaped form. Other special
   // characters were not escaped in vCard 2.1, except for semicolons in
   // structured values, which are escaped in the same way now, so leave
   // them alone.
   String value;
   value.reserve(text.length());

   const size_t len = text.length();
   for ( size_t n = 0; n < len; n++ )
   {
      const wxUniChar ch = text[n];
      if ( ch == '\r' )
      {
         if ( n + 1 < len && text[n + 1] == '\n' )
            n++;

         value += "\\n";
      }
      else if ( ch == '\n' )
      {
         value += "\\n";
      }
      else
      {
         value += ch;
      }
   }

   return value;
}

// Parse a single (already unfolded) content line.
//
// Returns false and fills the error string if the line is invalid.
bool ParseLine(const std::string& line, Property& prop, String& error)
{
   const size_t len = line.length();

   size_t n = 0;
   while ( n < len && line[n] != ';' && line[n] != ':' )
      n++;

   if ( n == len )
   {
      error = "no colon";
      return false;
   }

   String name = DecodeText(line.substr(0, n));
   const size_t posDot = name.rfind('.');
   if ( posDot != String::npos )
   {
      prop.group = name.substr(0, posDot);
      name.erase(0, posDot + 1);
   }

   if ( name.empty() )
   {
      error = "empty property name";
      return false;
   }

   prop.name = name.Upper();

   while ( line[n] == ';' )
   {
      n++;

      size_t start = n;
      while ( n < len && line[n] != '=' && line[n] != ';' && line[n] != ':' )
         n++;

      if ( n == len )
      {
         error = "unterminated parameter";
         return false;
      }

      const String paramName = DecodeText(line.substr(start, n - start));
      if ( paramName.empty() )
      {
         error = "empty parameter name";
         return false;
      }

      Param param;
      if ( line[n] != '=' )
      {
         // This must be a vCard 2.1-style parameter value without name, e.g.
         // "TEL;HOME:...", which is the same as using TYPE parameter.
         param.name = "TYPE";
         param.values.push_back(paramName);
      }
      else
      {
         param.name = paramName.Upper();

         n++; // skip '='
         for ( ;; )
         {
            if ( n < len && line[n] == '"' )
            {
               const size_t posClose = line.find('"', n + 1);
               if ( posClose == std::string::npos )
               {
                  error = "unterminated quoted parameter value";
                  return false;
               }

               param.values.push_back
                         (
                           DecodeParamValue
                           (
                              DecodeText(line.substr(n + 1, posClose - n - 1))
                           )
                         );
               n = posClose + 1;
            }
            else
            {
               start = n;
               while ( n < len &&
                        line[n] != ',' && line[n] != ';' && line[n] != ':' )
                  n++;

               param.values.push_back
                         (
                           DecodeParamValue
                           (
                              DecodeText(line.substr(start, n - start))
                           )
                         );
            }

            if ( n < len && line[n] == ',' )
            {
               n++;
               continue;
            }

            break;
         }

         if ( n == len )
         {
            error = "no value";
            return false;
         }

         if ( line[n] != ';' && line[n] != ':' )
         {
            error = "unexpected character after the parameter value";
            return false;
         }
      }

      prop.params.push_back(param);
   }

   // We must be at the colon separating the value now.
   prop.value = DecodeValue(prop, line.substr(n + 1));

   return true;
}

// Append the line to the output, folding it if necessary.
void WriteLine(std::string& out, const std::string& line)
{
   size_t lineLen = 0;
   for ( size_t n = 0; n < line.size(); )
   {
      // Don't split multibyte UTF-8 sequences: find the length of the
      // character starting at this position.
      size_t charLen = 1;
      while ( n + charLen < line.size() &&
               (static_cast<unsigned char>(line[n + charLen]) & 0xc0) == 0x80 )
         charLen++;

      if ( lineLen + charLen > MAX_LINE_LENGTH )
      {
         out += "\r\n ";
         lineLen = 1;
      }

      out.append(line, n, charLen);
      lineLen += charLen;
      n += charLen;
   }

   out += "\r\n";
}

// Helper for parsing timestamps: parse the given number of digits.
bool ParseDigits(const String& s, size_t& pos, size_t count, int& value)
{
   value = 0;
   for ( size_t n = 0; n < count; n++, pos++ )
   {
      if ( pos >= s.length() )
         return false;

      const wxUniChar ch = s[pos];
      if ( ch < '0' || ch > '9' )
         return false;

      value = value * 10 + (ch.GetValue() - '0');
   }

   return true;
}

// Skip the given separator if it's present at the current position.
void SkipOptional(const String& s, size_t& pos, char sep)
{
   if ( pos < s.length() && s[pos] == sep )
      pos++;
}

} // anonymous namespace

// ----------------------------------------------------------------------------
// Property
// ----------------------------------------------------------------------------

Property::Property(const String& name_, const String& text)
        : name(name_.Upper())
{
   SetText(text);
}

String Property::GetText() const
{
   return UnescapeText(value, 0, value.length());
}

void Property::SetText(const String& text)
{
   value = EscapeText(text, false);
}

std::vector<String> Property::GetComponents() const
{
   std::vector<String> components;

   const size_t len = value.length();
   size_t start = 0;
   for ( size_t n = 0; n < len; n++ )
   {
      const wxUniChar ch = value[n];
      if ( ch == '\\' )
      {
         // Skip the escaped character, whatever it is.
         n++;
      }
      else if ( ch == ';' )
      {
         components.push_back(UnescapeText(value, start, n));
         start = n + 1;
      }
   }

   components.push_back(UnescapeText(value, start, len));

   return components;
}

void Property::SetComponents(const std::vector<String>& components)
{
   value.clear();

   bool first = true;
   for ( const auto& component : components )
   {
      if ( first )
         first = false;
      else
         value += ';';

      value += EscapeText(component, true);
   }
}

std::vector<String> Property::GetParamValues(const String& paramName) const
{
   std::vector<String> values;
   for ( const auto& param : params )
   {
      if ( param.name.IsSameAs(paramName, false) )
         values.insert(values.end(), param.values.begin(), param.values.end());
   }

   return values;
}

bool Property::HasParamValue(const String& paramName, const String& paramValue) const
{
   for ( const auto& v : GetParamValues(paramName) )
   {
      // Values can also be given as a quoted comma-separated list, e.g.
      // TYPE="work,voice", so check all of them.
      for ( const auto& part : wxSplit(v, ',', '\0') )
      {
         if ( part.IsSameAs(paramValue, false) )
            return true;
      }
   }

   return false;
}

void Property::AddParam(const String& paramName, const String& paramValue)
{
   for ( auto& param : params )
   {
      if ( param.name.IsSameAs(paramName, false) )
      {
         param.values.push_back(paramValue);
         return;
      }
   }

   params.push_back(Param{paramName.Upper(), {paramValue}});
}

// ----------------------------------------------------------------------------
// Card
// ----------------------------------------------------------------------------

const Property* Card::Find(const String& propName) const
{
   for ( const auto& prop : properties )
   {
      if ( prop.name.IsSameAs(propName, false) )
         return &prop;
   }

   return nullptr;
}

std::vector<const Property*> Card::FindAll(const String& propName) const
{
   std::vector<const Property*> props;
   for ( const auto& prop : properties )
   {
      if ( prop.name.IsSameAs(propName, false) )
         props.push_back(&prop);
   }

   return props;
}

Property& Card::Add(const Property& prop)
{
   properties.push_back(prop);
   return properties.back();
}

// ----------------------------------------------------------------------------
// reading and writing
// ----------------------------------------------------------------------------

std::vector<Card> Parse(const std::string& text, wxArrayString* errors)
{
   // First split the text into logical lines, unfolding them, and remembering
   // the number of the first physical line corresponding to each of them.
   struct Line
   {
      std::string text;
      size_t lineno;
   };
   std::vector<Line> lines;

   size_t lineno = 0;
   bool continuesQP = false;
   for ( size_t pos = 0; pos < text.size(); )
   {
      lineno++;

      size_t posEOL = text.find('\n', pos);
      size_t posNext;
      if ( posEOL == std::string::npos )
      {
         posEOL =
         posNext = text.size();
      }
      else
      {
         posNext = posEOL + 1;
      }

      size_t posEnd = posEOL;
      if ( posEnd > pos && text[posEnd - 1] == '\r' )
         posEnd--;

      const char* const start = text.data() + pos;
      const size_t len = posEnd - pos;
      if ( continuesQP )
         lines.back().text.append(start, len);
      else if ( len > 0 && (*start == ' ' || *start == '\t') && !lines.empty() )
         lines.back().text.append(start + 1, len - 1);
      else
         lines.push_back(Line{std::string(start, len), lineno});

      // Quoted-printable values use "=" at the end of line as soft line
      // break, meaning that the next line continues this one, even if it
      // doesn't start with a space.
      std::string& last = lines.back().text;
      continuesQP = !last.empty() && last.back() == '=' &&
                        IsQuotedPrintableLine(last);
      if ( continuesQP )
         last.pop_back();

      pos = posNext;
   }

   const auto reportError = [errors](size_t n, const String& msg)
   {
      if ( errors )
         errors->push_back(String::Format("line %zu: %s", n, msg));
   };

   std::vector<Card> cards;
   Card card;
   bool inCard = false;

   for ( const auto& line : lines )
   {
      if ( line.text.empty() )
         continue;

      Property prop;
      String error;
      if ( !ParseLine(line.text, prop, error) )
      {
         reportError(line.lineno, error);
         continue;
      }

      if ( prop.name == "BEGIN" && prop.value.IsSameAs("VCARD", false) )
      {
         if ( inCard )
            reportError(line.lineno, "nested BEGIN:VCARD");

         card = Card();
         card.version.clear();
         inCard = true;
      }
      else if ( prop.name == "END" && prop.value.IsSameAs("VCARD", false) )
      {
         if ( inCard )
         {
            cards.push_back(card);
            inCard = false;
         }
         else
         {
            reportError(line.lineno, "END:VCARD without BEGIN:VCARD");
         }
      }
      else if ( !inCard )
      {
         reportError(line.lineno, "property outside of vCard");
      }
      else if ( prop.name == "VERSION" )
      {
         card.version = prop.value;
      }
      else
      {
         card.properties.push_back(prop);
      }
   }

   if ( inCard )
   {
      reportError(lineno, "missing END:VCARD");
      cards.push_back(card);
   }

   return cards;
}

std::string Write(const Card& card)
{
   std::string out;

   WriteLine(out, "BEGIN:VCARD");
   WriteLine(out, "VERSION:4.0");

   for ( const auto& prop : card.properties )
   {
      String line;
      if ( !prop.group.empty() )
         line << prop.group << '.';

      line << prop.name;

      for ( const auto& param : prop.params )
      {
         line << ';' << param.name << '=';

         bool first = true;
         for ( const auto& v : param.values )
         {
            if ( first )
               first = false;
            else
               line << ',';

            line << EncodeParamValue(v);
         }
      }

      line << ':' << prop.value;

      WriteLine(out, line.utf8_string());
   }

   WriteLine(out, "END:VCARD");

   return out;
}

String FormatTimestamp(time_t t)
{
   return wxDateTime(t).Format("%Y%m%dT%H%M%SZ", wxDateTime::UTC);
}

std::optional<time_t> ParseTimestamp(const String& s)
{
   size_t pos = 0;

   int year, month, day;
   if ( !ParseDigits(s, pos, 4, year) )
      return std::nullopt;
   SkipOptional(s, pos, '-');
   if ( !ParseDigits(s, pos, 2, month) )
      return std::nullopt;
   SkipOptional(s, pos, '-');
   if ( !ParseDigits(s, pos, 2, day) )
      return std::nullopt;

   const std::chrono::year_month_day ymd
   {
      std::chrono::year{year},
      std::chrono::month{static_cast<unsigned>(month)},
      std::chrono::day{static_cast<unsigned>(day)}
   };
   if ( !ymd.ok() )
      return std::nullopt;

   int hour = 0, minute = 0, second = 0;
   int offset = 0;
   if ( pos < s.length() )
   {
      if ( s[pos] != 'T' && s[pos] != 't' )
         return std::nullopt;
      pos++;

      if ( !ParseDigits(s, pos, 2, hour) )
         return std::nullopt;
      SkipOptional(s, pos, ':');
      if ( !ParseDigits(s, pos, 2, minute) )
         return std::nullopt;
      SkipOptional(s, pos, ':');
      if ( !ParseDigits(s, pos, 2, second) )
         return std::nullopt;

      // Ignore the fractional seconds, if any.
      if ( pos < s.length() && (s[pos] == '.' || s[pos] == ',') )
      {
         pos++;
         while ( pos < s.length() && s[pos] >= '0' && s[pos] <= '9' )
            pos++;
      }

      if ( hour > 23 || minute > 59 || second > 60 )
         return std::nullopt;

      if ( pos < s.length() )
      {
         const wxUniChar sign = s[pos++];
         if ( sign == 'Z' || sign == 'z' )
         {
            // UTC, nothing to do.
         }
         else if ( sign == '+' || sign == '-' )
         {
            int offHours, offMinutes = 0;
            if ( !ParseDigits(s, pos, 2, offHours) )
               return std::nullopt;
            SkipOptional(s, pos, ':');
            if ( pos < s.length() && !ParseDigits(s, pos, 2, offMinutes) )
               return std::nullopt;

            offset = offHours * 3600 + offMinutes * 60;
            if ( sign == '-' )
               offset = -offset;
         }
         else
         {
            return std::nullopt;
         }

         if ( pos != s.length() )
            return std::nullopt;
      }
   }

   const auto t = std::chrono::sys_days{ymd} +
                  std::chrono::hours{hour} +
                  std::chrono::minutes{minute} +
                  std::chrono::seconds{second - offset};

   return std::chrono::system_clock::to_time_t(t);
}

} // namespace vCard
