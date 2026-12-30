///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbVCard.cpp
// Purpose:     Conversion between ADB entries and vCard objects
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

#include "adb/AdbVCard.h"

#include <climits>

// ----------------------------------------------------------------------------
// constants
// ----------------------------------------------------------------------------

namespace
{

// Mahogany-specific properties.
const char* const PROP_PREFERS_HTML = "X-MAHOGANY-PREFERS-HTML";
const char* const PROP_EXPAND_PRIORITY = "X-MAHOGANY-EXPAND-PRIORITY";
const char* const PROP_GROUP = "X-MAHOGANY-GROUP";
const char* const PROP_AUTOCOLLECTED = "X-MAHOGANY-AUTOCOLLECTED";
const char* const PROP_FOLDER = "X-MAHOGANY-FOLDER";

// Prefix used for the UID values.
const char* const UID_PREFIX = "urn:uuid:";

// Prefix used for the ICQ numbers in IMPP property.
const char* const ICQ_PREFIX = "icq:";

// Components of N property value.
enum
{
   N_Family,
   N_Given,
   N_Additional,
   N_Prefix,
   N_Suffix,
   N_Max
};

// Components of ADR property value, including those added by RFC 9554.
enum
{
   ADR_POBox,
   ADR_Ext,
   ADR_Street,
   ADR_Locality,
   ADR_Region,
   ADR_Code,
   ADR_Country,
   ADR_Room,
   ADR_Apartment,
   ADR_Floor,
   ADR_StreetNumber,
   ADR_StreetName,
   ADR_Building,
   ADR_Block,
   ADR_Subdistrict,
   ADR_District,
   ADR_Landmark,
   ADR_Direction,
   ADR_Max
};

// Fields used for the home or work address.
struct AddressFields
{
   const char* type;

