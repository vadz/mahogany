///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   include/adb/VCard.h
// Purpose:     Reading and writing vCard 4.0 text format
// Author:      Vadim Zeitlin
// Created:     2026-12-10
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_ADB_VCARD_H_
#define M_ADB_VCARD_H_

#include <ctime>
#include <optional>
#include <string>
#include <vector>

class wxArrayString;

/**
   Support for the vCard text format as defined in RFC 6350.

   This is a low level representation of vCard objects as sequences of
   properties, without any knowledge of the meaning of the properties: this
   is done by the code using it (see AdbVCard.h).

   Cards in older formats (2.1, 3.0) can be read too, but are not converted
   in any way, so only the properties which didn't change since then can be
   used with them. The only exception is that quoted-printable values,
   possibly using a non-UTF-8 charset, which are common in vCard 2.1, are
   decoded when reading them, and ENCODING and CHARSET parameters are
   removed.
 */
namespace vCard
{

/// A property parameter: its name, in upper case, and its values.
struct Param
{
   String name;
   std::vector<String> values;
};

/**
   A single vCard property.

   The value is stored in the escaped form, as it appears in the vCard, as the
   way to unescape it depends on the property value type: use GetText() or
   GetComponents() to get the actual value.
 */
class Property
{
public:
   Property() = default;

   /// Create a property with the given name and text value.
   explicit Property(const String& name, const String& text = String());

   /// Get the value as a single text value, unescaping all special characters.
   String GetText() const;

   /// Set the value to the given text, escaping it as necessary.
   void SetText(const String& text);

   /**
      Get the components of a structured value, such as N or ADR.

      The components are separated by semicolons and each of them is
      unescaped. Notice that the returned vector may contain fewer elements
      than expected for this property if the trailing components are absent.
    */
   std::vector<String> GetComponents() const;

   /// Set the value from the given structured value components.
   void SetComponents(const std::vector<String>& components);

   /// Return all values of the parameter with the given (case-insensitive)
   /// name, empty if there is no such parameter.
   std::vector<String> GetParamValues(const String& name) const;

   /// Return true if the given parameter has the given value, comparing both
   /// the name and the value case-insensitively.
   bool HasParamValue(const String& name, const String& value) const;

   /// Add a value to the given parameter, creating it if necessary.
   void AddParam(const String& name, const String& value);


   /// Optional group of the property (the part before the dot in the name).
   String group;

   /// Property name, always in upper case.
   String name;

   /// Property parameters in the order of their appearance.
   std::vector<Param> params;

   /// Raw value, escaped as in the vCard.
   String value;
};

/// A single vCard object.
class Card
{
public:
   /// Find the first property with the given name or return nullptr.
   const Property* Find(const String& name) const;

   /// Find all properties with the given name.
   std::vector<const Property*> FindAll(const String& name) const;

   /// Add a new property and return a reference to it.
   Property& Add(const Property& prop);

   /// Version of the card, as read from it, or "4.0" for the new cards.
   String version = "4.0";

   /// All properties except BEGIN, END and VERSION, in their order.
   std::vector<Property> properties;
};

/**
   Parse all vCards in the given UTF-8 text.

   The parser is lenient: it accepts both CRLF and LF line endings and skips
   invalid lines, which are reported in the errors array, if it is non-null.
   Invalid UTF-8 sequences are interpreted as Latin-1.

   @param text the vCard text, in UTF-8
   @param errors if non-null, filled with descriptions of the problems found
   @return all cards found in the text, possibly none
 */
std::vector<Card> Parse(const std::string& text, wxArrayString* errors = nullptr);

/**
   Write the given card in vCard format.

   The returned text uses CRLF line endings, as required by RFC 6350, and the
   lines are folded so that they don't exceed 75 octets. The version of the
   card is always written as 4.0.

   @return the card text, in UTF-8
 */
std::string Write(const Card& card);

/// Format a time as a vCard timestamp, e.g. "20261210T093412Z".
String FormatTimestamp(time_t t);

/**
   Parse a vCard timestamp.

   Both the basic format, required by vCard 4.0, and the extended format
   with dashes and colons are accepted, with or without a UTC offset. Times
   without the offset are assumed to be in UTC.

   @return the parsed time or nothing if the string is not a valid timestamp
 */
std::optional<time_t> ParseTimestamp(const String& s);

} // namespace vCard

#endif // M_ADB_VCARD_H_
