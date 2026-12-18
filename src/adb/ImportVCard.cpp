///////////////////////////////////////////////////////////////////////////////
// Project:     M
// File name:   adb/ImportVCard.cpp - import ADB data from vCard (.vcf) files
// Purpose:     import .vcf files which can be produced by Netscape/Outlook
// Author:      Vadim Zeitlin
// Modified by:
// Created:     17.05.00
// CVS-ID:      $Id$
// Copyright:   (c) 2000 Vadim Zeitlin <zeitlin@dptmaths.ens-cachan.fr>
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
   #include "Mcommon.h"

   #include <wx/log.h>
#endif // USE_PCH

#include <wx/file.h>

#include "adb/AdbEntry.h"
#include "adb/AdbImport.h"
#include "adb/AdbVCard.h"

#include <algorithm>

// ----------------------------------------------------------------------------
// private classes
// ----------------------------------------------------------------------------

// the class for importing ADB data in vCard format
class AdbVCardImporter : public AdbImporter
{
public:
   AdbVCardImporter() { }

   // implement base class pure virtuals
   String GetDefaultFilename() const override { return wxEmptyString; }
   bool CanImport(const String& filename) override;
   bool StartImport(const String& filename) override;
   size_t GetEntryNames(const String& path,
                        wxArrayString& entries) const override;
   size_t GetGroupNames(const String& path,
                        wxArrayString& groups) const override;
   bool ImportEntry(const String& path,
                    size_t index,
                    AdbEntry *entry) override;

private:
   // the filename which was tested by CanImport() the last time
   wxString m_filename;

   // the entries we loaded from it, if any, in the same order as the names
   // returned by GetEntryNames()
   std::vector<AdbEntryData> m_entries;

   // the problems found when parsing the file
   wxArrayString m_errors;

   // the number of cards without any e-mail addresses, which are not imported
   size_t m_countWithoutEMail = 0;

   DECLARE_ADB_IMPORTER();
};

// ============================================================================
// implementation
// ============================================================================

// ----------------------------------------------------------------------------
// macros for dynamic importer creation
// ----------------------------------------------------------------------------

IMPLEMENT_ADB_IMPORTER(AdbVCardImporter,
                       gettext_noop("vCard address book import module"),
                       gettext_noop("vCard (.vcf) files"),
                       "Vadim Zeitlin <vadim@wxwindows.org>");

// ----------------------------------------------------------------------------
// AdbVCardImporter
// ----------------------------------------------------------------------------

bool AdbVCardImporter::CanImport(const String& filename)
{
   if ( filename != m_filename )
   {
      m_filename = filename;
      m_entries.clear();
      m_errors.clear();
      m_countWithoutEMail = 0;

      // Don't give errors about the files which can't be read, we only need
      // to check if we can import them.
      wxLogNull nolog;

      wxFile file(filename);
      if ( !file.IsOpened() )
         return false;

      const wxFileOffset len = file.Length();
      if ( len <= 0 )
         return false;

      std::string text(static_cast<size_t>(len), '\0');
      if ( file.Read(&text[0], text.size()) != static_cast<ssize_t>(len) )
         return false;

      for ( const auto& card : vCard::Parse(text, &m_errors) )
      {
         auto data = AdbEntryFromVCard(card);

         // Address books are used for e-mail addresses, so don't import the
         // cards without them, as is also done when importing the old books.
         // Notice that if there is no primary address, there are no other
         // ones neither.
         if ( data.fields[AdbField_EMail].empty() )
         {
            m_countWithoutEMail++;
            continue;
         }

         // The nick name is used as the entry name and so must be unique,
         // except if it's empty, as AdbImport() generates unique names for
         // such entries.
         const String& name = data.fields[AdbField_NickName];
         const auto sameName = [&name](const AdbEntryData& other)
         {
            return other.fields[AdbField_NickName] == name;
         };

         if ( !name.empty() &&
               std::any_of(m_entries.begin(), m_entries.end(), sameName) )
         {
            // TODO: ask to rename it?
            m_errors.push_back(String::Format(_("Skipping duplicate entry "
                                                "\"%s\"."), name));
            continue;
         }

         m_entries.push_back(data);
      }
   }
   // else: we already tried loading cards from this file

   return !m_entries.empty();
}

bool AdbVCardImporter::StartImport(const String& filename)
{
   if ( !CanImport(filename) )
      return false;

   for ( const auto& error : m_errors )
   {
      wxLogWarning(_("Problem found in vCard file \"%s\": %s"),
                   filename, error);
   }

   if ( m_countWithoutEMail )
   {
      wxLogMessage(wxPLURAL("%zu entry without e-mail address in vCard file "
                            "\"%s\" was skipped.",
                            "%zu entries without e-mail addresses in vCard "
                            "file \"%s\" were skipped.",
                            m_countWithoutEMail),
                   m_countWithoutEMail, filename);
   }

   return true;
}

size_t AdbVCardImporter::GetEntryNames(const String& path,
                                       wxArrayString& entries) const
{
   wxCHECK_MSG( path.empty(), 0, "path can be only empty in AdbVCardImporter" );

   for ( const auto& data : m_entries )
      entries.push_back(data.fields[AdbField_NickName]);

   return m_entries.size();
}

size_t AdbVCardImporter::GetGroupNames(const String& /* path */,
                                       wxArrayString& /* groups */) const
{
   // there are no groups in a vCard

   return 0;
}

bool AdbVCardImporter::ImportEntry(const String& path,
                                   size_t index,
                                   AdbEntry *entry)
{
   wxCHECK_MSG( path.empty() && (index < m_entries.size()), false,
                "unexpected params in AdbVCardImporter" );

   const AdbEntryData& data = m_entries[index];

   for ( size_t n = 0; n < AdbField_Max; n++ )
   {
      switch ( n )
      {
         case AdbField_NickName:
            // This is the entry name and was already set when creating it.
         case AdbField_OtherEMails:
         case AdbField_O_AddrPageLast:
            // These are not real fields.
            break;

         default:
            if ( !data.fields[n].empty() )
               entry->SetField(n, data.fields[n]);
      }
   }

   for ( const auto& email : data.emails )
      entry->AddEMail(email);

   // Don't import the metadata: the imported entries are new entries, and
   // using the UID of the card for them would prevent importing the same
   // card into the same book more than once under a different name.

   return true;
}