   AdbField streetNo,
            street,
            locality,
            city,
            postcode,
            country,
            pobox,
            phone,
            fax;
};

const AddressFields addressFieldsHome =
{
   "home",
   AdbField_H_StreetNo,
   AdbField_H_Street,
   AdbField_H_Locality,
   AdbField_H_City,
   AdbField_H_Postcode,
   AdbField_H_Country,
   AdbField_H_POBox,
   AdbField_H_Phone,
   AdbField_H_Fax,
};

const AddressFields addressFieldsWork =
{
   "work",
   AdbField_O_StreetNo,
   AdbField_O_Street,
   AdbField_O_Locality,
   AdbField_O_City,
   AdbField_O_Postcode,
   AdbField_O_Country,
   AdbField_O_POBox,
   AdbField_O_Phone,
   AdbField_O_Fax,
};

// ----------------------------------------------------------------------------
// helpers for writing
// ----------------------------------------------------------------------------

// Add a text property if the value is not empty.
void AddText(vCard::Card& card, const char* name, const String& text)
{
   if ( !text.empty() )
      card.Add(vCard::Property(name, text));
}

// Add a timestamp property if the time is known.
void AddTimestamp(vCard::Card& card,
                  const char* name,
                  const std::optional<time_t>& t)
{
   if ( t )
   {
      vCard::Property prop(name);
      prop.value = vCard::FormatTimestamp(*t);
      card.Add(prop);
   }
}

// Add TEL property with the given types if the number is not empty.
void AddPhone(vCard::Card& card,
              const String& number,
              const char* type,
              const char* kind)
{
   if ( number.empty() )
      return;

   vCard::Property prop("TEL", number);
   prop.AddParam("TYPE", type);
   prop.AddParam("TYPE", kind);
   card.Add(prop);
}

// Add the address properties for the given set of fields.
void AddAddress(vCard::Card& card,
                const AdbEntryData& data,
                const AddressFields& af)
{
   const auto& f = data.fields;

   const String& streetNo = f[af.streetNo];
   const String& street = f[af.street];

   if ( !streetNo.empty() || !street.empty() || !f[af.locality].empty() ||
        !f[af.city].empty() || !f[af.postcode].empty() ||
        !f[af.country].empty() || !f[af.pobox].empty() )
   {
      std::vector<String> components(ADR_Max);
      components[ADR_POBox] = f[af.pobox];
      components[ADR_Locality] = f[af.city];
      components[ADR_Region] = f[af.locality];
      components[ADR_Code] = f[af.postcode];
      components[ADR_Country] = f[af.country];

      // RFC 9554 recommends to also put the street number and name into the
      // street component for compatibility with the programs not supporting
      // the new components.
      String streetFull = streetNo;
      if ( !street.empty() )
      {
         if ( !streetFull.empty() )
            streetFull += ' ';
         streetFull += street;
      }

      components[ADR_Street] = streetFull;
      components[ADR_StreetNumber] = streetNo;
      components[ADR_StreetName] = street;

      vCard::Property prop("ADR");
      prop.SetComponents(components);
      prop.AddParam("TYPE", af.type);
      card.Add(prop);
   }

   AddPhone(card, f[af.phone], af.type, "voice");
   AddPhone(card, f[af.fax], af.type, "fax");
}

// Return true if the string is a valid vCard date in one of the formats we
// may use for the birthday.
bool IsVCardDate(const String& s)
{
   const auto isDigits = [&s](size_t start)
   {
      for ( size_t n = start; n < s.length(); n++ )
      {
         if ( s[n] < '0' || s[n] > '9' )
            return false;
      }

      return true;
   };

   switch ( s.length() )
   {
      case 8: // YYYYMMDD
         return isDigits(0);

      case 6: // --MMDD
         return s.StartsWith("--") && isDigits(2);
   }

   return false;
}

// ----------------------------------------------------------------------------
// helpers for reading
// ----------------------------------------------------------------------------

// Set the field to the property text value unless it is already set.
void SetIfEmpty(String& field, const String& value)
{
   if ( field.empty() )
      field = value;
}

// Return the value of PREF parameter or INT_MAX if there is none.
long GetPref(const vCard::Property& prop)
{
   long pref = INT_MAX;
   for ( const auto& v : prop.GetParamValues("PREF") )
   {
      long n;
      if ( v.ToLong(&n) && n < pref )
         pref = n;
   }

   // vCard 3.0 used TYPE=pref instead.
   if ( pref == INT_MAX && prop.HasParamValue("TYPE", "pref") )
      pref = 1;

   return pref;
}

void ReadAddress(AdbEntryData& data, const vCard::Property& prop)
{
   const AddressFields& af = prop.HasParamValue("TYPE", "work")
                              ? addressFieldsWork
                              : addressFieldsHome;

   auto& f = data.fields;

   // Only use the first address of each type.
   if ( !f[af.streetNo].empty() || !f[af.street].empty() ||
        !f[af.locality].empty() || !f[af.city].empty() ||
        !f[af.postcode].empty() || !f[af.country].empty() ||
        !f[af.pobox].empty() )
      return;

   auto components = prop.GetComponents();
   components.resize(ADR_Max);

   f[af.pobox] = components[ADR_POBox];
   f[af.city] = components[ADR_Locality];
   f[af.locality] = components[ADR_Region];
   f[af.postcode] = components[ADR_Code];
   f[af.country] = components[ADR_Country];

   // As recommended by RFC 9554, ignore the street component if the new
   // components are used.
   if ( !components[ADR_StreetNumber].empty() ||
        !components[ADR_StreetName].empty() )
   {
      f[af.streetNo] = components[ADR_StreetNumber];
      f[af.street] = components[ADR_StreetName];
   }
   else
   {
      f[af.street] = components[ADR_Street];
   }
}

void ReadPhone(AdbEntryData& data, const vCard::Property& prop)
{
   const AddressFields& af = prop.HasParamValue("TYPE", "work")
                              ? addressFieldsWork
                              : addressFieldsHome;

   const AdbField field = prop.HasParamValue("TYPE", "fax") ? af.fax : af.phone;

   SetIfEmpty(data.fields[field], prop.GetText());
}

} // anonymous namespace

