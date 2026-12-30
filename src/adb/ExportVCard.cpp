///////////////////////////////////////////////////////////////////////////////
// Project:     M
// File name:   adb/ExportVCard.cpp - export ADB data to vCard (.vcf) files
// Purpose:     this exporter creates one or more vCard files each one
//              containing exactly one ADB entry
// Author:      Vadim Zeitlin
// Modified by:
// Created:     19.05.00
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

   #include "guidef.h"

   #include <wx/dirdlg.h>
#endif // USE_PCH

#include "adb/AdbEntry.h"
#include "adb/AdbExport.h"
#include "adb/AdbVCard.h"

#include <wx/dir.h>
#include <wx/file.h>
#include <wx/persctrl.h>

// ----------------------------------------------------------------------------
// private classes
// ----------------------------------------------------------------------------

// the exporter itself
class AdbVCardExporter : public AdbExporter
{
public:
   bool Export(AdbEntryGroup& group, const String& dest) override;
   bool Export(const AdbEntry& entry, const String& dest) override;

protected:
   // the real workers
   static bool DoExportEntry(const AdbEntry& entry,
                             const wxString& filename);

   static bool DoExportGroup(AdbEntryGroup& group,
                             const wxString& dirname);

   DECLARE_ADB_EXPORTER();
};

// ============================================================================
// implementation
// ============================================================================

// ----------------------------------------------------------------------------
// macros for dynamic exporter creation
// ----------------------------------------------------------------------------

IMPLEMENT_ADB_EXPORTER(AdbVCardExporter,
                       gettext_noop("vCard format address book exporter"),
                       gettext_noop("vCard (.vcf) file"),
                       "Vadim Zeitlin <vadim@wxwindows.org>");

// ----------------------------------------------------------------------------
// AdbVCardExporter helpers
// ----------------------------------------------------------------------------

bool AdbVCardExporter::DoExportEntry(const AdbEntry& entry,
                                     const wxString& filename)
{
   AdbEntryData data;

   // Use the field values as they're stored, without the defaults provided
   // by GetField().
   for ( size_t n = 0; n < AdbField_Max; n++ )
   {
      switch ( n )
      {
         case AdbField_OtherEMails:
         case AdbField_O_AddrPageLast:
            // These are not real fields.
            break;

         default:
            entry.GetFieldInternal(n, &data.fields[n]);
      }
   }

   // Except for the full name, which is used by the other programs to show
   // the card, so it shouldn't be empty.
   String& fullName = data.fields[AdbField_FullName];
   if ( fullName.empty() )
   {
      fullName = data.fields[AdbField_FirstName];

      const String& familyName = data.fields[AdbField_FamilyName];
      if ( !familyName.empty() )
      {
         if ( !fullName.empty() )
            fullName += ' ';
         fullName += familyName;
      }

      if ( fullName.empty() )
         fullName = data.fields[AdbField_NickName];
   }

   const size_t countEmail = entry.GetEMailCount();
   data.emails.resize(countEmail);
   for ( size_t nEmail = 0; nEmail < countEmail; nEmail++ )
      entry.GetEMail(nEmail, &data.emails[nEmail]);

   // Export the metadata too, as it allows recognizing the same entry if it
   // is exported again.
   data.meta = entry.GetMetadata();

   const std::string text = vCard::Write(AdbEntryToVCard(data));

   wxFile file;
   if ( !file.Create(filename, true /* overwrite */) ||
         file.Write(text.data(), text.size()) != text.size() ||
            !file.Close() )
   {
      wxLogError(_("Failed to write vCard to the file '%s'."), filename);

      return false;
   }

   return true;
}

bool AdbVCardExporter::DoExportGroup(AdbEntryGroup& group,
                                     const wxString& dirname)
{
   // before doing anything, ensure that the directory exists
   if ( !wxDir::Exists(dirname) )
   {
      if ( !wxMkdir(dirname, 0755) )
      {
         wxLogError(_("Failed to export address book to '%s'."),
                    dirname);

         return false;
      }
   }

   // first, export all subgroups
   wxArrayString names;
   size_t nGroupCount = group.GetGroupNames(names);
   for ( size_t nGroup = 0; nGroup < nGroupCount; nGroup++ )
   {
      AdbEntryGroup *subgroup = group.GetGroup(names[nGroup]);

      bool ok = DoExportGroup(*subgroup, dirname + DIR_SEPARATOR + names[nGroup]);
      subgroup->DecRef();

      if ( !ok )
      {
         return false;
      }
   }

   // and then all entries
   size_t nEntryCount = group.GetEntryNames(names);
   for ( size_t nEntry = 0; nEntry < nEntryCount; nEntry++ )
   {
      AdbEntry *entry = group.GetEntry(names[nEntry]);

      wxString filename;
      filename << dirname << DIR_SEPARATOR << names[nEntry] << _T(".vcf");
      bool ok = DoExportEntry(*entry, filename);
      entry->DecRef();

      if ( !ok )
      {
         return false;
      }
   }


   return true;
}

// ----------------------------------------------------------------------------
// AdbVCardExporter public API
// ----------------------------------------------------------------------------

bool AdbVCardExporter::Export(AdbEntryGroup& group, const String& dest)
{
   wxString dirname = dest;
   if ( !dirname )
   {
      // choose the initial directory for the vCard files to create
      wxDirDialog dlg(nullptr, _("Choose the directory for vCard files"));
      if ( dlg.ShowModal() != wxID_OK )
      {
         // cancelled
         return false;
      }

      dirname = dlg.GetPath();
   }

   // export everything recursively
   if ( DoExportGroup(group, dirname) )
   {
      wxLogMessage(_("Successfully exported address book data to "
                     "directory '%s'"), dirname);

      return true;
   }

   wxLogError(_("Export failed."));

   return false;
}

bool AdbVCardExporter::Export(const AdbEntry& entry, const String& dest)
{
   wxString filename = dest;
   if ( !filename )
   {
      filename = wxPSaveFileSelector
                 (
                     nullptr, // no parent
                     "vcard",
                     _("Choose the name for vCard file"),
                     nullptr, nullptr, _T(".vcf"),
                     _("vCard files (*.vcf)|*.vcf|All files (*.*)|*.*")
                 );
      if ( !filename )
      {
         // cancelled
         return false;
      }
   }

   return DoExportEntry(entry, filename);
}
