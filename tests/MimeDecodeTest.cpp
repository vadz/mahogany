///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/MimeDecodeTest.cpp
// Purpose:     Tests for MIME headers encoding and decoding
// Author:      Vadim Zeitlin
// Created:     2026-12-17
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#include "MTests.h"

#include "mail/MimeDecode.h"

#include <wx/base64.h>

namespace
{

// Return the encoded words of the header encoded by MIME::EncodeHeader().
std::vector<std::string> GetEncodedWords(const std::string& header)
{
   std::vector<std::string> words;

   size_t pos = 0;
   while ( (pos = header.find("=?", pos)) != std::string::npos )
   {
      // Skip the charset and encoding.
      size_t end = header.find('?', pos + 2);
      REQUIRE( end != std::string::npos );
      end = header.find('?', end + 1);
      REQUIRE( end != std::string::npos );
      end = header.find("?=", end + 1);
      REQUIRE( end != std::string::npos );

      words.push_back(header.substr(pos, end + 2 - pos));
      pos = end + 2;
   }

   return words;
}

// Decode the text of a single encoded word, without handling the charset.
std::string DecodeWordBytes(const std::string& word)
{
   const size_t posEnc = word.find('?', 2);
   const char enc = word[posEnc + 1];
   const std::string text = word.substr(posEnc + 3,
                                        word.size() - posEnc - 3 - 2);

   if ( enc == 'B' )
   {
      const wxMemoryBuffer buf = wxBase64Decode(text);
      return std::string(static_cast<const char*>(buf.GetData()),
                         buf.GetDataLen());
   }

   std::string out;
   for ( size_t n = 0; n < text.size(); n++ )
   {
      if ( text[n] == '_' )
      {
         out += ' ';
      }
      else if ( text[n] == '=' )
      {
         const int code = std::stoi(text.substr(n + 1, 2), nullptr, 16);
         out += static_cast<char>(code);
         n += 2;
      }
      else
      {
         out += text[n];
      }
   }

   return out;
}

} // anonymous namespace

TEST_CASE("MIME::EncodeHeader", "[mime]")
{
   CHECK( MIME::EncodeHeader("Hello world") == "Hello world" );

   const String s = String::FromUTF8("Z\xc3\xa9lie Dupont");
   const std::string encoded = MIME::EncodeHeader(s, wxFONTENCODING_UTF8);
   CHECK( encoded == "=?UTF-8?Q?Z=C3=A9lie_Dupont?=" );
   CHECK( MIME::DecodeHeader(encoded) == s );

   // Text looking like an encoded word must be encoded.
   CHECK( MIME::EncodeHeader("x=?y") == "=?UTF-8?Q?x=3D=3Fy?=" );
   CHECK( MIME::DecodeHeader("=?UTF-8?Q?x=3D=3Fy?=") == "x=?y" );
}

TEST_CASE("MIME::EncodeHeader::Long", "[mime]")
{
   // Use characters with different lengths in UTF-8 and both mostly ASCII
   // text, which is encoded as QP, and mostly non-ASCII one, which is
   // encoded as base64.
   const String
      cyrillic = String::FromUTF8("\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5"
                                  "\xd1\x82"),
      euro = String::FromUTF8("\xe2\x82\xac"),
      accented = String::FromUTF8("\xc3\xa9");

   const String texts[] =
   {
      // Mostly non-ASCII, encoded as base64.
      cyrillic + " " + cyrillic + " " + cyrillic + " " + euro + euro +
         cyrillic + " " + cyrillic + " " + cyrillic + " " + cyrillic,
      // Mostly ASCII, encoded as QP.
      "This is a rather long subject with a few accented letters: " +
         accented + accented + accented + " and a few more " +
         euro + euro + euro + euro + " which should be split correctly",
   };

   for ( const auto& text : texts )
   {
      for ( int shift = 0; shift < 4; shift++ )
      {
         // Shift the text to make the split happen at different positions.
         const String s = String(' ', shift) + text;
         INFO("text \"" << s.utf8_string() << "\"");

         const std::string encoded = MIME::EncodeHeader(s, wxFONTENCODING_UTF8);
         CHECK( MIME::DecodeHeader(encoded) == s );

         const auto words = GetEncodedWords(encoded);
         CHECK( words.size() > 1 );
         for ( const auto& word : words )
         {
            INFO("word \"" << word << "\"");

            // RFC 2047 limits the length of the encoded words.
            CHECK( word.size() <= 75 );

            // And requires each of them to contain complete characters.
            const std::string bytes = DecodeWordBytes(word);
            CHECK( String::FromUTF8(bytes.data(), bytes.size()).utf8_string()
                     == bytes );
         }
      }
   }
}