// ============================================================================
// implementation
// ============================================================================

vCard::Card AdbEntryToVCard(const AdbEntryData& data)
{
   vCard::Card card;

   const auto& f = data.fields;
   const auto& meta = data.meta;

   if ( !meta.id.empty() )
   {
      vCard::Property prop("UID");
      prop.value = UID_PREFIX + meta.id;
      card.Add(prop);
   }

   // FN is required by RFC 6350, so always add it, even if it's empty.
   card.Add(vCard::Property("FN", f[AdbField_FullName]));

   if ( !f[AdbField_FamilyName].empty() ||
        !f[AdbField_FirstName].empty() ||
        !f[AdbField_Prefix].empty() )
   {
      std::vector<String> components(N_Max);
      components[N_Family] = f[AdbField_FamilyName];
      components[N_Given] = f[AdbField_FirstName];
      components[N_Prefix] = f[AdbField_Prefix];

      vCard::Property prop("N");
      prop.SetComponents(components);
      card.Add(prop);
   }

   AddText(card, "NICKNAME", f[AdbField_NickName]);
   AddText(card, "TITLE", f[AdbField_Title]);

   if ( !f[AdbField_Organization].empty() )
   {
      vCard::Property prop("ORG");
      prop.SetComponents({f[AdbField_Organization]});
      card.Add(prop);
   }

   const String& birthday = f[AdbField_Birthday];
   if ( !birthday.empty() )
   {
      vCard::Property prop("BDAY", birthday);

      // The default value type of BDAY is date, so specify that it's text if
      // it's not in the date format.
      if ( !IsVCardDate(birthday) )
         prop.AddParam("VALUE", "text");

      card.Add(prop);
   }

   AddText(card, "NOTE", f[AdbField_Comments]);

   if ( !f[AdbField_EMail].empty() )
   {
      vCard::Property prop("EMAIL", f[AdbField_EMail]);
      prop.AddParam("PREF", "1");
      card.Add(prop);
   }

   for ( const auto& email : data.emails )
      card.Add(vCard::Property("EMAIL", email));

   AddText(card, "URL", f[AdbField_HomePage]);

   if ( !f[AdbField_ICQ].empty() )
      card.Add(vCard::Property("IMPP", ICQ_PREFIX + f[AdbField_ICQ]));

   AddAddress(card, data, addressFieldsHome);
   AddAddress(card, data, addressFieldsWork);

   AddText(card, PROP_PREFERS_HTML, f[AdbField_PrefersHTML]);
   AddText(card, PROP_EXPAND_PRIORITY, f[AdbField_ExpandPriority]);

   AddText(card, PROP_GROUP, data.path);

   AddTimestamp(card, "CREATED", meta.created);
   AddTimestamp(card, "REV", meta.modified);

   if ( meta.autoCollected )
      card.Add(vCard::Property(PROP_AUTOCOLLECTED, "1"));

   for ( const auto& folder : data.folders )
      card.Add(vCard::Property(PROP_FOLDER, folder));

   return card;
}

AdbEntryData AdbEntryFromVCard(const vCard::Card& card)
{
   AdbEntryData data;

   auto& f = data.fields;
   auto& meta = data.meta;

   // E-mail addresses need to be processed after reading all of them, as we
   // need to find the preferred one.
   std::vector<const vCard::Property*> emails;

   for ( const auto& prop : card.properties )
   {
      const String& name = prop.name;

      if ( name == "UID" )
      {
         String uid = prop.GetText();
         if ( uid.Lower().StartsWith(UID_PREFIX) )
            uid.erase(0, strlen(UID_PREFIX));

         SetIfEmpty(meta.id, uid);
      }
      else if ( name == "FN" )
      {
         SetIfEmpty(f[AdbField_FullName], prop.GetText());
      }
      else if ( name == "N" )
      {
         auto components = prop.GetComponents();
         components.resize(N_Max);

         SetIfEmpty(f[AdbField_FamilyName], components[N_Family]);
         SetIfEmpty(f[AdbField_FirstName], components[N_Given]);
         SetIfEmpty(f[AdbField_Prefix], components[N_Prefix]);
      }
      else if ( name == "NICKNAME" )
      {
         SetIfEmpty(f[AdbField_NickName], prop.GetText());
      }
      else if ( name == "TITLE" )
      {
         SetIfEmpty(f[AdbField_Title], prop.GetText());
      }
      else if ( name == "ORG" )
      {
         // We don't have separate fields for organizational units, so just
         // put them all into the same field.
         String org;
         for ( const auto& component : prop.GetComponents() )
         {
            if ( component.empty() )
               continue;

            if ( !org.empty() )
               org += ", ";
            org += component;
         }

         SetIfEmpty(f[AdbField_Organization], org);
      }
      else if ( name == "BDAY" )
      {
         SetIfEmpty(f[AdbField_Birthday], prop.GetText());
      }
      else if ( name == "NOTE" )
      {
         SetIfEmpty(f[AdbField_Comments], prop.GetText());
      }
      else if ( name == "EMAIL" )
      {
         emails.push_back(&prop);
      }
      else if ( name == "URL" )
      {
         SetIfEmpty(f[AdbField_HomePage], prop.GetText());
      }
      else if ( name == "IMPP" )
      {
         const String impp = prop.GetText();
         if ( impp.Lower().StartsWith(ICQ_PREFIX) )
            SetIfEmpty(f[AdbField_ICQ], impp.substr(strlen(ICQ_PREFIX)));
      }
      else if ( name == "ADR" )
      {
         ReadAddress(data, prop);
      }
      else if ( name == "TEL" )
      {
         ReadPhone(data, prop);
      }
      else if ( name == PROP_PREFERS_HTML )
      {
         SetIfEmpty(f[AdbField_PrefersHTML], prop.GetText());
      }
      else if ( name == PROP_EXPAND_PRIORITY )
      {
         SetIfEmpty(f[AdbField_ExpandPriority], prop.GetText());
      }
      else if ( name == PROP_GROUP )
      {
         SetIfEmpty(data.path, prop.GetText());
      }
      else if ( name == "CREATED" )
      {
         if ( !meta.created )
            meta.created = vCard::ParseTimestamp(prop.GetText());
      }
      else if ( name == "REV" )
      {
         if ( !meta.modified )
            meta.modified = vCard::ParseTimestamp(prop.GetText());
      }
      else if ( name == PROP_AUTOCOLLECTED )
      {
         meta.autoCollected = prop.GetText() == "1";
      }
      else if ( name == PROP_FOLDER )
      {
         data.folders.push_back(prop.GetText());
      }
      //else: ignore all the other properties
   }

   // The primary address is the one with the smallest PREF value or the
   // first one if none of them has it.
   if ( !emails.empty() )
   {
      size_t primary = 0;
      long prefPrimary = GetPref(*emails[0]);
      for ( size_t n = 1; n < emails.size(); n++ )
      {
         const long pref = GetPref(*emails[n]);
         if ( pref < prefPrimary )
         {
            primary = n;
            prefPrimary = pref;
         }
      }

      f[AdbField_EMail] = emails[primary]->GetText();
      for ( size_t n = 0; n < emails.size(); n++ )
      {
         if ( n != primary )
            data.emails.push_back(emails[n]->GetText());
      }
   }

   // The nick name is used as the key and must be always present.
   if ( f[AdbField_NickName].empty() )
   {
      f[AdbField_NickName] = !f[AdbField_FullName].empty()
                              ? f[AdbField_FullName]
                              : f[AdbField_EMail];
   }

   return data;
}
